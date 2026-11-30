#include "Common.h"
#include "AudioEngine.h"
#include "Visualizer.h"
#include "UI.h"

#include <switch.h>
#include <SDL.h>
#include <dirent.h>
#include <malloc.h>
#include <sys/stat.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

bool dirExists(const char* path) {
    DIR* d = opendir(path);
    if (d) {
        closedir(d);
        return true;
    }
    return false;
}

std::string trimRight(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) {
        s.pop_back();
    }
    return s;
}

struct AutoloadConfig {
    std::string track_path;
    int subtrack = -1;
    bool show_debug = false;
    int vis_mode = -1;
    bool enable_perf_log = false;
    float perf_exit_sec = 0.0f;
};

bool loadAutoloadCfg(const char* cfg_path, AutoloadConfig& out) {
    FILE* f = std::fopen(cfg_path, "r");
    if (!f) return false;

    char line[512];
    while (std::fgets(line, sizeof(line), f)) {
        std::string s = trimRight(line);
        if (s.empty() || s[0] == '#') continue;
        size_t eq = s.find('=');
        if (eq == std::string::npos) continue;
        std::string key = s.substr(0, eq);
        std::string val = s.substr(eq + 1);

        if (key == "track") out.track_path = val;
        else if (key == "subtrack") out.subtrack = std::atoi(val.c_str());
        else if (key == "debug") out.show_debug = (std::atoi(val.c_str()) != 0);
        else if (key == "vis") out.vis_mode = std::atoi(val.c_str());
        else if (key == "perf_log") out.enable_perf_log = (std::atoi(val.c_str()) != 0);
        else if (key == "perf_exit_sec") out.perf_exit_sec = static_cast<float>(std::atof(val.c_str()));
    }
    std::fclose(f);
    return true;
}

void appendPerfLog(FILE* pf, float elapsed_sec, const TrackInfo& ti, const DebugStats& stats, bool load_ok) {
    if (!pf) return;
    struct mallinfo mi = mallinfo();
    float heap_mb = static_cast<float>(mi.uordblks) / (1024.0f * 1024.0f);
    float sys_free_mb = 0.0f;
    u64 total_mem = 0, used_mem = 0;
    if (R_SUCCEEDED(svcGetInfo(&total_mem, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)) &&
        R_SUCCEEDED(svcGetInfo(&used_mem, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0)) &&
        total_mem >= used_mem) {
        sys_free_mb = static_cast<float>(total_mem - used_mem) / (1024.0f * 1024.0f);
    }

    std::fprintf(pf,
                 "[t=%.2fs] load_ok=%d playing=%d dual=%d file=\"%s\" tr=%d/%d time=%d/%ds "
                 "res=%dx%d fps=%.1f audio_cpu=%.2f%% render_cpu=%.2f%% "
                 "heap=%.2fMB free=%.1fMB chips=\"%s\"\n",
                 elapsed_sec,
                 load_ok ? 1 : 0,
                 ti.is_playing ? 1 : 0,
                 ti.is_dual_mode ? 1 : 0,
                 ti.filename.c_str(),
                 ti.current_track,
                 ti.total_tracks,
                 ti.seconds,
                 ti.total_seconds,
                 stats.screen_w,
                 stats.screen_h,
                 stats.fps,
                 stats.audio_cpu_pct,
                 stats.render_cpu_pct,
                 heap_mb,
                 sys_free_mb,
                 ti.combined_chips.empty() ? ti.system_type.c_str() : ti.combined_chips.c_str());
    std::fflush(pf);
}

} // namespace

int main(int argc, char* argv[]) {
    // Pin main/UI/render thread to Core 0 (Audio runs on Core 1, FFT runs on Core 2)
    svcSetThreadCoreMask(threadGetCurHandle(), 0, 1u << 0);

    romfsInit();
    plInitialize(PlServiceType_User);

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad{};
    padInitializeDefault(&pad);

    // Ensure writable app directory exists on SD card for settings & logs
    mkdir("sdmc:/switch", 0777);
    mkdir("sdmc:/switch/DualTune_NX", 0777);
    const std::string app_dir = "sdmc:/switch/DualTune_NX";
    setAppDir(app_dir.c_str());

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
        plExit();
        romfsExit();
        return -1;
    }

    bool docked = (appletGetOperationMode() == AppletOperationMode_Console);
    int screen_w = docked ? SWITCH_DOCKED_WIDTH : SWITCH_HANDHELD_WIDTH;
    int screen_h = docked ? SWITCH_DOCKED_HEIGHT : SWITCH_HANDHELD_HEIGHT;

    SDL_Window* window = SDL_CreateWindow(
        "DualTune NX",
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        screen_w,
        screen_h,
        SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);

    if (!window) {
        SDL_Quit();
        plExit();
        romfsExit();
        return -1;
    }

    SDL_Renderer* renderer = SDL_CreateRenderer(
        window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer) {
        renderer = SDL_CreateRenderer(window, -1, 0);
    }
    if (!renderer) {
        SDL_DestroyWindow(window);
        SDL_Quit();
        plExit();
        romfsExit();
        return -1;
    }

    SDL_GetRendererOutputSize(renderer, &screen_w, &screen_h);

    AudioConfig acfg;
    VisualConfig vcfg;
    GeneralConfig gcfg;
    loadSettingsHelper(acfg, vcfg, gcfg);

    AudioEngine audio;
    if (!audio.init(acfg)) {
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        plExit();
        romfsExit();
        return -1;
    }

    Visualizer visualizer;
    visualizer.init(screen_w, screen_h);
    visualizer.applyConfig(vcfg);

    UIController ui;
    if (!ui.init(renderer, screen_w, screen_h)) {
        visualizer.shutdown();
        audio.shutdown();
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        plExit();
        romfsExit();
        return -1;
    }

    ui.setGeneralConfig(gcfg);
    ui.setDebugOverlayVisible(vcfg.show_debug_overlay);

    const char* candidate_dirs[] = {
        "sdmc:/music",
        "sdmc:/switch/DualTune_NX/music",
        "sdmc:/switch/ChipSync_NX/music",
        "sdmc:/switch/Switch_RetroGame_Music_Player/music",
        "romfs:/music",
        "sdmc:/"
    };
    std::string initial_dir = "sdmc:/";
    if (!gcfg.startup_dir.empty() && dirExists(gcfg.startup_dir.c_str())) {
        initial_dir = gcfg.startup_dir;
    } else {
        for (const char* d : candidate_dirs) {
            if (dirExists(d)) {
                initial_dir = d;
                break;
            }
        }
    }
    ui.setDirectory(initial_dir);

    AutoloadConfig autocfg;
    bool has_autocfg = loadAutoloadCfg((app_dir + "/autoload.cfg").c_str(), autocfg) ||
                       loadAutoloadCfg("autoload.cfg", autocfg);
    if (argc > 1 && argv && argv[1] && argv[1][0] != '\0') {
        autocfg.track_path = argv[1];
    }

    if (has_autocfg) {
        if (autocfg.show_debug) {
            ui.setDebugOverlayVisible(true);
        }
        if (autocfg.vis_mode >= 0 && autocfg.vis_mode < VIS_MODE_COUNT) {
            visualizer.setMode(static_cast<VisualizerMode>(autocfg.vis_mode));
        }
    }

    bool autoload_ok = false;
    if (!autocfg.track_path.empty()) {
        visualizer.resetPianoRoll();
        autoload_ok = audio.loadFile(autocfg.track_path);
        if (autoload_ok) {
            if (autocfg.subtrack >= 0) {
                audio.setTrack(autocfg.subtrack);
            }
            audio.play();
            ui.selectFileByPath(autocfg.track_path);
            ui.showToast("Auto-loaded track", 1500);
        } else {
            ui.showToast("Auto-load failed: " + autocfg.track_path, 3000);
        }
    }

    FILE* perf_file = nullptr;
    if (has_autocfg && autocfg.enable_perf_log) {
        std::string perf_path = app_dir + "/perf_log.txt";
        perf_file = std::fopen(perf_path.c_str(), "w");
    }

    DebugStats stats;
    stats.screen_w = screen_w;
    stats.screen_h = screen_h;
    stats.docked_mode = docked;

    auto last_time = std::chrono::high_resolution_clock::now();
    float fps_accum_time = 0.0f;
    int fps_frame_count = 0;
    float total_elapsed = 0.0f;
    float next_perf_dump = 0.25f;

    std::vector<float> fft_samples;
    std::vector<ChannelInfo> channels;
    bool running = true;
    bool prev_vis_active = false;

    while (appletMainLoop() && running) {
        auto frame_start = std::chrono::high_resolution_clock::now();
        float dt = std::chrono::duration<float>(frame_start - last_time).count();
        last_time = frame_start;
        if (dt < 0.001f) dt = 0.001f;
        if (dt > 0.1f) dt = 0.1f;

        total_elapsed += dt;
        fps_accum_time += dt;
        fps_frame_count++;
        if (fps_accum_time >= 0.25f) {
            stats.fps = static_cast<float>(fps_frame_count) / fps_accum_time;
            fps_accum_time = 0.0f;
            fps_frame_count = 0;
        }

        // Dynamic Handheld <-> Docked mode resolution switching
        bool cur_docked = (appletGetOperationMode() == AppletOperationMode_Console);
        if (cur_docked != docked) {
            docked = cur_docked;
            int new_w = docked ? SWITCH_DOCKED_WIDTH : SWITCH_HANDHELD_WIDTH;
            int new_h = docked ? SWITCH_DOCKED_HEIGHT : SWITCH_HANDHELD_HEIGHT;
            SDL_SetWindowSize(window, new_w, new_h);
            SDL_GetRendererOutputSize(renderer, &screen_w, &screen_h);
            stats.screen_w = screen_w;
            stats.screen_h = screen_h;
            stats.docked_mode = docked;
            visualizer.init(screen_w, screen_h);
            ui.resize(screen_w, screen_h);
        }

        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) {
                running = false;
            } else if (event.type == SDL_WINDOWEVENT &&
                       (event.window.event == SDL_WINDOWEVENT_RESIZED ||
                        event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)) {
                SDL_GetRendererOutputSize(renderer, &screen_w, &screen_h);
                stats.screen_w = screen_w;
                stats.screen_h = screen_h;
                visualizer.init(screen_w, screen_h);
                ui.resize(screen_w, screen_h);
            } else {
                ui.handleEvent(event, audio, visualizer);
            }
        }

        padUpdate(&pad);
        u64 kDown = padGetButtonsDown(&pad);
        u64 kHeld = padGetButtons(&pad);
        u64 kUp = padGetButtonsUp(&pad);
        HidAnalogStickState stick_l = padGetStickPos(&pad, 0);
        HidAnalogStickState stick_r = padGetStickPos(&pad, 1);

        bool request_quit = false;
        ui.handlePadInput(kDown, kHeld, kUp,
                          stick_l.x, stick_l.y,
                          stick_r.x, stick_r.y,
                          dt, audio, visualizer, request_quit);
        if (request_quit) {
            running = false;
            break;
        }

        // Auto-advance on track end if enabled
        if (audio.isPlaying() && !audio.isPaused() && audio.isTrackEnded() && audio.getAutoNextOnEnd()) {
            if (audio.getTotalTrackCount() > 1 && audio.getCurrentTrackIndex() + 1 < audio.getTotalTrackCount()) {
                audio.nextTrack();
                visualizer.resetPianoRoll();
            } else {
                ui.nextFile(audio, visualizer);
            }
        }

        ui.update(dt);

        auto render_t0 = std::chrono::high_resolution_clock::now();

        const bool vis_active = audio.isPlaying() && !audio.isPaused();
        if (vis_active) {
            audio.getRecentAudioSamples(fft_samples, FFT_SIZE);
            audio.getChannelInfos(channels);
            visualizer.update(dt, fft_samples, audio.getConfig().sample_rate, channels);
        } else if (prev_vis_active) {
            visualizer.resetPianoRoll();
        }
        prev_vis_active = vis_active;

        stats.audio_cpu_pct = audio.getAudioCpuPercent();

        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
        SDL_SetRenderDrawColor(renderer, 15, 17, 22, 255);
        SDL_RenderClear(renderer);
        ui.render(renderer, audio, visualizer, stats);

        auto render_t1 = std::chrono::high_resolution_clock::now();
        double render_us = std::chrono::duration<double, std::micro>(render_t1 - render_t0).count();
        float inst_render_pct = static_cast<float>((render_us * 100.0) / 16666.7);
        stats.render_cpu_pct = stats.render_cpu_pct * 0.85f + inst_render_pct * 0.15f;

        if (perf_file && total_elapsed >= next_perf_dump) {
            TrackInfo ti = audio.getTrackInfo();
            appendPerfLog(perf_file, total_elapsed, ti, stats, autoload_ok || autocfg.track_path.empty());
            next_perf_dump += 0.50f;
        }

        SDL_RenderPresent(renderer);

        if (has_autocfg && autocfg.perf_exit_sec > 0.0f && total_elapsed >= autocfg.perf_exit_sec) {
            running = false;
        }
    }

    if (perf_file) {
        TrackInfo ti = audio.getTrackInfo();
        appendPerfLog(perf_file, total_elapsed, ti, stats, autoload_ok || autocfg.track_path.empty());
        std::fclose(perf_file);
    }

    // Flush swapchain buffers with opaque black so no spectrum afterimage lingers on Home screen
    SDL_RenderSetClipRect(renderer, nullptr);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    for (int f = 0; f < 4; ++f) {
        SDL_RenderClear(renderer);
        SDL_RenderPresent(renderer);
    }

    visualizer.shutdown();
    audio.shutdown();
    ui.shutdown();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    plExit();
    romfsExit();
    return 0;
}
