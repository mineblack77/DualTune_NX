#include "UI.h"
#include "AudioEngine.h"
#include "Visualizer.h"

#ifdef __SWITCH__
#include <switch.h>
#endif

#include <dirent.h>
#include <malloc.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

std::string toLowerCopy(const std::string& s) {
    std::string out = s;
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

bool isSupportedMusicExt(const std::string& filename) {
    size_t dot = filename.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string ext = toLowerCopy(filename.substr(dot));
    return ext == ".vgm" || ext == ".vgz" || ext == ".nsf" || ext == ".nsfe" || ext == ".mp3";
}

std::string normalizePath(std::string p) {
    for (char& ch : p) {
        if (ch == '\\') ch = '/';
    }
    if (p == "." || p.empty() || p == "/") {
        p = getAppDir().empty() ? "sdmc:/" : getAppDir();
    }
    while (p.size() > 1 && p.back() == '/') {
        if (p.size() >= 2 && p[p.size() - 2] == ':') {
            break; // Keep trailing slash on drive roots such as "sdmc:/" or "romfs:/"
        }
        p.pop_back();
    }
    return p;
}

std::string joinPath(const std::string& dir, const std::string& name) {
    if (dir.empty()) return name;
    if (dir.back() == '/' || dir.back() == '\\') {
        return dir + name;
    }
    return dir + "/" + name;
}

std::string getParentDir(const std::string& path) {
    if (path.empty() || path == "/" || path == ".") return "";
    if (path.size() >= 3 && path.substr(path.size() - 2) == ":/") {
        return "";
    }
    size_t slash = path.find_last_of('/');
    if (slash == std::string::npos) return "";
    if (slash == 0) return "/";
    if (slash >= 1 && path[slash - 1] == ':') {
        return path.substr(0, slash + 1); // "sdmc:/" or "romfs:/"
    }
    return path.substr(0, slash);
}

std::string formatTime(int seconds) {
    if (seconds < 0) seconds = 0;
    int mins = seconds / 60;
    int secs = seconds % 60;
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", mins, secs);
    return std::string(buf);
}

std::string extractFileStem(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    std::string base = (slash == std::string::npos) ? path : path.substr(slash + 1);
    size_t dot = base.find_last_of('.');
    return (dot == std::string::npos) ? base : base.substr(0, dot);
}

std::string formatSizeCompact(size_t bytes) {
    char buf[32];
    if (bytes >= 1024u * 1024u) {
        std::snprintf(buf, sizeof(buf), "%.1fM", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024u) {
        std::snprintf(buf, sizeof(buf), "%uK", static_cast<unsigned>((bytes + 512u) / 1024u));
    } else {
        std::snprintf(buf, sizeof(buf), "%uB", static_cast<unsigned>(bytes));
    }
    return std::string(buf);
}

std::string midiNoteName(int note_index) {
    if (note_index < 0 || note_index >= MAX_PIANO_KEYS) return "---";
    static const char* kNotes[12] = {
        "C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-"
    };
    int midi = note_index + MIDI_NOTE_OFFSET;
    int oct = (midi / 12) - 1;
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%s%d", kNotes[midi % 12], oct);
    return std::string(buf);
}

const char* regionName(RegionSetting reg) {
    switch (reg) {
        case REGION_NTSC: return "NTSC (60Hz)";
        case REGION_PAL:  return "PAL (50Hz)";
        case REGION_AUTO:
        default:          return "AUTO";
    }
}

const char* falloffName(FalloffSpeed f) {
    switch (f) {
        case FALLOFF_SLOW: return "SLOW";
        case FALLOFF_FAST: return "FAST";
        case FALLOFF_NORMAL:
        default:           return "NORMAL";
    }
}

const char* speedName(RollSpeed s) {
    switch (s) {
        case SPEED_SLOW:      return "SLOW";
        case SPEED_FAST:      return "FAST";
        case SPEED_VERY_FAST: return "VERY FAST";
        case SPEED_NORMAL:
        default:              return "NORMAL";
    }
}

struct UIStylePalette {
    ColorRGBA app_bg;
    ColorRGBA header_bg;
    ColorRGBA nav_bg;
    ColorRGBA panel_bg;
    ColorRGBA panel_hdr_bg;
    ColorRGBA row_alt_bg;
    ColorRGBA row_sel_bg;
    ColorRGBA border;
    ColorRGBA accent;
    ColorRGBA sub_text;
    ColorRGBA footer_bg;
};

UIStylePalette getUIStylePalette(UITheme theme) {
    switch (theme) {
        case UI_THEME_MIDNIGHT_BLUE:
            return UIStylePalette{
                ColorRGBA(8, 16, 32, 255),
                ColorRGBA(12, 26, 52, 255),
                ColorRGBA(16, 32, 62, 255),
                ColorRGBA(11, 22, 44, 255),
                ColorRGBA(20, 40, 74, 255),
                ColorRGBA(16, 30, 58, 255),
                ColorRGBA(32, 88, 164, 235),
                ColorRGBA(48, 86, 142, 255),
                ColorRGBA(90, 205, 255, 255),
                ColorRGBA(165, 210, 250, 255),
                ColorRGBA(10, 20, 38, 255)
            };
        case UI_THEME_RETRO_FAMICOM:
            return UIStylePalette{
                ColorRGBA(24, 10, 14, 255),
                ColorRGBA(46, 14, 22, 255),
                ColorRGBA(56, 18, 26, 255),
                ColorRGBA(30, 13, 18, 255),
                ColorRGBA(64, 22, 30, 255),
                ColorRGBA(38, 17, 23, 255),
                ColorRGBA(124, 42, 46, 235),
                ColorRGBA(128, 68, 54, 255),
                ColorRGBA(255, 205, 70, 255),
                ColorRGBA(238, 198, 145, 255),
                ColorRGBA(32, 12, 16, 255)
            };
        case UI_THEME_SYNTHWAVE:
            return UIStylePalette{
                ColorRGBA(18, 10, 28, 255),
                ColorRGBA(30, 14, 48, 255),
                ColorRGBA(38, 18, 58, 255),
                ColorRGBA(22, 12, 36, 255),
                ColorRGBA(44, 20, 68, 255),
                ColorRGBA(30, 16, 48, 255),
                ColorRGBA(102, 32, 136, 235),
                ColorRGBA(104, 52, 138, 255),
                ColorRGBA(255, 85, 215, 255),
                ColorRGBA(225, 172, 245, 255),
                ColorRGBA(20, 10, 32, 255)
            };
        case UI_THEME_EMERALD_MATRIX:
            return UIStylePalette{
                ColorRGBA(8, 18, 14, 255),
                ColorRGBA(12, 28, 22, 255),
                ColorRGBA(16, 35, 28, 255),
                ColorRGBA(10, 22, 18, 255),
                ColorRGBA(18, 42, 32, 255),
                ColorRGBA(14, 30, 24, 255),
                ColorRGBA(24, 96, 68, 235),
                ColorRGBA(42, 96, 74, 255),
                ColorRGBA(55, 245, 165, 255),
                ColorRGBA(155, 225, 190, 255),
                ColorRGBA(10, 20, 16, 255)
            };
        case UI_THEME_SLATE_MONO:
            return UIStylePalette{
                ColorRGBA(18, 18, 20, 255),
                ColorRGBA(28, 28, 32, 255),
                ColorRGBA(34, 34, 38, 255),
                ColorRGBA(22, 22, 25, 255),
                ColorRGBA(38, 38, 44, 255),
                ColorRGBA(28, 28, 32, 255),
                ColorRGBA(72, 76, 88, 235),
                ColorRGBA(82, 86, 98, 255),
                ColorRGBA(225, 235, 250, 255),
                ColorRGBA(185, 192, 205, 255),
                ColorRGBA(20, 20, 23, 255)
            };
        case UI_THEME_CYBER_DARK:
        default:
            return UIStylePalette{
                ColorRGBA(12, 14, 20, 255),
                ColorRGBA(18, 22, 32, 255),
                ColorRGBA(22, 26, 38, 255),
                ColorRGBA(16, 20, 28, 255),
                ColorRGBA(26, 32, 46, 255),
                ColorRGBA(22, 26, 36, 255),
                ColorRGBA(38, 72, 120, 235),
                ColorRGBA(52, 62, 84, 255),
                ColorRGBA(0, 215, 255, 255),
                ColorRGBA(155, 192, 230, 255),
                ColorRGBA(14, 17, 25, 255)
            };
    }
}

const char* getUIThemeName(UITheme theme, bool jp) {
    switch (theme) {
        case UI_THEME_MIDNIGHT_BLUE:
            return jp ? "ミッドナイトブルー (Midnight Blue)" : "Midnight Blue";
        case UI_THEME_RETRO_FAMICOM:
            return jp ? "レトロ・ファミコン (Retro Famicom)" : "Retro Famicom";
        case UI_THEME_SYNTHWAVE:
            return jp ? "シンセウェーブ・紫 (Synthwave)" : "Synthwave Purple";
        case UI_THEME_EMERALD_MATRIX:
            return jp ? "エメラルド・グリーン (Emerald)" : "Emerald Matrix";
        case UI_THEME_SLATE_MONO:
            return jp ? "グラファイト・モノ (Graphite Mono)" : "Graphite Mono";
        case UI_THEME_CYBER_DARK:
        default:
            return jp ? "サイバーダーク (Cyber Dark / 標準)" : "Cyber Dark (Default)";
    }
}

ColorRGBA channelBadgeColor(int channel_type) {
    switch (channel_type) {
        case 0: return ColorRGBA(80, 210, 255, 255);
        case 1: return ColorRGBA(120, 240, 160, 255);
        case 2: return ColorRGBA(255, 210, 90, 255);
        case 3: return ColorRGBA(255, 110, 140, 255);
        case 4: return ColorRGBA(205, 130, 255, 255);
        default: return ColorRGBA(255, 160, 80, 255);
    }
}

size_t trimUtf8OneChar(const std::string& s, size_t len) {
    if (len == 0) return 0;
    size_t i = len - 1;
    while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) {
        --i;
    }
    return i;
}

constexpr int kSettingsRowCount = 24;
constexpr int kSpectrumBarChoices[] = { 24, 36, 48, 64, 96 };
constexpr int kLoopTimeoutChoices[] = { 0, 60, 120, 180, 240, 300 };

} // namespace

UIController::UIController() {
    updateLayout();
}

UIController::~UIController() {
    shutdown();
}

bool UIController::init(SDL_Renderer* renderer, int width, int height) {
    cached_renderer = renderer;
    screen_w = std::max(640, width);
    screen_h = std::max(360, height);
    ui_scale = static_cast<float>(screen_h) / 720.0f;

    if (TTF_WasInit() == 0 && TTF_Init() != 0) {
        std::fprintf(stderr, "[UI] TTF_Init failed: %s\n", TTF_GetError());
        return false;
    }

    loadFonts();
    updateLayout();
    return true;
}

void UIController::shutdown() {
    clearTextCache();
    closeFonts();
    if (TTF_WasInit() != 0) {
        TTF_Quit();
    }
    cached_renderer = nullptr;
}

void UIController::resize(int width, int height) {
    width = std::max(640, width);
    height = std::max(360, height);
    if (width == screen_w && height == screen_h) return;

    screen_w = width;
    screen_h = height;
    ui_scale = static_cast<float>(screen_h) / 720.0f;
    clearTextCache();
    loadFonts();
    updateLayout();
    ensureSelectionVisible();
}

bool UIController::loadFonts() {
    closeFonts();

    const int pt_large = std::max(16, static_cast<int>(std::round(22.0f * ui_scale)));
    const int pt_medium = std::max(13, static_cast<int>(std::round(17.0f * ui_scale)));
    const int pt_small = std::max(11, static_cast<int>(std::round(14.0f * ui_scale)));

#ifdef __SWITCH__
    PlFontData font_data{};
    if (R_SUCCEEDED(plGetSharedFontByType(&font_data, PlSharedFontType_Standard)) &&
        font_data.address && font_data.size > 0) {
        font_large = TTF_OpenFontRW(SDL_RWFromConstMem(font_data.address, static_cast<int>(font_data.size)), 1, pt_large);
        font_medium = TTF_OpenFontRW(SDL_RWFromConstMem(font_data.address, static_cast<int>(font_data.size)), 1, pt_medium);
        font_small = TTF_OpenFontRW(SDL_RWFromConstMem(font_data.address, static_cast<int>(font_data.size)), 1, pt_small);
    }
#endif

    if (!font_large) {
        font_large = TTF_OpenFont("romfs:/fonts/DejaVuSans-Bold.ttf", pt_large);
        if (!font_large) font_large = TTF_OpenFont("romfs:/fonts/DejaVuSans.ttf", pt_large);
    }
    if (!font_medium) {
        font_medium = TTF_OpenFont("romfs:/fonts/DejaVuSans.ttf", pt_medium);
    }
    if (!font_small) {
        font_small = TTF_OpenFont("romfs:/fonts/DejaVuSans.ttf", pt_small);
    }

    return font_large != nullptr && font_medium != nullptr && font_small != nullptr;
}

void UIController::closeFonts() {
    if (font_large) { TTF_CloseFont(font_large); font_large = nullptr; }
    if (font_medium) { TTF_CloseFont(font_medium); font_medium = nullptr; }
    if (font_small) { TTF_CloseFont(font_small); font_small = nullptr; }
}

void UIController::clearTextCache() {
    for (auto& kv : text_cache) {
        if (kv.second.tex) {
            SDL_DestroyTexture(kv.second.tex);
        }
    }
    text_cache.clear();
}

void UIController::updateLayout() {
    auto sc = [&](int base) {
        return std::max(1, static_cast<int>(std::round(static_cast<float>(base) * ui_scale)));
    };

    const int header_h = sc(64);
    const int nav_h = sc(40);
    const int seek_h = sc(32);
    const int footer_h = sc(34);
    const int body_y = header_h + nav_h;
    const int body_h = std::max(120, screen_h - body_y - seek_h - footer_h);
    const int left_w = static_cast<int>(std::round(static_cast<float>(screen_w) * 0.38f));
    const int bhdr_h = sc(34);

    item_height = sc(38);

    header_rect      = { 0, 0, screen_w, header_h };
    nav_rect         = { 0, header_h, screen_w, nav_h };
    browser_hdr_rect = { 0, body_y, left_w, bhdr_h };
    browser_rect     = { 0, body_y + bhdr_h, left_w, std::max(32, body_h - bhdr_h) };
    visualizer_rect  = { left_w, body_y, screen_w - left_w, body_h };
    full_tab_rect    = { 0, body_y, screen_w, body_h };
    seekbar_rect     = { 0, body_y + body_h, screen_w, seek_h };
    footer_rect      = { 0, screen_h - footer_h, screen_w, footer_h };

    int x = sc(56);
    const int tab_w = sc(160);
    const int tab_gap = sc(10);
    for (int i = 0; i < TAB_COUNT; i++) {
        tab_btn_rects[i] = { x, nav_rect.y + sc(5), tab_w, nav_rect.h - sc(10) };
        x += tab_w + tab_gap;
    }
}

void UIController::setTab(ViewTab tab) {
    current_tab = tab;
}

void UIController::showToast(const std::string& msg, uint32_t duration_ms) {
    toast_message = msg;
    toast_timer_sec = static_cast<float>(duration_ms) / 1000.0f;
}

void UIController::setDirectory(const std::string& path) {
    std::string norm = normalizePath(path);
    scanDirectory(norm);
}

void UIController::scanDirectory(const std::string& path) {
    std::vector<FileItem> dirs;
    std::vector<FileItem> files;

    DIR* dir = opendir(path.c_str());
    if (!dir) {
        showToast("Cannot open dir: " + path, 2200);
        if (current_path.empty()) {
            current_path = path;
            file_items.clear();
            cursor_index = 0;
        }
        return;
    }

    current_path = path;
    file_items.clear();
    playing_file_index = -1;

    struct dirent* ent;
    while ((ent = readdir(dir)) != nullptr) {
        std::string name = ent->d_name;
        if (name == "." || name == "..") continue;

        FileItem item;
        item.name = name;
        item.full_path = joinPath(current_path, name);

        struct stat st{};
        bool is_dir = (ent->d_type == DT_DIR);
        if (stat(item.full_path.c_str(), &st) == 0) {
            is_dir = S_ISDIR(st.st_mode);
            if (!is_dir && st.st_size > 0) {
                item.file_size = static_cast<size_t>(st.st_size);
            }
        }
        item.is_directory = is_dir;

        if (is_dir) {
            if (!name.empty() && name[0] != '.') {
                dirs.push_back(std::move(item));
            }
        } else if (isSupportedMusicExt(name)) {
            if (name.find("[1]") != std::string::npos) {
                item.is_multi_part = true;
                item.part_number = 1;
            } else if (name.find("[2]") != std::string::npos) {
                item.is_multi_part = true;
                item.part_number = 2;
            }
            files.push_back(std::move(item));
        }
    }
    closedir(dir);

    auto ciLess = [](const FileItem& a, const FileItem& b) {
        return toLowerCopy(a.name) < toLowerCopy(b.name);
    };
    std::sort(dirs.begin(), dirs.end(), ciLess);
    std::sort(files.begin(), files.end(), ciLess);

    std::string parent = getParentDir(current_path);
    if (!parent.empty()) {
        FileItem up;
        up.name = "..";
        up.full_path = parent;
        up.is_directory = true;
        file_items.push_back(std::move(up));
    }

    for (auto& d : dirs) file_items.push_back(std::move(d));
    for (auto& f : files) file_items.push_back(std::move(f));

    cursor_index = 0;
    for (size_t i = 0; i < file_items.size(); ++i) {
        if (!file_items[i].is_directory) {
            cursor_index = static_cast<int>(i);
            break;
        }
    }
    scroll_offset_y = 0.0f;
    target_scroll_y = 0.0f;
    ensureSelectionVisible();
}

bool UIController::selectFileByPath(const std::string& filepath) {
    std::string norm = normalizePath(filepath);
    std::string parent = getParentDir(norm);
    if (!parent.empty() && parent != current_path) {
        scanDirectory(parent);
    }
    for (size_t i = 0; i < file_items.size(); ++i) {
        if (!file_items[i].is_directory && normalizePath(file_items[i].full_path) == norm) {
            cursor_index = static_cast<int>(i);
            playing_file_index = static_cast<int>(i);
            ensureSelectionVisible();
            return true;
        }
    }
    return false;
}

void UIController::ensureSelectionVisible() {
    if (file_items.empty()) {
        cursor_index = 0;
        target_scroll_y = 0.0f;
        return;
    }
    cursor_index = std::max(0, std::min(cursor_index, static_cast<int>(file_items.size()) - 1));

    float item_top = static_cast<float>(cursor_index * item_height);
    float item_bot = item_top + static_cast<float>(item_height);
    float view_h = static_cast<float>(browser_rect.h);
    float max_scroll = std::max(0.0f, static_cast<float>(file_items.size() * item_height) - view_h);

    if (item_top < target_scroll_y) {
        target_scroll_y = item_top;
    } else if (item_bot > target_scroll_y + view_h) {
        target_scroll_y = item_bot - view_h;
    }
    target_scroll_y = std::max(0.0f, std::min(target_scroll_y, max_scroll));
}

void UIController::activateSelectedFileOrToggle(AudioEngine& audio, Visualizer& visualizer) {
    if (file_items.empty() || cursor_index < 0 || cursor_index >= static_cast<int>(file_items.size())) {
        return;
    }

    const FileItem& sel = file_items[cursor_index];
    if (sel.is_directory) {
        scanDirectory(sel.full_path);
        return;
    }

    // Unified A-button requirement:
    // If this selected file is already loaded and playing, toggle Play/Pause; otherwise load & play it.
    bool same_loaded = audio.isPlaying() &&
                       (cursor_index == playing_file_index ||
                        (!audio.getLoadedFilePath().empty() &&
                         normalizePath(sel.full_path) == normalizePath(audio.getLoadedFilePath())));

    if (same_loaded) {
        audio.togglePause();
        showToast(audio.isPaused() ? "Paused" : "Resumed", 1100);
        return;
    }

    visualizer.resetPianoRoll();
    if (audio.loadFile(sel.full_path)) {
        audio.play();
        playing_file_index = cursor_index;
        mixer_cursor = 0;
        TrackInfo ti = audio.getTrackInfo();
        showToast((ti.is_dual_mode ? "Dual Sync: " : "Playing: ") + sel.name, 1600);
    } else {
        showToast("Load failed: " + sel.name, 2200);
    }
}

void UIController::nextFile(AudioEngine& audio, Visualizer& visualizer) {
    if (file_items.empty()) return;
    int n = static_cast<int>(file_items.size());
    int start = (playing_file_index >= 0) ? playing_file_index : cursor_index;

    for (int step = 1; step <= n; ++step) {
        int idx = (start + step) % n;
        if (!file_items[idx].is_directory) {
            cursor_index = idx;
            ensureSelectionVisible();
            visualizer.resetPianoRoll();
            if (audio.loadFile(file_items[idx].full_path)) {
                audio.play();
                playing_file_index = idx;
                mixer_cursor = 0;
                showToast("Playing: " + file_items[idx].name, 1600);
            } else {
                showToast("Failed: " + file_items[idx].name, 2000);
            }
            return;
        }
    }
}

void UIController::prevFile(AudioEngine& audio, Visualizer& visualizer) {
    if (file_items.empty()) return;
    int n = static_cast<int>(file_items.size());
    int start = (playing_file_index >= 0) ? playing_file_index : cursor_index;

    for (int step = 1; step <= n; ++step) {
        int idx = (start - step + n) % n;
        if (!file_items[idx].is_directory) {
            cursor_index = idx;
            ensureSelectionVisible();
            visualizer.resetPianoRoll();
            if (audio.loadFile(file_items[idx].full_path)) {
                audio.play();
                playing_file_index = idx;
                mixer_cursor = 0;
                showToast("Playing: " + file_items[idx].name, 1600);
            } else {
                showToast("Failed: " + file_items[idx].name, 2000);
            }
            return;
        }
    }
}

void UIController::handlePadInput(uint64_t kDown,
                                  uint64_t kHeld,
                                  uint64_t kUp,
                                  int stick_lx,
                                  int stick_ly,
                                  int stick_rx,
                                  int stick_ry,
                                  float delta_time,
                                  AudioEngine& audio,
                                  Visualizer& visualizer,
                                  bool& out_quit) {
#ifdef __SWITCH__
    if (vol_toast_cooldown > 0.0f) {
        vol_toast_cooldown = std::max(0.0f, vol_toast_cooldown - delta_time);
    }

    // Delete confirmation modal blocks all underlying controls until A (Confirm) or B (Cancel)
    if (delete_confirm_open) {
        b_hold_timer = 0.0f;
        b_exit_triggered = false;
        y_hold_timer = 0.0f;
        y_unload_triggered = false;
        x_hold_timer = 0.0f;
        x_fullscreen_triggered = false;
        r3_hold_timer = 0.0f;
        r3_delete_triggered = false;

        const bool jp = (general_config.language == LANG_JP);
        if (kDown & HidNpadButton_A) {
            const std::string target_norm = normalizePath(delete_target_path);
            const TrackInfo cur_ti = audio.getTrackInfo();
            const bool matches_main = !audio.getLoadedFilePath().empty() &&
                                      normalizePath(audio.getLoadedFilePath()) == target_norm;
            const bool matches_sub = cur_ti.is_dual_mode && !cur_ti.secondary_filename.empty() &&
                                     normalizePath(cur_ti.secondary_filename) == target_norm;
            if (matches_main || matches_sub) {
                audio.stopAndUnload();
                visualizer.resetPianoRoll();
                playing_file_index = -1;
                mixer_cursor = 0;
            }

            if (std::remove(delete_target_path.c_str()) == 0) {
                const int old_cur = cursor_index;
                const std::string del_name = delete_target_name;
                scanDirectory(current_path);
                if (!file_items.empty()) {
                    cursor_index = std::clamp(old_cur, 0, static_cast<int>(file_items.size()) - 1);
                    if (!audio.getLoadedFilePath().empty()) {
                        const std::string loaded_norm = normalizePath(audio.getLoadedFilePath());
                        for (size_t i = 0; i < file_items.size(); ++i) {
                            if (!file_items[i].is_directory &&
                                normalizePath(file_items[i].full_path) == loaded_norm) {
                                playing_file_index = static_cast<int>(i);
                                break;
                            }
                        }
                    }
                    ensureSelectionVisible();
                }
                showToast(jp ? ("削除しました: " + del_name) : ("Deleted: " + del_name), 1800);
            } else {
                showToast(jp ? ("削除に失敗しました: " + delete_target_name)
                             : ("Delete failed: " + delete_target_name), 2200);
            }
            delete_confirm_open = false;
            delete_target_path.clear();
            delete_target_name.clear();
        } else if (kDown & HidNpadButton_B) {
            delete_confirm_open = false;
            delete_target_path.clear();
            delete_target_name.clear();
            showToast(jp ? "削除をキャンセルしました" : "Delete cancelled", 1100);
        }
        return;
    }

    // Hold B button (>= 1.2s) to exit app; short tap triggers tab-specific Back/Up
    bool b_short_press = false;
    if (kUp & HidNpadButton_B) {
        if (!b_exit_triggered && b_hold_timer < 0.35f) {
            b_short_press = true;
        }
        b_hold_timer = 0.0f;
        b_exit_triggered = false;
    } else if (kHeld & HidNpadButton_B) {
        float prev_timer = b_hold_timer;
        b_hold_timer += delta_time;
        if (prev_timer < 0.35f && b_hold_timer >= 0.35f) {
            showToast("Hold [B] to Exit...", 1000);
        }
        if (b_hold_timer >= 1.2f) {
            b_exit_triggered = true;
            out_quit = true;
            return;
        }
    } else {
        b_hold_timer = 0.0f;
        b_exit_triggered = false;
    }

    // - / + Buttons: Previous / Next file
    if (kDown & HidNpadButton_Minus) {
        prevFile(audio, visualizer);
    }
    if (kDown & HidNpadButton_Plus) {
        nextFile(audio, visualizer);
    }

    // Right Stick Click (R3): Short tap = Debug Overlay; Hold (>= 0.75s) in PLAYER = Delete File Confirmation
    bool r3_short_press = false;
    if (kUp & HidNpadButton_StickR) {
        if (!r3_delete_triggered && r3_hold_timer < 0.35f) {
            r3_short_press = true;
        }
        r3_hold_timer = 0.0f;
        r3_delete_triggered = false;
    } else if (kHeld & HidNpadButton_StickR) {
        float prev_timer = r3_hold_timer;
        r3_hold_timer += delta_time;
        if (!visualizer_fullscreen && current_tab == TAB_PLAYER &&
            !file_items.empty() && cursor_index >= 0 &&
            cursor_index < static_cast<int>(file_items.size()) &&
            !file_items[cursor_index].is_directory) {
            const bool jp = (general_config.language == LANG_JP);
            if (prev_timer < 0.30f && r3_hold_timer >= 0.30f) {
                showToast(jp ? "[R3] 長押しでファイル削除確認..." : "Hold [R3] to Delete File...", 900);
            }
            if (!r3_delete_triggered && r3_hold_timer >= 0.75f) {
                r3_delete_triggered = true;
                delete_confirm_open = true;
                delete_target_path = file_items[cursor_index].full_path;
                delete_target_name = file_items[cursor_index].name;
                return;
            }
        }
    } else {
        r3_hold_timer = 0.0f;
        r3_delete_triggered = false;
    }

    if (r3_short_press) {
        show_debug_overlay = !show_debug_overlay;
        visualizer.setShowDebugOverlay(show_debug_overlay);
        dbg_refresh_timer = 0.0f;
    }

    // X Button: Short tap = Cycle visualizer mode; Hold (>= 0.55s) = Toggle Fullscreen Visualizer
    bool x_short_press = false;
    if (kUp & HidNpadButton_X) {
        if (!x_fullscreen_triggered && x_hold_timer < 0.35f) {
            x_short_press = true;
        }
        x_hold_timer = 0.0f;
        x_fullscreen_triggered = false;
    } else if (kHeld & HidNpadButton_X) {
        x_hold_timer += delta_time;
        if (!x_fullscreen_triggered && x_hold_timer >= 0.55f) {
            x_fullscreen_triggered = true;
            visualizer_fullscreen = !visualizer_fullscreen;
            const bool jp = (general_config.language == LANG_JP);
            if (visualizer_fullscreen) {
                showToast(jp ? "フルスクリーン表示 (X長押し/Bで解除)" : "Fullscreen Vis (Hold X / B to exit)", 1400);
            } else {
                showToast(jp ? "通常表示に戻しました" : "Normal View", 1200);
            }
        }
    } else {
        x_hold_timer = 0.0f;
        x_fullscreen_triggered = false;
    }

    if (x_short_press) {
        visualizer.toggleMode();
        showToast(std::string("Vis: ") + visualizer.getModeName(), 1200);
    }

    // ZL / ZR: Switch tabs (exiting fullscreen if active)
    if (kDown & HidNpadButton_ZL) {
        visualizer_fullscreen = false;
        int t = (static_cast<int>(current_tab) + TAB_COUNT - 1) % TAB_COUNT;
        current_tab = static_cast<ViewTab>(t);
    }
    if (kDown & HidNpadButton_ZR) {
        visualizer_fullscreen = false;
        int t = (static_cast<int>(current_tab) + 1) % TAB_COUNT;
        current_tab = static_cast<ViewTab>(t);
    }

    // Y Button: Short tap = Global Play/Pause toggle; Hold (>= 0.85s) = Unload current track
    bool y_short_press = false;
    const bool has_loaded_track = audio.isPlaying() || !audio.getLoadedFilePath().empty();
    if (kUp & HidNpadButton_Y) {
        if (!y_unload_triggered && y_hold_timer < 0.35f) {
            y_short_press = true;
        }
        y_hold_timer = 0.0f;
        y_unload_triggered = false;
    } else if (kHeld & HidNpadButton_Y) {
        float prev_timer = y_hold_timer;
        y_hold_timer += delta_time;
        if (has_loaded_track) {
            const bool jp = (general_config.language == LANG_JP);
            if (prev_timer < 0.30f && y_hold_timer >= 0.30f) {
                showToast(jp ? "[Y] 長押しで曲をアンロード..." : "Hold [Y] to Unload...", 900);
            }
            if (!y_unload_triggered && y_hold_timer >= 0.85f) {
                y_unload_triggered = true;
                audio.stopAndUnload();
                visualizer.resetPianoRoll();
                playing_file_index = -1;
                mixer_cursor = 0;
                showToast(jp ? "曲をアンロードしました" : "Track unloaded", 1400);
            }
        }
    } else {
        y_hold_timer = 0.0f;
        y_unload_triggered = false;
    }

    if (y_short_press) {
        const bool jp = (general_config.language == LANG_JP);
        if (audio.isPlaying()) {
            audio.togglePause();
            showToast(audio.isPaused() ? (jp ? "一時停止" : "Paused")
                                       : (jp ? "再生再開" : "Resumed"), 900);
        } else if (current_tab == TAB_PLAYER) {
            activateSelectedFileOrToggle(audio, visualizer);
        } else {
            showToast(jp ? "曲を選択してください" : "No track playing", 1000);
        }
    }

    // Right Stick Up / Down: Master volume adjustment (disabled by default; enable in Settings)
    if (audio.isRStickVolumeEnabled() && std::abs(stick_ry) > 8000) {
        float norm_y = static_cast<float>(stick_ry) / 32767.0f;
        float nv = std::clamp(audio.getMasterVolume() + norm_y * 0.65f * delta_time, 0.0f, 1.5f);
        audio.setMasterVolume(nv);
        if (vol_toast_cooldown <= 0.0f) {
            char vbuf[32];
            std::snprintf(vbuf, sizeof(vbuf), "Master Vol: %d%%", static_cast<int>(nv * 100.0f + 0.5f));
            showToast(vbuf, 800);
            vol_toast_cooldown = 0.20f;
        }
    }

    // Right Stick Left / Right: Quick seek -5s / +5s
    int rx_dir = (stick_rx > 20000) ? 1 : ((stick_rx < -20000) ? -1 : 0);
    if (rx_dir != 0 && rx_dir != prev_rx_dir) {
        audio.skipSeconds(rx_dir * 5);
        visualizer.resetPianoRoll();
    }
    prev_rx_dir = rx_dir;

    // Navigation directions: D-pad + Left Stick Up/Down (excluding Right Stick!)
    (void)stick_lx;
    uint64_t up_mask = HidNpadButton_Up | HidNpadButton_StickLUp;
    uint64_t down_mask = HidNpadButton_Down | HidNpadButton_StickLDown;
    if (stick_ly > 16000) kHeld |= HidNpadButton_StickLUp;
    if (stick_ly < -16000) kHeld |= HidNpadButton_StickLDown;

    uint64_t cur_dir = 0;
    if (kHeld & up_mask) cur_dir |= HidNpadButton_Up;
    if (kHeld & down_mask) cur_dir |= HidNpadButton_Down;
    if (kHeld & HidNpadButton_Left) cur_dir |= HidNpadButton_Left;
    if (kHeld & HidNpadButton_Right) cur_dir |= HidNpadButton_Right;

    uint64_t down_edge = 0;
    if (kDown & up_mask) down_edge |= HidNpadButton_Up;
    if (kDown & down_mask) down_edge |= HidNpadButton_Down;
    if (kDown & HidNpadButton_Left) down_edge |= HidNpadButton_Left;
    if (kDown & HidNpadButton_Right) down_edge |= HidNpadButton_Right;

    uint64_t dir_pulse = down_edge;
    if (cur_dir != 0 && cur_dir == held_dir_mask) {
        dir_hold_timer += delta_time;
        if (dir_hold_timer >= 0.28f) {
            dir_repeat_timer += delta_time;
            if (dir_repeat_timer >= 0.07f) {
                dir_repeat_timer -= 0.07f;
                dir_pulse |= cur_dir;
            }
        }
    } else {
        held_dir_mask = cur_dir;
        dir_hold_timer = 0.0f;
        dir_repeat_timer = 0.0f;
    }

    if (visualizer_fullscreen) {
        if (b_short_press) {
            const bool jp = (general_config.language == LANG_JP);
            visualizer_fullscreen = false;
            showToast(jp ? "通常表示に戻しました" : "Normal View", 1000);
        }
        return;
    }

    if (current_tab == TAB_PLAYER) {
        if (!file_items.empty()) {
            const int n = static_cast<int>(file_items.size());
            const int page_step = std::max(5, (browser_rect.h / std::max(1, item_height)) - 1);

            if (dir_pulse & HidNpadButton_Up) {
                cursor_index = (down_edge & HidNpadButton_Up)
                    ? ((cursor_index - 1 + n) % n)
                    : std::max(0, cursor_index - 1);
                ensureSelectionVisible();
            }
            if (dir_pulse & HidNpadButton_Down) {
                cursor_index = (down_edge & HidNpadButton_Down)
                    ? ((cursor_index + 1) % n)
                    : std::min(n - 1, cursor_index + 1);
                ensureSelectionVisible();
            }

            // L / R: Page scroll in file browser
            if (kDown & HidNpadButton_L) {
                cursor_index = std::max(0, cursor_index - page_step);
                ensureSelectionVisible();
            }
            if (kDown & HidNpadButton_R) {
                cursor_index = std::min(n - 1, cursor_index + page_step);
                ensureSelectionVisible();
            }
        }

        // D-Pad Left / Right: Previous / Next track within the same file
        if ((dir_pulse & HidNpadButton_Left) && (down_edge & HidNpadButton_Left)) {
            if (audio.getTotalTrackCount() > 1) {
                audio.prevTrack();
                visualizer.resetPianoRoll();
            } else if (audio.isPlaying()) {
                showToast("Single Track (1/1)", 900);
            }
        }
        if ((dir_pulse & HidNpadButton_Right) && (down_edge & HidNpadButton_Right)) {
            if (audio.getTotalTrackCount() > 1) {
                audio.nextTrack();
                visualizer.resetPianoRoll();
            } else if (audio.isPlaying()) {
                showToast("Single Track (1/1)", 900);
            }
        }

        // A Button: Unified Open / Play / Pause toggle
        if (kDown & HidNpadButton_A) {
            activateSelectedFileOrToggle(audio, visualizer);
        }

        // B Button (short tap): Return to parent folder
        if (b_short_press) {
            std::string parent = getParentDir(current_path);
            if (!parent.empty()) {
                scanDirectory(parent);
            } else {
                audio.stop();
                showToast("Stopped", 1000);
            }
        }
    } else if (current_tab == TAB_MIXER) {
        if (kDown & HidNpadButton_L) {
            int t = (static_cast<int>(current_tab) + TAB_COUNT - 1) % TAB_COUNT;
            current_tab = static_cast<ViewTab>(t);
            return;
        }
        if (kDown & HidNpadButton_R) {
            int t = (static_cast<int>(current_tab) + 1) % TAB_COUNT;
            current_tab = static_cast<ViewTab>(t);
            return;
        }

        audio.getChannelInfos(ui_channels_buf);
        const std::vector<ChannelInfo>& chs = ui_channels_buf;
        const int part_rows = audio.hasSecondaryTrack() ? 2 : 1;
        const int total_rows = part_rows + static_cast<int>(chs.size());

        if (total_rows > 0) {
            mixer_cursor = std::clamp(mixer_cursor, 0, total_rows - 1);
            if (dir_pulse & HidNpadButton_Up) {
                mixer_cursor = (mixer_cursor - 1 + total_rows) % total_rows;
            }
            if (dir_pulse & HidNpadButton_Down) {
                mixer_cursor = (mixer_cursor + 1) % total_rows;
            }

            if (mixer_cursor == 0) {
                if (dir_pulse & HidNpadButton_Left) {
                    audio.setMainPartVolume(audio.getMainPartVolume() - 0.05f);
                }
                if (dir_pulse & HidNpadButton_Right) {
                    audio.setMainPartVolume(audio.getMainPartVolume() + 0.05f);
                }
                if (kDown & HidNpadButton_A) {
                    audio.setMainPartVolume(1.0f);
                }
            } else if (audio.hasSecondaryTrack() && mixer_cursor == 1) {
                if (dir_pulse & HidNpadButton_Left) {
                    audio.setSubPartVolume(audio.getSubPartVolume() - 0.05f);
                }
                if (dir_pulse & HidNpadButton_Right) {
                    audio.setSubPartVolume(audio.getSubPartVolume() + 0.05f);
                }
                if (kDown & HidNpadButton_A) {
                    audio.setSubPartVolume(1.0f);
                }
            } else {
                int ch_idx = mixer_cursor - part_rows;
                if (ch_idx >= 0 && ch_idx < static_cast<int>(chs.size())) {
                    if (dir_pulse & HidNpadButton_Left) {
                        audio.setChannelVolume(ch_idx, std::max(0.0f, chs[ch_idx].user_volume - 0.05f));
                    }
                    if (dir_pulse & HidNpadButton_Right) {
                        audio.setChannelVolume(ch_idx, std::min(1.0f, chs[ch_idx].user_volume + 0.05f));
                    }
                    if (kDown & HidNpadButton_A) {
                        audio.toggleChannelMute(ch_idx);
                    }
                }
            }
        }

        if (b_short_press) {
            current_tab = TAB_PLAYER;
        }
    } else if (current_tab == TAB_SETTINGS) {
        if (kDown & HidNpadButton_L) {
            int t = (static_cast<int>(current_tab) + TAB_COUNT - 1) % TAB_COUNT;
            current_tab = static_cast<ViewTab>(t);
            return;
        }
        if (kDown & HidNpadButton_R) {
            int t = (static_cast<int>(current_tab) + 1) % TAB_COUNT;
            current_tab = static_cast<ViewTab>(t);
            return;
        }

        if (dir_pulse & HidNpadButton_Up) {
            settings_cursor = (settings_cursor - 1 + kSettingsRowCount) % kSettingsRowCount;
        }
        if (dir_pulse & HidNpadButton_Down) {
            settings_cursor = (settings_cursor + 1) % kSettingsRowCount;
        }

        int delta = 0;
        if (dir_pulse & HidNpadButton_Left) delta = -1;
        else if (dir_pulse & HidNpadButton_Right) delta = +1;
        else if (kDown & HidNpadButton_A) delta = +1;

        if (delta != 0) {
            AudioConfig acfg = audio.getConfig();
            VisualConfig vcfg = visualizer.getConfig();
            const bool jp = (general_config.language == LANG_JP);

            switch (settings_cursor) {
                case 0: { // Language (EN / JP)
                    int l = (static_cast<int>(general_config.language) + delta + LANG_COUNT) % LANG_COUNT;
                    general_config.language = static_cast<AppLanguage>(l);
                    break;
                }
                case 1: { // Default Startup Directory
                    if (kDown & HidNpadButton_A) {
                        general_config.startup_dir = current_path;
                        showToast(jp ? ("起動フォルダ設定: " + current_path)
                                     : ("Startup dir set: " + current_path), 1600);
                    } else {
                        std::vector<std::string> presets;
                        presets.emplace_back("");
                        if (!current_path.empty()) presets.push_back(current_path);
                        presets.emplace_back("sdmc:/music");
                        presets.emplace_back("sdmc:/switch/DualTune_NX/music");
                        presets.emplace_back("sdmc:/");
                        int idx = 0;
                        for (int i = 0; i < static_cast<int>(presets.size()); ++i) {
                            if (presets[i] == general_config.startup_dir) { idx = i; break; }
                        }
                        idx = (idx + delta + static_cast<int>(presets.size())) % static_cast<int>(presets.size());
                        general_config.startup_dir = presets[idx];
                    }
                    break;
                }
                case 2: // Dual Sync Playback
                    audio.setDualEnabled(!acfg.dual_enabled);
                    break;
                case 3: // Right Stick Volume (Up/Down)
                    audio.setRStickVolumeEnabled(!acfg.rstick_volume_enabled);
                    break;
                case 4: { // Note Volume Visual (OFF / Brightness / Opacity)
                    int vm = (static_cast<int>(vcfg.volume_visual) + delta + VOL_VIS_COUNT) % VOL_VIS_COUNT;
                    visualizer.setVolumeVisualMode(static_cast<VolumeVisualMode>(vm));
                    break;
                }
                case 5: { // Note Volume Effect Depth (LOW / MEDIUM / HIGH)
                    int vd = (static_cast<int>(vcfg.volume_depth) + delta + VOL_DEPTH_COUNT) % VOL_DEPTH_COUNT;
                    visualizer.setVolumeEffectDepth(static_cast<VolumeEffectDepth>(vd));
                    break;
                }
                case 6: { // Note Volume Range / Sensitivity (0-15 / 0-13 / 0-10)
                    int vr = (static_cast<int>(vcfg.volume_max_range) + delta + VOL_RANGE_COUNT) % VOL_RANGE_COUNT;
                    visualizer.setVolumeMaxRange(static_cast<VolumeMaxRange>(vr));
                    break;
                }
                case 7: { // Piano Roll Octaves (4 / 6 / ~8 Oct)
                    int o = (static_cast<int>(vcfg.piano_octaves) + delta + PIANO_OCT_COUNT) % PIANO_OCT_COUNT;
                    visualizer.setPianoOctaveMode(static_cast<PianoOctaveMode>(o));
                    break;
                }
                case 8: { // Region Timing
                    int r = (static_cast<int>(acfg.region) + delta + 3) % 3;
                    audio.setRegion(static_cast<RegionSetting>(r));
                    break;
                }
                case 9: { // Master Volume
                    float v = std::clamp(acfg.master_volume + static_cast<float>(delta) * 0.05f, 0.0f, 1.5f);
                    audio.setMasterVolume(v);
                    break;
                }
                case 10: { // Part [1] Volume
                    float v = std::clamp(acfg.main_part_volume + static_cast<float>(delta) * 0.05f, 0.0f, 1.5f);
                    audio.setMainPartVolume(v);
                    break;
                }
                case 11: { // Part [2] Volume
                    float v = std::clamp(acfg.sub_part_volume + static_cast<float>(delta) * 0.05f, 0.0f, 1.5f);
                    audio.setSubPartVolume(v);
                    break;
                }
                case 12: // Auto-Next Track
                    audio.setAutoNextOnEnd(!acfg.auto_next_on_end);
                    break;
                case 13: { // Loop Timeout
                    constexpr int num_choices = static_cast<int>(sizeof(kLoopTimeoutChoices) / sizeof(kLoopTimeoutChoices[0]));
                    int idx = 0;
                    for (int i = 0; i < num_choices; ++i) {
                        if (kLoopTimeoutChoices[i] == acfg.loop_timeout_sec) { idx = i; break; }
                    }
                    idx = (idx + delta + num_choices) % num_choices;
                    audio.setLoopTimeout(kLoopTimeoutChoices[idx]);
                    break;
                }
                case 14: { // Visualizer Mode
                    int m = (static_cast<int>(visualizer.getMode()) + delta + VIS_MODE_COUNT) % VIS_MODE_COUNT;
                    visualizer.setMode(static_cast<VisualizerMode>(m));
                    break;
                }
                case 15: { // Spectrum Bars
                    constexpr int num_choices = static_cast<int>(sizeof(kSpectrumBarChoices) / sizeof(kSpectrumBarChoices[0]));
                    int idx = 2; // 48
                    for (int i = 0; i < num_choices; ++i) {
                        if (kSpectrumBarChoices[i] == vcfg.spectrum_bars) { idx = i; break; }
                    }
                    idx = (idx + delta + num_choices) % num_choices;
                    visualizer.setSpectrumBars(kSpectrumBarChoices[idx]);
                    break;
                }
                case 16: { // Falloff Speed
                    int f = (static_cast<int>(vcfg.falloff) + delta + 3) % 3;
                    visualizer.setFalloffSpeed(static_cast<FalloffSpeed>(f));
                    break;
                }
                case 17: { // Piano Roll Speed
                    int sp = (static_cast<int>(vcfg.roll_speed) + delta + 4) % 4;
                    visualizer.setSpeed(static_cast<RollSpeed>(sp));
                    break;
                }
                case 18: { // Piano Roll Color Theme
                    int th = (static_cast<int>(vcfg.color_theme) + delta + THEME_COUNT) % THEME_COUNT;
                    visualizer.setColorTheme(static_cast<ColorTheme>(th));
                    break;
                }
                case 19: { // Audio Spectrum Color
                    int sc = (static_cast<int>(vcfg.spectrum_color) + delta + SPEC_COLOR_COUNT) % SPEC_COLOR_COUNT;
                    visualizer.setSpectrumColorMode(static_cast<SpectrumColorMode>(sc));
                    break;
                }
                case 20: { // UI Color / Style Theme
                    int ut = (static_cast<int>(general_config.ui_theme) + delta + UI_THEME_COUNT) % UI_THEME_COUNT;
                    general_config.ui_theme = static_cast<UITheme>(ut);
                    break;
                }
                case 21: // System Debug Overlay
                    show_debug_overlay = !show_debug_overlay;
                    visualizer.setShowDebugOverlay(show_debug_overlay);
                    break;
                case 22: { // Save Settings
                    if (kDown & HidNpadButton_A) {
                        vcfg.vis_mode = visualizer.getMode();
                        vcfg.show_debug_overlay = show_debug_overlay;
                        bool ok = saveSettingsHelper(audio.getConfig(), vcfg, general_config);
                        showToast(ok ? (jp ? "設定を保存しました！" : "Settings saved!")
                                     : (jp ? "設定の保存に失敗しました" : "Save failed!"), 1600);
                    }
                    break;
                }
                case 23: { // Reset Settings
                    if (kDown & HidNpadButton_A) {
                        resetSettingsHelper(acfg, vcfg, general_config);
                        audio.applyConfig(acfg);
                        visualizer.applyConfig(vcfg);
                        show_debug_overlay = vcfg.show_debug_overlay;
                        showToast(jp ? "設定を初期値に戻しました" : "Settings reset to defaults!", 1800);
                    }
                    break;
                }
                default: break;
            }
        }

        if (b_short_press) {
            current_tab = TAB_PLAYER;
        }
    }
#else
    (void)kDown; (void)kHeld; (void)kUp; (void)stick_lx; (void)stick_ly;
    (void)stick_rx; (void)stick_ry; (void)delta_time;
    (void)audio; (void)visualizer; (void)out_quit;
#endif
}

void UIController::handleEvent(const SDL_Event& event,
                             AudioEngine& audio,
                             Visualizer& visualizer) {
    if (delete_confirm_open) {
        return;
    }

    int tx = -1;
    int ty = -1;

    if (event.type == SDL_FINGERDOWN) {
        tx = static_cast<int>(event.tfinger.x * static_cast<float>(screen_w));
        ty = static_cast<int>(event.tfinger.y * static_cast<float>(screen_h));
    } else if (event.type == SDL_MOUSEBUTTONDOWN && event.button.which != SDL_TOUCH_MOUSEID) {
        tx = event.button.x;
        ty = event.button.y;
    } else {
        return;
    }

    if (visualizer_fullscreen) {
        visualizer.toggleMode();
        showToast(std::string("Vis: ") + visualizer.getModeName(), 1200);
        return;
    }

    auto ptIn = [](int x, int y, const SDL_Rect& r) {
        return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
    };

    for (int i = 0; i < TAB_COUNT; i++) {
        if (ptIn(tx, ty, tab_btn_rects[i])) {
            setTab(static_cast<ViewTab>(i));
            return;
        }
    }

    if (current_tab == TAB_PLAYER) {
        if (ptIn(tx, ty, browser_rect) && item_height > 0 && !file_items.empty()) {
            int rel_y = ty - browser_rect.y + static_cast<int>(scroll_offset_y + 0.5f);
            int idx = rel_y / item_height;
            if (idx >= 0 && idx < static_cast<int>(file_items.size())) {
                cursor_index = idx;
                ensureSelectionVisible();
                activateSelectedFileOrToggle(audio, visualizer);
                return;
            }
        }
        if (ptIn(tx, ty, visualizer_rect)) {
            visualizer.toggleMode();
            showToast(std::string("Vis: ") + visualizer.getModeName(), 1200);
            return;
        }
    }

    if (ptIn(tx, ty, seekbar_rect) && audio.isPlaying()) {
        TrackInfo ti = audio.getTrackInfo();
        int total = (ti.total_seconds > 0) ? ti.total_seconds : 180;
        const int bar_x = static_cast<int>(80.0f * ui_scale);
        const int bar_w = std::max(1, screen_w - bar_x * 2);
        if (tx >= bar_x && tx <= bar_x + bar_w) {
            float ratio = std::clamp(static_cast<float>(tx - bar_x) / static_cast<float>(bar_w), 0.0f, 1.0f);
            audio.seek(static_cast<int>(ratio * static_cast<float>(total)));
            visualizer.resetPianoRoll();
        }
    }
}

void UIController::update(float delta_time) {
    float diff = target_scroll_y - scroll_offset_y;
    if (std::abs(diff) < 0.5f) {
        scroll_offset_y = target_scroll_y;
    } else {
        scroll_offset_y += diff * std::min(1.0f, delta_time * 16.0f);
    }

    if (toast_timer_sec > 0.0f) {
        toast_timer_sec = std::max(0.0f, toast_timer_sec - delta_time);
        if (toast_timer_sec <= 0.0f) {
            toast_message.clear();
        }
    }

    if (dbg_refresh_timer > 0.0f) {
        dbg_refresh_timer = std::max(0.0f, dbg_refresh_timer - delta_time);
    }

    constexpr float TRACK_ANIM_TOTAL_SEC = 2.95f;
    if (track_anim_active) {
        track_anim_timer += delta_time;
        if (track_anim_timer >= TRACK_ANIM_TOTAL_SEC) {
            track_anim_active = false;
            track_anim_timer = 0.0f;
        }
    }
}

void UIController::fillRect(SDL_Renderer* renderer, int x, int y, int w, int h, ColorRGBA c) {
    if (w <= 0 || h <= 0) return;
    SDL_Rect r{x, y, w, h};
    SDL_SetRenderDrawColor(renderer, c.r, c.g, c.b, c.a);
    SDL_RenderFillRect(renderer, &r);
}

void UIController::drawRect(SDL_Renderer* renderer, int x, int y, int w, int h, ColorRGBA c) {
    if (w <= 0 || h <= 0) return;
    SDL_Rect r{x, y, w, h};
    SDL_SetRenderDrawColor(renderer, c.r, c.g, c.b, c.a);
    SDL_RenderDrawRect(renderer, &r);
}

void UIController::drawLine(SDL_Renderer* renderer, int x0, int y0, int x1, int y1, ColorRGBA c) {
    SDL_SetRenderDrawColor(renderer, c.r, c.g, c.b, c.a);
    SDL_RenderDrawLine(renderer, x0, y0, x1, y1);
}

int UIController::measureTextWidth(const std::string& text, TTF_Font* font) {
    if (!font || text.empty()) return 0;
    int w = 0, h = 0;
    if (TTF_SizeUTF8(font, text.c_str(), &w, &h) == 0) {
        return w;
    }
    return static_cast<int>(text.size()) * 10;
}

void UIController::drawText(SDL_Renderer* renderer,
                          const std::string& text,
                          int x,
                          int y,
                          TTF_Font* font,
                          ColorRGBA c,
                          bool center_x,
                          bool center_y,
                          int max_width) {
    if (!renderer || !font || text.empty() || c.a == 0) return;

    if (cached_renderer != renderer) {
        clearTextCache();
        cached_renderer = renderer;
    }

    std::string render_str = text;
    if (render_str.size() > 256) {
        render_str = render_str.substr(0, 253) + "...";
    }

    char key_buf[72];
    std::snprintf(key_buf, sizeof(key_buf), "%p:%02x%02x%02x:%d:",
                  static_cast<void*>(font), c.r, c.g, c.b, max_width);
    std::string key = std::string(key_buf) + render_str;

    Uint32 now = SDL_GetTicks();
    auto it = text_cache.find(key);
    if (it != text_cache.end()) {
        it->second.last_used = now;
        SDL_SetTextureAlphaMod(it->second.tex, c.a);
        int rx = center_x ? (x - it->second.w / 2) : x;
        int ry = center_y ? (y - it->second.h / 2) : y;
        SDL_Rect dst{rx, ry, it->second.w, it->second.h};
        SDL_RenderCopy(renderer, it->second.tex, nullptr, &dst);
        return;
    }

    if (max_width > 0 && measureTextWidth(render_str, font) > max_width) {
        size_t len = render_str.size();
        while (len > 0) {
            len = trimUtf8OneChar(render_str, len);
            std::string candidate = render_str.substr(0, len) + "..";
            if (measureTextWidth(candidate, font) <= max_width) {
                render_str = std::move(candidate);
                break;
            }
        }
        if (len == 0) render_str = "..";
    }

    if (text_cache.size() >= 512) {
        auto oldest = text_cache.begin();
        for (auto iter = text_cache.begin(); iter != text_cache.end(); ++iter) {
            if (iter->second.last_used < oldest->second.last_used) {
                oldest = iter;
            }
        }
        if (oldest != text_cache.end()) {
            if (oldest->second.tex) SDL_DestroyTexture(oldest->second.tex);
            text_cache.erase(oldest);
        }
    }

    SDL_Surface* surf = TTF_RenderUTF8_Blended(font, render_str.c_str(), c.toSDL(255));
    if (!surf) return;

    SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer, surf);
    if (tex) {
        static const SDL_BlendMode text_opaque_blend = SDL_ComposeCustomBlendMode(
            SDL_BLENDFACTOR_SRC_ALPHA,
            SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
            SDL_BLENDOPERATION_ADD,
            SDL_BLENDFACTOR_ZERO,
            SDL_BLENDFACTOR_ONE,
            SDL_BLENDOPERATION_ADD);
        SDL_SetTextureBlendMode(tex, text_opaque_blend);
        SDL_SetTextureAlphaMod(tex, c.a);
        int rx = center_x ? (x - surf->w / 2) : x;
        int ry = center_y ? (y - surf->h / 2) : y;
        SDL_Rect dst{rx, ry, surf->w, surf->h};
        SDL_RenderCopy(renderer, tex, nullptr, &dst);

        CachedText entry;
        entry.tex = tex;
        entry.w = surf->w;
        entry.h = surf->h;
        entry.last_used = now;
        text_cache.emplace(std::move(key), entry);
    }
    SDL_FreeSurface(surf);
}

void UIController::render(SDL_Renderer* renderer,
                          AudioEngine& audio,
                          Visualizer& visualizer,
                          const DebugStats& stats) {
    static const SDL_BlendMode ui_opaque_blend = SDL_ComposeCustomBlendMode(
        SDL_BLENDFACTOR_SRC_ALPHA,
        SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
        SDL_BLENDOPERATION_ADD,
        SDL_BLENDFACTOR_ZERO,
        SDL_BLENDFACTOR_ONE,
        SDL_BLENDOPERATION_ADD);
    SDL_SetRenderDrawBlendMode(renderer, ui_opaque_blend);
    const UIStylePalette pal = getUIStylePalette(general_config.ui_theme);
    fillRect(renderer, 0, 0, screen_w, screen_h, pal.app_bg);
    TrackInfo ti = audio.getTrackInfo();

    // Auto-trigger center popup -> bottom-HUD animation whenever a new track or subtrack starts
    if (!ti.is_playing || ti.filename.empty()) {
        last_anim_track_key.clear();
        track_anim_active = false;
        track_anim_timer = 0.0f;
    } else {
        std::string track_key = ti.filename + "#" + std::to_string(ti.current_track);
        if (track_key != last_anim_track_key) {
            last_anim_track_key = std::move(track_key);
            anim_title = !ti.song.empty() ? ti.song : extractFileStem(ti.filename);
            anim_author = !ti.author.empty() ? ti.author : ti.game;
            anim_chips = !ti.combined_chips.empty() ? ti.combined_chips : ti.system_type;
            track_anim_active = true;
            track_anim_timer = 0.0f;
        }
    }

    const int fs_hud_h = static_cast<int>(56.0f * ui_scale);
    SDL_Rect fs_vis_rect{0, 0, screen_w, std::max(1, screen_h - fs_hud_h)};
    SDL_Rect fs_hud_rect{0, fs_vis_rect.h, screen_w, fs_hud_h};

    if (visualizer_fullscreen) {
        fillRect(renderer, fs_vis_rect.x, fs_vis_rect.y, fs_vis_rect.w, fs_vis_rect.h, pal.app_bg);
        visualizer.setHasNoteData(ti.has_note_data);
        visualizer.render(renderer, fs_vis_rect);

        if (!ti.has_note_data && ti.is_playing && !ti.is_paused &&
            (visualizer.getMode() == VIS_MODE_PIANOROLL || visualizer.getMode() == VIS_MODE_COMBO)) {
            const bool jp = (general_config.language == LANG_JP);
            const char* mp3_msg = jp ? "MP3のピアノロール表示は非対応です"
                                     : "Piano Roll is not supported for MP3";
            if (visualizer.getMode() == VIS_MODE_PIANOROLL) {
                drawText(renderer, mp3_msg,
                         fs_vis_rect.x + fs_vis_rect.w / 2,
                         fs_vis_rect.y + fs_vis_rect.h / 2,
                         font_large, pal.sub_text, true, true, fs_vis_rect.w - 60);
            } else {
                const int bw_n = static_cast<int>(360.0f * ui_scale);
                const int bh_n = static_cast<int>(30.0f * ui_scale);
                int nx = static_cast<int>(14.0f * ui_scale);
                int ny = static_cast<int>(12.0f * ui_scale);
                fillRect(renderer, nx, ny, bw_n, bh_n, pal.header_bg);
                drawRect(renderer, nx, ny, bw_n, bh_n, pal.border);
                drawText(renderer, mp3_msg, nx + bw_n / 2, ny + bh_n / 2,
                         font_small, pal.sub_text, true, true, bw_n - 12);
            }
        }

        uint8_t hud_info_alpha = 255;
        if (track_anim_active) {
            if (track_anim_timer < 2.35f) {
                hud_info_alpha = 0;
            } else {
                float fade_p = std::clamp((track_anim_timer - 2.35f) / 0.60f, 0.0f, 1.0f);
                hud_info_alpha = static_cast<uint8_t>(255.0f * fade_p);
            }
        }
        renderFullscreenBottomHud(renderer, ti, visualizer, fs_hud_rect, hud_info_alpha);

        if (track_anim_active) {
            const int badge_w = static_cast<int>(148.0f * ui_scale);
            const int margin_x = static_cast<int>(14.0f * ui_scale);
            const int reserved_right = badge_w + static_cast<int>(190.0f * ui_scale);
            SDL_Rect target_rect{
                fs_hud_rect.x + margin_x,
                fs_hud_rect.y + static_cast<int>(4.0f * ui_scale),
                std::max(120, fs_hud_rect.w - margin_x * 2 - reserved_right),
                std::max(24, fs_hud_rect.h - static_cast<int>(8.0f * ui_scale))
            };
            renderTrackStartAnimation(renderer, fs_vis_rect, target_rect);
        }
    } else {
        renderHeader(renderer, ti);
        renderNavBar(renderer, audio, visualizer);

        if (current_tab == TAB_PLAYER) {
            renderBrowserPane(renderer);
            fillRect(renderer, visualizer_rect.x, visualizer_rect.y, visualizer_rect.w, visualizer_rect.h,
                     pal.app_bg);
            visualizer.setHasNoteData(ti.has_note_data);
            visualizer.render(renderer, visualizer_rect);
            drawRect(renderer, visualizer_rect.x, visualizer_rect.y, visualizer_rect.w, visualizer_rect.h,
                     pal.border);

            if (!ti.has_note_data && ti.is_playing && !ti.is_paused &&
                (visualizer.getMode() == VIS_MODE_PIANOROLL || visualizer.getMode() == VIS_MODE_COMBO)) {
                const bool jp = (general_config.language == LANG_JP);
                const char* mp3_msg = jp ? "MP3のピアノロール表示は非対応です"
                                         : "Piano Roll is not supported for MP3";
                if (visualizer.getMode() == VIS_MODE_PIANOROLL) {
                    drawText(renderer, mp3_msg,
                             visualizer_rect.x + visualizer_rect.w / 2,
                             visualizer_rect.y + visualizer_rect.h / 2,
                             font_large, pal.sub_text, true, true, visualizer_rect.w - 40);
                } else {
                    const int bw_n = static_cast<int>(360.0f * ui_scale);
                    const int bh_n = static_cast<int>(30.0f * ui_scale);
                    int nx = visualizer_rect.x + static_cast<int>(12.0f * ui_scale);
                    int ny = visualizer_rect.y + static_cast<int>(10.0f * ui_scale);
                    fillRect(renderer, nx, ny, bw_n, bh_n, pal.header_bg);
                    drawRect(renderer, nx, ny, bw_n, bh_n, pal.border);
                    drawText(renderer, mp3_msg, nx + bw_n / 2, ny + bh_n / 2,
                             font_small, pal.sub_text, true, true, bw_n - 12);
                }
            }

            const int badge_w = static_cast<int>(150.0f * ui_scale);
            const int badge_h = static_cast<int>(28.0f * ui_scale);
            int bx = visualizer_rect.x + visualizer_rect.w - badge_w - static_cast<int>(10.0f * ui_scale);
            int by = visualizer_rect.y + static_cast<int>(10.0f * ui_scale);
            fillRect(renderer, bx, by, badge_w, badge_h, pal.header_bg);
            drawRect(renderer, bx, by, badge_w, badge_h, pal.accent);
            drawText(renderer, visualizer.getModeName(), bx + badge_w / 2, by + badge_h / 2,
                     font_small, pal.accent, true, true, badge_w - 8);

            if (track_anim_active) {
                const int dock_h = static_cast<int>(48.0f * ui_scale);
                const int pad_x = static_cast<int>(12.0f * ui_scale);
                SDL_Rect dock_rect{
                    visualizer_rect.x + pad_x,
                    visualizer_rect.y + visualizer_rect.h - dock_h - static_cast<int>(8.0f * ui_scale),
                    std::min(visualizer_rect.w - pad_x * 2, static_cast<int>(460.0f * ui_scale)),
                    dock_h
                };
                renderTrackStartAnimation(renderer, visualizer_rect, dock_rect);
            }
        } else if (current_tab == TAB_MIXER) {
            renderMixerTab(renderer, audio);
        } else {
            renderSettingsTab(renderer, audio, visualizer);
        }

        renderSeekBar(renderer, ti);
        renderFooter(renderer);
    }

    if (show_debug_overlay) {
        renderDebugOverlay(renderer, ti, stats);
    }

    if (toast_timer_sec > 0.0f && !toast_message.empty()) {
        int pad = static_cast<int>(28.0f * ui_scale);
        int tw = measureTextWidth(toast_message, font_medium) + pad;
        tw = std::max(static_cast<int>(180.0f * ui_scale), std::min(tw, screen_w - 40));
        int th = static_cast<int>(36.0f * ui_scale);
        int tx = screen_w - tw - static_cast<int>(18.0f * ui_scale);
        int base_y = visualizer_fullscreen ? fs_hud_rect.y : seekbar_rect.y;
        int ty = base_y - th - static_cast<int>(12.0f * ui_scale);
        fillRect(renderer, tx, ty, tw, th, pal.panel_hdr_bg);
        drawRect(renderer, tx, ty, tw, th, pal.accent);
        drawText(renderer, toast_message, tx + tw / 2, ty + th / 2,
                 font_medium, ColorRGBA(240, 250, 255, 255), true, true, tw - 16);
    }

    if (delete_confirm_open) {
        renderDeleteConfirmModal(renderer);
    }
}

void UIController::renderHeader(SDL_Renderer* renderer, const TrackInfo& ti) {
    const UIStylePalette pal = getUIStylePalette(general_config.ui_theme);
    fillRect(renderer, header_rect.x, header_rect.y, header_rect.w, header_rect.h, pal.header_bg);
    drawLine(renderer, 0, header_rect.h - 1, screen_w, header_rect.h - 1, pal.border);

    const char* status_str = "STOP";
    ColorRGBA status_col(160, 168, 185, 255);
    if (ti.is_playing) {
        if (ti.is_paused) {
            status_str = "PAUSE";
            status_col = ColorRGBA(255, 200, 70, 255);
        } else {
            status_str = "PLAY";
            status_col = ColorRGBA(80, 240, 140, 255);
        }
    }

    const int pill_x = static_cast<int>(12.0f * ui_scale);
    const int pill_y = static_cast<int>(12.0f * ui_scale);
    const int pill_w = static_cast<int>(86.0f * ui_scale);
    const int pill_h = static_cast<int>(40.0f * ui_scale);
    fillRect(renderer, pill_x, pill_y, pill_w, pill_h, pal.panel_hdr_bg);
    drawRect(renderer, pill_x, pill_y, pill_w, pill_h, status_col);
    drawText(renderer, status_str, pill_x + pill_w / 2, pill_y + pill_h / 2,
             font_medium, status_col, true, true, pill_w - 8);

    const int right_box_w = static_cast<int>(170.0f * ui_scale);
    const int dual_badge_w = ti.is_dual_mode ? static_cast<int>(138.0f * ui_scale) : 0;
    const int text_x = pill_x + pill_w + static_cast<int>(16.0f * ui_scale);
    const int max_text_w = screen_w - text_x - right_box_w - dual_badge_w - static_cast<int>(32.0f * ui_scale);

    std::string title = !ti.song.empty() ? ti.song
                                         : (!ti.filename.empty() ? ti.filename : "DualTune NX");
    std::string sub;
    if (!ti.game.empty()) sub += ti.game;
    if (!ti.author.empty()) {
        if (!sub.empty()) sub += " - ";
        sub += ti.author;
    }
    if (!ti.combined_chips.empty()) {
        if (!sub.empty()) sub += " | ";
        sub += ti.combined_chips;
    } else if (!ti.system_type.empty()) {
        if (!sub.empty()) sub += " | ";
        sub += ti.system_type;
    }
    if (sub.empty()) {
        sub = "ARM64 Dual Sync Engine (NSF + VGM + MP3 | 48kHz Float Mix)";
    }

    drawText(renderer, title, text_x, static_cast<int>(8.0f * ui_scale),
             font_large, ColorRGBA(242, 248, 255, 255), false, false, max_text_w);
    drawText(renderer, sub, text_x, static_cast<int>(36.0f * ui_scale),
             font_small, pal.sub_text, false, false, max_text_w);

    if (ti.is_dual_mode) {
        int dx = screen_w - right_box_w - dual_badge_w - static_cast<int>(20.0f * ui_scale);
        int dy = static_cast<int>(14.0f * ui_scale);
        int dh = static_cast<int>(36.0f * ui_scale);
        fillRect(renderer, dx, dy, dual_badge_w, dh, ColorRGBA(52, 34, 14, 255));
        drawRect(renderer, dx, dy, dual_badge_w, dh, ColorRGBA(255, 180, 60, 255));
        drawText(renderer, "DUAL SYNC", dx + dual_badge_w / 2, dy + dh / 2,
                 font_small, ColorRGBA(255, 210, 100, 255), true, true, dual_badge_w - 8);
    }

    char tr_buf[48];
    if (ti.total_tracks > 1) {
        std::snprintf(tr_buf, sizeof(tr_buf), "TR %02d / %02d", ti.current_track, ti.total_tracks);
    } else if (!ti.system_type.empty()) {
        std::snprintf(tr_buf, sizeof(tr_buf), "%s", ti.system_type.c_str());
    } else {
        std::snprintf(tr_buf, sizeof(tr_buf), "SWITCH NRO");
    }
    int rx = screen_w - right_box_w - static_cast<int>(12.0f * ui_scale);
    int ry = static_cast<int>(12.0f * ui_scale);
    int rh = static_cast<int>(40.0f * ui_scale);
    fillRect(renderer, rx, ry, right_box_w, rh, pal.panel_hdr_bg);
    drawRect(renderer, rx, ry, right_box_w, rh, pal.border);
    drawText(renderer, tr_buf, rx + right_box_w / 2, ry + rh / 2,
             font_medium, pal.accent, true, true, right_box_w - 10);
}

void UIController::renderNavBar(SDL_Renderer* renderer, AudioEngine& audio, Visualizer& visualizer) {
    const UIStylePalette pal = getUIStylePalette(general_config.ui_theme);
    fillRect(renderer, nav_rect.x, nav_rect.y, nav_rect.w, nav_rect.h, pal.nav_bg);
    drawLine(renderer, 0, nav_rect.y + nav_rect.h - 1, screen_w, nav_rect.y + nav_rect.h - 1, pal.border);

    const bool jp = (general_config.language == LANG_JP);
    static const char* kTabsEn[TAB_COUNT] = { "PLAYER", "MIXER", "SETTINGS" };
    static const char* kTabsJp[TAB_COUNT] = { "プレーヤー", "ミキサー", "設定" };
    const char* const* kTabs = jp ? kTabsJp : kTabsEn;
    int mid_y = nav_rect.y + nav_rect.h / 2;

    drawText(renderer, "[ZL]", static_cast<int>(14.0f * ui_scale), mid_y,
             font_small, pal.sub_text, false, true);

    for (int i = 0; i < TAB_COUNT; ++i) {
        bool active = (static_cast<int>(current_tab) == i);
        ColorRGBA bg = active ? pal.row_sel_bg : pal.panel_hdr_bg;
        ColorRGBA bd = active ? pal.accent : pal.border;
        ColorRGBA fg = active ? ColorRGBA(255, 255, 255, 255) : pal.sub_text;

        const SDL_Rect& tr = tab_btn_rects[i];
        fillRect(renderer, tr.x, tr.y, tr.w, tr.h, bg);
        drawRect(renderer, tr.x, tr.y, tr.w, tr.h, bd);
        drawText(renderer, kTabs[i], tr.x + tr.w / 2, tr.y + tr.h / 2,
                 font_small, fg, true, true, tr.w - 8);
    }

    const SDL_Rect& last_tab = tab_btn_rects[TAB_COUNT - 1];
    drawText(renderer, "[ZR]", last_tab.x + last_tab.w + static_cast<int>(10.0f * ui_scale), mid_y,
             font_small, pal.sub_text, false, true);

    char info_buf[96];
    int vol_pct = static_cast<int>(audio.getMasterVolume() * 100.0f + 0.5f);
    std::snprintf(info_buf, sizeof(info_buf), "Dual:%s  |  Vol:%d%%  |  Theme:%s",
                  audio.isDualEnabled() ? "ON" : "OFF", vol_pct, visualizer.getThemeName());
    int info_w = static_cast<int>(420.0f * ui_scale);
    drawText(renderer, info_buf, screen_w - info_w - static_cast<int>(14.0f * ui_scale), mid_y,
             font_small, pal.sub_text, false, true, info_w);
}

void UIController::renderBrowserPane(SDL_Renderer* renderer) {
    const UIStylePalette pal = getUIStylePalette(general_config.ui_theme);
    fillRect(renderer, browser_hdr_rect.x, browser_hdr_rect.y, browser_hdr_rect.w, browser_hdr_rect.h,
             pal.panel_hdr_bg);
    drawRect(renderer, browser_hdr_rect.x, browser_hdr_rect.y, browser_hdr_rect.w, browser_hdr_rect.h,
             pal.border);

    std::string disp_path = current_path.empty() ? "(no directory)" : current_path;
    char hdr_buf[512];
    if (!file_items.empty()) {
        std::snprintf(hdr_buf, sizeof(hdr_buf), "%s  (%d/%d)",
                      disp_path.c_str(), cursor_index + 1, static_cast<int>(file_items.size()));
    } else {
        std::snprintf(hdr_buf, sizeof(hdr_buf), "%s", disp_path.c_str());
    }
    drawText(renderer, hdr_buf, browser_hdr_rect.x + static_cast<int>(10.0f * ui_scale),
             browser_hdr_rect.y + browser_hdr_rect.h / 2, font_small,
             ColorRGBA(255, 200, 90, 255), false, true, browser_hdr_rect.w - static_cast<int>(20.0f * ui_scale));

    fillRect(renderer, browser_rect.x, browser_rect.y, browser_rect.w, browser_rect.h,
             pal.panel_bg);

    SDL_RenderSetClipRect(renderer, &browser_rect);

    if (file_items.empty()) {
        drawText(renderer, "No supported tracks found",
                 browser_rect.x + browser_rect.w / 2,
                 browser_rect.y + browser_rect.h / 2,
                 font_medium, pal.sub_text, true, true, browser_rect.w - 20);
    } else {
        int scroll_y = static_cast<int>(scroll_offset_y + 0.5f);
        int first_idx = std::max(0, scroll_y / item_height);
        int last_idx = std::min(static_cast<int>(file_items.size()) - 1,
                                (scroll_y + browser_rect.h) / item_height + 1);

        const int sb_pad = static_cast<int>(14.0f * ui_scale);
        const int sz_col_w = static_cast<int>(74.0f * ui_scale);

        for (int i = first_idx; i <= last_idx; ++i) {
            int ry = browser_rect.y + i * item_height - scroll_y;
            bool selected = (i == cursor_index);
            bool playing = (i == playing_file_index);

            if (selected) {
                fillRect(renderer, browser_rect.x + 4, ry + 2, browser_rect.w - sb_pad - 4, item_height - 4,
                         pal.row_sel_bg);
                drawRect(renderer, browser_rect.x + 4, ry + 2, browser_rect.w - sb_pad - 4, item_height - 4,
                         pal.accent);
            } else if ((i & 1) == 1) {
                fillRect(renderer, browser_rect.x + 4, ry, browser_rect.w - sb_pad - 4, item_height,
                         pal.row_alt_bg);
            }

            const FileItem& item = file_items[i];
            ColorRGBA col(225, 232, 245, 255);
            if (item.is_directory) {
                col = ColorRGBA(255, 200, 90, 255);
            } else if (playing) {
                col = ColorRGBA(80, 245, 145, 255);
            } else if (item.is_multi_part) {
                col = ColorRGBA(255, 175, 85, 255);
            }

            std::string label = item.is_directory ? ("[DIR] " + item.name)
                                                  : (playing ? ("> " + item.name) : item.name);

            int name_max_w = browser_rect.w - sb_pad - sz_col_w - static_cast<int>(20.0f * ui_scale);
            drawText(renderer, label, browser_rect.x + static_cast<int>(12.0f * ui_scale),
                     ry + item_height / 2, font_medium, col, false, true, name_max_w);

            if (!item.is_directory && item.file_size > 0) {
                std::string sz = formatSizeCompact(item.file_size);
                drawText(renderer, sz, browser_rect.x + browser_rect.w - sz_col_w - sb_pad,
                         ry + item_height / 2, font_small,
                         pal.sub_text, false, true, sz_col_w);
            }
        }

        // Scrollbar on right edge
        float total_h = static_cast<float>(file_items.size() * item_height);
        if (total_h > static_cast<float>(browser_rect.h)) {
            int bar_w = std::max(5, static_cast<int>(7.0f * ui_scale));
            int bar_x = browser_rect.x + browser_rect.w - bar_w - 3;
            fillRect(renderer, bar_x, browser_rect.y + 4, bar_w, browser_rect.h - 8, pal.panel_hdr_bg);
            float ratio_h = static_cast<float>(browser_rect.h) / total_h;
            int thumb_h = std::max(24, static_cast<int>(static_cast<float>(browser_rect.h - 8) * ratio_h));
            float max_sc = total_h - static_cast<float>(browser_rect.h);
            int thumb_y = browser_rect.y + 4 +
                          static_cast<int>((scroll_offset_y / max_sc) * static_cast<float>(browser_rect.h - 8 - thumb_h));
            fillRect(renderer, bar_x, thumb_y, bar_w, thumb_h, pal.accent);
        }
    }

    SDL_RenderSetClipRect(renderer, nullptr);
    drawRect(renderer, browser_rect.x, browser_rect.y, browser_rect.w, browser_rect.h, pal.border);
}

void UIController::renderMixerTab(SDL_Renderer* renderer, AudioEngine& audio) {
    const UIStylePalette pal = getUIStylePalette(general_config.ui_theme);
    fillRect(renderer, full_tab_rect.x, full_tab_rect.y, full_tab_rect.w, full_tab_rect.h,
             pal.panel_bg);
    drawRect(renderer, full_tab_rect.x, full_tab_rect.y, full_tab_rect.w, full_tab_rect.h,
             pal.border);

    audio.getChannelInfos(ui_channels_buf);
    const std::vector<ChannelInfo>& chs = ui_channels_buf;
    const int part_rows = audio.hasSecondaryTrack() ? 2 : 1;
    const int total = part_rows + static_cast<int>(chs.size());

    if (chs.empty() && !audio.isPlaying()) {
        drawText(renderer, "No active track (Select a track in PLAYER tab and press A)",
                 full_tab_rect.x + full_tab_rect.w / 2,
                 full_tab_rect.y + full_tab_rect.h / 2,
                 font_large, pal.sub_text, true, true, full_tab_rect.w - 40);
        return;
    }

    const int row_h = static_cast<int>(38.0f * ui_scale);
    const int visible_rows = std::max(1, (full_tab_rect.h - 20) / row_h);
    mixer_cursor = std::clamp(mixer_cursor, 0, std::max(0, total - 1));

    int first_row = 0;
    if (mixer_cursor >= visible_rows) {
        first_row = mixer_cursor - visible_rows + 1;
    }

    SDL_RenderSetClipRect(renderer, &full_tab_rect);
    const int margin = static_cast<int>(20.0f * ui_scale);
    const int bar_x = static_cast<int>(static_cast<float>(full_tab_rect.w) * 0.56f);
    const int bar_w = static_cast<int>(static_cast<float>(full_tab_rect.w) * 0.28f);

    for (int r = 0; r < visible_rows && (first_row + r) < total; ++r) {
        int idx = first_row + r;
        int ry = full_tab_rect.y + 10 + r * row_h;
        bool sel = (idx == mixer_cursor);

        if (sel) {
            fillRect(renderer, margin, ry, full_tab_rect.w - margin * 2, row_h - 3, pal.row_sel_bg);
            drawRect(renderer, margin, ry, full_tab_rect.w - margin * 2, row_h - 3, pal.accent);
        } else if ((idx & 1) == 1) {
            fillRect(renderer, margin, ry, full_tab_rect.w - margin * 2, row_h - 3, pal.row_alt_bg);
        }

        if (idx < part_rows) {
            bool is_main = (idx == 0);
            float pvol = is_main ? audio.getMainPartVolume() : audio.getSubPartVolume();
            const char* plabel = is_main ? "[BALANCE] Part [1] Main Track Gain"
                                         : "[BALANCE] Part [2] Sub Track Gain";
            drawText(renderer, plabel, margin + static_cast<int>(14.0f * ui_scale),
                     ry + row_h / 2, font_medium, ColorRGBA(255, 210, 100, 255), false, true, bar_x - margin - 20);

            int bh = static_cast<int>(16.0f * ui_scale);
            int by = ry + (row_h - bh) / 2;
            fillRect(renderer, bar_x, by, bar_w, bh, pal.panel_hdr_bg);
            int fill_w = static_cast<int>(static_cast<float>(bar_w) * std::clamp(pvol / 1.5f, 0.0f, 1.0f));
            fillRect(renderer, bar_x, by, fill_w, bh, ColorRGBA(255, 175, 50, 255));
            drawRect(renderer, bar_x, by, bar_w, bh, pal.border);

            char st_buf[24];
            std::snprintf(st_buf, sizeof(st_buf), "%3d%%", static_cast<int>(pvol * 100.0f + 0.5f));
            drawText(renderer, st_buf, bar_x + bar_w + static_cast<int>(18.0f * ui_scale),
                     ry + row_h / 2, font_medium, ColorRGBA(255, 220, 120, 255), false, true);
            continue;
        }

        int ch_idx = idx - part_rows;
        const ChannelInfo& ch = chs[ch_idx];

        ColorRGBA dot_col = ch.is_muted ? ColorRGBA(180, 60, 60, 255)
                          : (ch.active ? channelBadgeColor(ch.channelType) : ColorRGBA(55, 65, 80, 255));
        int dot_sz = static_cast<int>(14.0f * ui_scale);
        fillRect(renderer, margin + static_cast<int>(12.0f * ui_scale), ry + (row_h - dot_sz) / 2,
                 dot_sz, dot_sz, dot_col);

        char name_buf[96];
        std::snprintf(name_buf, sizeof(name_buf), "%02d [%s] %s",
                      ch_idx + 1,
                      ch.chip.empty() ? "CH" : ch.chip.c_str(),
                      ch.name.c_str());
        int name_x = margin + static_cast<int>(36.0f * ui_scale);
        int note_x = static_cast<int>(static_cast<float>(full_tab_rect.w) * 0.36f);
        drawText(renderer, name_buf, name_x, ry + row_h / 2, font_medium,
                 ch.is_muted ? ColorRGBA(140, 140, 150, 255) : ColorRGBA(235, 240, 248, 255),
                 false, true, note_x - name_x - 16);

        char note_buf[32];
        if (ch.active && ch.noteIndex >= 0) {
            std::snprintf(note_buf, sizeof(note_buf), "%s %dHz",
                          midiNoteName(ch.noteIndex).c_str(),
                          static_cast<int>(ch.freq + 0.5f));
        } else {
            std::snprintf(note_buf, sizeof(note_buf), "---");
        }
        drawText(renderer, note_buf, note_x, ry + row_h / 2, font_small,
                 pal.sub_text, false, true, bar_x - note_x - 16);

        int bh = static_cast<int>(16.0f * ui_scale);
        int by = ry + (row_h - bh) / 2;
        fillRect(renderer, bar_x, by, bar_w, bh, pal.panel_hdr_bg);
        int user_w = static_cast<int>(static_cast<float>(bar_w) * ch.user_volume);
        fillRect(renderer, bar_x, by, user_w, bh,
                 ch.is_muted ? ColorRGBA(100, 60, 60, 255) : ColorRGBA(40, 145, 210, 255));
        if (ch.active && !ch.is_muted && ch.volume > 0) {
            int live_w = static_cast<int>(static_cast<float>(user_w) * (static_cast<float>(ch.volume) / 15.0f));
            fillRect(renderer, bar_x, by + 3, live_w, std::max(2, bh - 6), ColorRGBA(90, 245, 160, 255));
        }
        drawRect(renderer, bar_x, by, bar_w, bh, pal.border);

        char st_buf[24];
        if (ch.is_muted) {
            std::snprintf(st_buf, sizeof(st_buf), "MUTED");
        } else {
            std::snprintf(st_buf, sizeof(st_buf), "%3d%%", static_cast<int>(ch.user_volume * 100.0f + 0.5f));
        }
        drawText(renderer, st_buf, bar_x + bar_w + static_cast<int>(18.0f * ui_scale), ry + row_h / 2,
                 font_medium, ch.is_muted ? ColorRGBA(255, 100, 110, 255) : ColorRGBA(140, 240, 170, 255),
                 false, true);
    }
    SDL_RenderSetClipRect(renderer, nullptr);
}

void UIController::renderSettingsTab(SDL_Renderer* renderer, AudioEngine& audio, Visualizer& visualizer) {
    const UIStylePalette pal = getUIStylePalette(general_config.ui_theme);
    fillRect(renderer, full_tab_rect.x, full_tab_rect.y, full_tab_rect.w, full_tab_rect.h,
             pal.panel_bg);
    drawRect(renderer, full_tab_rect.x, full_tab_rect.y, full_tab_rect.w, full_tab_rect.h,
             pal.border);

    const AudioConfig& acfg = audio.getConfig();
    const VisualConfig& vcfg = visualizer.getConfig();
    const bool jp = (general_config.language == LANG_JP);

    const char* labels_en[kSettingsRowCount] = {
        "Language (EN / JP)",
        "Startup Folder (A: Use Current)",
        "Dual Sync Playback (*[1]* + *[2]*)",
        "Right Stick Volume (Up/Down)",
        "Note Volume Visual (0-15)",
        "Note Volume Effect Depth",
        "Note Volume Range (Sensitivity)",
        "Piano Roll Octaves",
        "Region Timing",
        "Master Volume",
        "Part [1] Main Gain",
        "Part [2] Sub Gain",
        "Auto-Next Track",
        "Loop Timeout",
        "Visualizer Mode",
        "Spectrum Bars (2048-pt FFT)",
        "Spectrum Falloff",
        "Piano Roll Speed",
        "Piano Roll Color Theme",
        "Audio Spectrum Color",
        "UI Color Style (Theme)",
        "System Debug Overlay (R3 Click)",
        "Save Settings (player_settings.cfg)",
        "Reset Settings (Restore Defaults)"
    };
    const char* labels_jp[kSettingsRowCount] = {
        "表示言語 (Language)",
        "起動時フォルダ (A: 現在の階層を指定)",
        "Dual 同期再生 (*[1]* + *[2]*)",
        "Rスティック音量操作 (上下)",
        "ノーツ音量表現 (明るさ/透過)",
        "音量変化の度合い",
        "音量感度レンジ (最大値)",
        "ピアノロール鍵盤数",
        "リージョンタイミング",
        "マスター音量",
        "Part [1] メイン音量",
        "Part [2] サブ音量",
        "曲終了時に次へ自動再生",
        "ループ再生時間",
        "ビジュアライザー表示",
        "スペクトラム本数 (2048-pt FFT)",
        "スペクトラム減衰速度",
        "ピアノロール速度",
        "ピアノロール配色テーマ",
        "オーディオスペクトラム配色",
        "UIカラーテーマ (スタイル)",
        "デバッグ情報表示 (R3押込)",
        "設定を保存 (Save Settings)",
        "設定を初期化 (Setting Reset)"
    };
    const char* const* labels = jp ? labels_jp : labels_en;

    std::string values[kSettingsRowCount];
    values[0] = jp ? "JP (日本語)" : "EN (English)";
    values[1] = general_config.startup_dir.empty()
                    ? (jp ? "自動検出 (Auto)" : "Auto Detect")
                    : general_config.startup_dir;
    values[2] = acfg.dual_enabled ? "ON (Standard Ver 1.0)" : "OFF";
    values[3] = acfg.rstick_volume_enabled ? "ON" : (jp ? "OFF (初期値)" : "OFF (Default)");
    values[4] = visualizer.getVolumeVisualName(jp);
    values[5] = (vcfg.volume_visual == VOL_VIS_OFF) ? "--" : visualizer.getVolumeEffectDepthName(jp);
    values[6] = (vcfg.volume_visual == VOL_VIS_OFF) ? "--" : visualizer.getVolumeMaxRangeName(jp);
    values[7] = visualizer.getPianoOctaveName();
    values[8] = regionName(acfg.region);
    {
        char buf[24];
        std::snprintf(buf, sizeof(buf), "%d%%", static_cast<int>(acfg.master_volume * 100.0f + 0.5f));
        values[9] = buf;
    }
    {
        char buf[24];
        std::snprintf(buf, sizeof(buf), "%d%%", static_cast<int>(acfg.main_part_volume * 100.0f + 0.5f));
        values[10] = buf;
    }
    {
        char buf[24];
        std::snprintf(buf, sizeof(buf), "%d%%", static_cast<int>(acfg.sub_part_volume * 100.0f + 0.5f));
        values[11] = buf;
    }
    values[12] = acfg.auto_next_on_end ? "ON" : "OFF";
    if (acfg.loop_timeout_sec <= 0) {
        values[13] = jp ? "無制限 (0秒)" : "Infinite (0s)";
    } else {
        char buf[24];
        std::snprintf(buf, sizeof(buf), "%ds", acfg.loop_timeout_sec);
        values[13] = buf;
    }
    values[14] = visualizer.getModeName();
    {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%d", vcfg.spectrum_bars);
        values[15] = buf;
    }
    values[16] = falloffName(vcfg.falloff);
    values[17] = speedName(vcfg.roll_speed);
    values[18] = visualizer.getThemeName();
    values[19] = visualizer.getSpectrumColorName(jp);
    values[20] = getUIThemeName(general_config.ui_theme, jp);
    values[21] = show_debug_overlay ? "ON" : "OFF";
    values[22] = jp ? "[Aボタンで保存]" : "[PRESS A TO SAVE]";
    values[23] = jp ? "[Aボタンで初期化]" : "[PRESS A TO RESET]";

    const int about_h = static_cast<int>(54.0f * ui_scale);
    const int list_h = std::max(60, full_tab_rect.h - about_h - 8);
    const int row_h = static_cast<int>(36.0f * ui_scale);
    const int margin = static_cast<int>(28.0f * ui_scale);
    const int val_x = static_cast<int>(static_cast<float>(full_tab_rect.w) * 0.54f);
    const int visible_rows = std::max(1, (list_h - 16) / row_h);
    settings_cursor = std::clamp(settings_cursor, 0, kSettingsRowCount - 1);

    int first_row = 0;
    if (settings_cursor >= visible_rows) {
        first_row = settings_cursor - visible_rows + 1;
    }

    SDL_Rect list_clip{full_tab_rect.x, full_tab_rect.y, full_tab_rect.w, list_h};
    SDL_RenderSetClipRect(renderer, &list_clip);
    for (int r = 0; r < visible_rows && (first_row + r) < kSettingsRowCount; ++r) {
        int i = first_row + r;
        int ry = full_tab_rect.y + 8 + r * row_h;
        bool sel = (i == settings_cursor);

        if (sel) {
            fillRect(renderer, margin, ry, full_tab_rect.w - margin * 2, row_h - 3, pal.row_sel_bg);
            drawRect(renderer, margin, ry, full_tab_rect.w - margin * 2, row_h - 3, pal.accent);
        } else if ((i & 1) == 1) {
            fillRect(renderer, margin, ry, full_tab_rect.w - margin * 2, row_h - 3, pal.row_alt_bg);
        }

        ColorRGBA lcol = sel ? ColorRGBA(255, 255, 255, 255) : ColorRGBA(210, 220, 236, 255);
        ColorRGBA vcol = (i == 22) ? ColorRGBA(100, 245, 160, 255)
                       : (i == 23) ? ColorRGBA(255, 130, 120, 255)
                                   : (sel ? pal.accent : pal.sub_text);

        drawText(renderer, labels[i], margin + static_cast<int>(18.0f * ui_scale),
                 ry + row_h / 2, font_medium, lcol, false, true, val_x - margin - 30);
        std::string val_disp = (sel && i < 22) ? ("< " + values[i] + " >") : values[i];
        drawText(renderer, val_disp, val_x, ry + row_h / 2,
                 font_medium, vcol, false, true, full_tab_rect.w - val_x - margin - 16);
    }
    SDL_RenderSetClipRect(renderer, nullptr);

    // About / Author / Credits / AI disclosure banner at bottom of Settings
    const int about_y = full_tab_rect.y + full_tab_rect.h - about_h;
    fillRect(renderer, full_tab_rect.x + 2, about_y, full_tab_rect.w - 4, about_h - 2, pal.header_bg);
    drawLine(renderer, full_tab_rect.x, about_y, full_tab_rect.x + full_tab_rect.w, about_y, pal.border);

    const char* credit_line1 = jp
        ? "DualTune NX v1.0.0  |  作者: mineblack  |  クレジット: Game_Music_Emu, VGMPlay, libmpg123"
        : "DualTune NX v1.0.0  |  Author: mineblack  |  Credits: Game_Music_Emu, VGMPlay, libmpg123";
    const char* credit_line2 = jp
        ? "注記: AI(Gemini 4 Argon/Hydrogen)によるコード生成  |  設定: player_settings.cfg"
        : "Notice: Code generated by AI (Gemini 4 Argon/Hydrogen)  |  Config: player_settings.cfg";
    drawText(renderer, credit_line1, full_tab_rect.x + full_tab_rect.w / 2,
             about_y + static_cast<int>(15.0f * ui_scale), font_small,
             pal.sub_text, true, true, full_tab_rect.w - 32);
    drawText(renderer, credit_line2, full_tab_rect.x + full_tab_rect.w / 2,
             about_y + static_cast<int>(38.0f * ui_scale), font_small,
             ColorRGBA(155, 175, 205, 255), true, true, full_tab_rect.w - 32);
}

void UIController::renderSeekBar(SDL_Renderer* renderer, const TrackInfo& ti) {
    const UIStylePalette pal = getUIStylePalette(general_config.ui_theme);
    fillRect(renderer, seekbar_rect.x, seekbar_rect.y, seekbar_rect.w, seekbar_rect.h, pal.header_bg);
    drawLine(renderer, 0, seekbar_rect.y, screen_w, seekbar_rect.y, pal.border);

    std::string elapsed_str = formatTime(ti.seconds);
    std::string total_str = (ti.total_seconds > 0) ? formatTime(ti.total_seconds) : "--:--";

    int mid_y = seekbar_rect.y + seekbar_rect.h / 2;
    drawText(renderer, elapsed_str, static_cast<int>(14.0f * ui_scale), mid_y,
             font_small, ColorRGBA(220, 235, 255, 255), false, true);
    drawText(renderer, total_str, screen_w - static_cast<int>(68.0f * ui_scale), mid_y,
             font_small, pal.sub_text, false, true);

    const int bar_x = static_cast<int>(84.0f * ui_scale);
    const int bar_w = std::max(16, screen_w - bar_x * 2);
    const int bar_h = static_cast<int>(12.0f * ui_scale);
    const int bar_y = seekbar_rect.y + (seekbar_rect.h - bar_h) / 2;

    fillRect(renderer, bar_x, bar_y, bar_w, bar_h, pal.panel_hdr_bg);

    if (ti.total_seconds > 0) {
        float ratio = std::clamp(static_cast<float>(ti.seconds) / static_cast<float>(ti.total_seconds), 0.0f, 1.0f);
        int fill_w = static_cast<int>(static_cast<float>(bar_w) * ratio);
        if (fill_w > 0) {
            fillRect(renderer, bar_x, bar_y, fill_w, bar_h, pal.accent);
        }
    } else if (ti.is_playing) {
        int cycle = (ti.seconds % 20) * (bar_w / 20);
        int pulse_w = std::min(static_cast<int>(64.0f * ui_scale), bar_w - cycle);
        fillRect(renderer, bar_x + cycle, bar_y, pulse_w, bar_h, ColorRGBA(80, 230, 150, 255));
    }
    drawRect(renderer, bar_x, bar_y, bar_w, bar_h, pal.border);
}

void UIController::renderFooter(SDL_Renderer* renderer) {
    const UIStylePalette pal = getUIStylePalette(general_config.ui_theme);
    fillRect(renderer, footer_rect.x, footer_rect.y, footer_rect.w, footer_rect.h, pal.footer_bg);
    drawLine(renderer, 0, footer_rect.y, screen_w, footer_rect.y, pal.border);

    const bool jp = (general_config.language == LANG_JP);
    const char* hint = nullptr;
    if (current_tab == TAB_PLAYER) {
        hint = jp ? "[A] 開く/再生・停止  [Y] 一時停止/再開  [B] 上へ(長押し:終了)  [X] 表示切替  [</>] 曲  [-/+] ファイル  [ZL/ZR] タブ"
                  : "[A] Open/Play  [Y] Pause/Resume  [B] Up Dir (Hold: Exit)  [X] Vis  [</>] Track  [-/+] File  [ZL/ZR] Tab";
    } else if (current_tab == TAB_MIXER) {
        hint = jp ? "[A] ミュート/戻す  [Y] 一時停止/再開  [B] 戻る(長押し:終了)  [</>] 音量  [X] 表示切替  [-/+] ファイル  [ZL/ZR] タブ"
                  : "[A] Mute/Reset  [Y] Pause/Resume  [B] Back (Hold: Exit)  [</>] Gain  [X] Vis  [-/+] File  [ZL/ZR] Tab";
    } else {
        hint = jp ? "[</>] 変更  [A] 切替/保存/初期化  [Y] 一時停止/再開  [B] 戻る(長押し:終了)  [X] 表示切替  [ZL/ZR] タブ"
                  : "[</>] Change  [A] Cycle/Save/Reset  [Y] Pause/Resume  [B] Back (Hold: Exit)  [X] Vis  [ZL/ZR] Tab";
    }

    drawText(renderer, hint, static_cast<int>(14.0f * ui_scale), footer_rect.y + footer_rect.h / 2,
             font_small, ColorRGBA(165, 185, 215, 255), false, true, screen_w - static_cast<int>(28.0f * ui_scale));
}

void UIController::renderDebugOverlay(SDL_Renderer* renderer, const TrackInfo& ti, const DebugStats& stats) {
    const int w = static_cast<int>(440.0f * ui_scale);
    const int h = static_cast<int>(220.0f * ui_scale);
    const int x = screen_w - w - static_cast<int>(16.0f * ui_scale);
    const int y = header_rect.h + nav_rect.h + static_cast<int>(12.0f * ui_scale);

    fillRect(renderer, x, y, w, h, ColorRGBA(10, 14, 24, 232));
    drawRect(renderer, x, y, w, h, ColorRGBA(0, 220, 255, 255));
    int title_h = static_cast<int>(30.0f * ui_scale);
    fillRect(renderer, x + 1, y + 1, w - 2, title_h, ColorRGBA(22, 42, 68, 245));
    drawText(renderer, "SWITCH TELEMETRY [R3]  (ARM64 Cortex-A57)", x + 12, y + title_h / 2,
             font_small, ColorRGBA(120, 235, 255, 255), false, true, w - 24);

    if (dbg_refresh_timer <= 0.0f || dbg_lines[0].empty() ||
        dbg_last_file != ti.filename || dbg_last_dual != ti.is_dual_mode) {
        dbg_refresh_timer = 0.25f;
        dbg_last_file = ti.filename;
        dbg_last_dual = ti.is_dual_mode;

        struct mallinfo mi = mallinfo();
        float heap_used_mb = static_cast<float>(mi.uordblks) / (1024.0f * 1024.0f);
        float sys_free_mb = 0.0f;
#ifdef __SWITCH__
        u64 total_mem = 0, used_mem = 0;
        if (R_SUCCEEDED(svcGetInfo(&total_mem, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)) &&
            R_SUCCEEDED(svcGetInfo(&used_mem, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0)) &&
            total_mem >= used_mem) {
            sys_free_mb = static_cast<float>(total_mem - used_mem) / (1024.0f * 1024.0f);
        }
#endif

        char buf[112];
        std::snprintf(buf, sizeof(buf), "FPS: %.1f   Res: %dx%d (%s)",
                      stats.fps, stats.screen_w, stats.screen_h, stats.docked_mode ? "TV Docked" : "Handheld");
        dbg_lines[0] = buf;

        std::snprintf(buf, sizeof(buf), "Audio CPU(C1): %5.2f%%  (48kHz Float Mix)", stats.audio_cpu_pct);
        dbg_lines[1] = buf;

        std::snprintf(buf, sizeof(buf), "Render CPU(C0): %5.2f%%  (FFT on Core 2)", stats.render_cpu_pct);
        dbg_lines[2] = buf;

        std::snprintf(buf, sizeof(buf), "Dual Sync : %s", ti.is_dual_mode ? "ACTIVE (2 Files Synced)" : "Single File");
        dbg_lines[3] = buf;

        std::snprintf(buf, sizeof(buf), "Heap Used : %5.2f MB  |  Process Free: %.0f MB", heap_used_mb, sys_free_mb);
        dbg_lines[4] = buf;

        std::snprintf(buf, sizeof(buf), "Chips     : %s",
                      !ti.combined_chips.empty() ? ti.combined_chips.c_str()
                                                 : (!ti.system_type.empty() ? ti.system_type.c_str() : "Idle"));
        dbg_lines[5] = buf;
    }

    int ty = y + title_h + static_cast<int>(10.0f * ui_scale);
    const int step = static_cast<int>(28.0f * ui_scale);
    const int tx = x + static_cast<int>(14.0f * ui_scale);
    const int mw = w - static_cast<int>(28.0f * ui_scale);

    drawText(renderer, dbg_lines[0], tx, ty + step * 0, font_small, ColorRGBA(230, 240, 255, 255), false, false, mw);
    drawText(renderer, dbg_lines[1], tx, ty + step * 1, font_small,
             stats.audio_cpu_pct > 75.0f ? ColorRGBA(255, 110, 110, 255) : ColorRGBA(120, 245, 165, 255),
             false, false, mw);
    drawText(renderer, dbg_lines[2], tx, ty + step * 2, font_small, ColorRGBA(130, 210, 255, 255), false, false, mw);
    drawText(renderer, dbg_lines[3], tx, ty + step * 3, font_small, ColorRGBA(255, 215, 110, 255), false, false, mw);
    drawText(renderer, dbg_lines[4], tx, ty + step * 4, font_small, ColorRGBA(210, 185, 255, 255), false, false, mw);
    drawText(renderer, dbg_lines[5], tx, ty + step * 5, font_small, ColorRGBA(175, 200, 225, 255), false, false, mw);
}

void UIController::renderDeleteConfirmModal(SDL_Renderer* renderer) {
    const UIStylePalette pal = getUIStylePalette(general_config.ui_theme);
    const bool jp = (general_config.language == LANG_JP);

    fillRect(renderer, 0, 0, screen_w, screen_h, ColorRGBA(0, 0, 0, 175));

    const int box_w = static_cast<int>(580.0f * ui_scale);
    const int box_h = static_cast<int>(220.0f * ui_scale);
    const int bx = (screen_w - box_w) / 2;
    const int by = (screen_h - box_h) / 2;

    fillRect(renderer, bx, by, box_w, box_h, pal.panel_bg);
    drawRect(renderer, bx, by, box_w, box_h, ColorRGBA(255, 100, 110, 255));
    const int hdr_h = static_cast<int>(44.0f * ui_scale);
    fillRect(renderer, bx + 1, by + 1, box_w - 2, hdr_h, ColorRGBA(68, 22, 28, 255));
    drawLine(renderer, bx, by + hdr_h, bx + box_w, by + hdr_h, ColorRGBA(255, 100, 110, 255));

    const char* title = jp ? "ファイルを削除しますか？" : "Delete This File?";
    drawText(renderer, title, bx + box_w / 2, by + hdr_h / 2,
             font_large, ColorRGBA(255, 195, 195, 255), true, true, box_w - 24);

    drawText(renderer, delete_target_name, bx + box_w / 2, by + hdr_h + static_cast<int>(38.0f * ui_scale),
             font_medium, ColorRGBA(245, 250, 255, 255), true, true, box_w - 36);

    const char* warn_msg = jp ? "※ SDカードから完全に削除され、元に戻せません"
                              : "Warning: Permanently deletes from SD card.";
    drawText(renderer, warn_msg, bx + box_w / 2, by + hdr_h + static_cast<int>(76.0f * ui_scale),
             font_small, ColorRGBA(255, 155, 155, 255), true, true, box_w - 36);

    const int btn_w = static_cast<int>(190.0f * ui_scale);
    const int btn_h = static_cast<int>(40.0f * ui_scale);
    const int btn_y = by + box_h - btn_h - static_cast<int>(20.0f * ui_scale);
    const int gap = static_cast<int>(28.0f * ui_scale);
    const int del_x = bx + box_w / 2 - btn_w - gap / 2;
    const int can_x = bx + box_w / 2 + gap / 2;

    fillRect(renderer, del_x, btn_y, btn_w, btn_h, ColorRGBA(145, 36, 48, 255));
    drawRect(renderer, del_x, btn_y, btn_w, btn_h, ColorRGBA(255, 120, 130, 255));
    drawText(renderer, jp ? "[A] 削除する" : "[A] Delete",
             del_x + btn_w / 2, btn_y + btn_h / 2, font_medium,
             ColorRGBA(255, 240, 240, 255), true, true, btn_w - 12);

    fillRect(renderer, can_x, btn_y, btn_w, btn_h, pal.panel_hdr_bg);
    drawRect(renderer, can_x, btn_y, btn_w, btn_h, pal.border);
    drawText(renderer, jp ? "[B] キャンセル" : "[B] Cancel",
             can_x + btn_w / 2, btn_y + btn_h / 2, font_medium,
             pal.sub_text, true, true, btn_w - 12);
}

void UIController::renderFullscreenBottomHud(SDL_Renderer* renderer,
                                             const TrackInfo& ti,
                                             Visualizer& visualizer,
                                             const SDL_Rect& hud_rect,
                                             uint8_t info_alpha) {
    const UIStylePalette pal = getUIStylePalette(general_config.ui_theme);
    const bool jp = (general_config.language == LANG_JP);

    fillRect(renderer, hud_rect.x, hud_rect.y, hud_rect.w, hud_rect.h, pal.header_bg);
    drawLine(renderer, hud_rect.x, hud_rect.y, hud_rect.x + hud_rect.w, hud_rect.y, pal.border);

    if (ti.total_seconds > 0) {
        float ratio = std::clamp(static_cast<float>(ti.seconds) / static_cast<float>(ti.total_seconds), 0.0f, 1.0f);
        int prog_w = static_cast<int>(static_cast<float>(hud_rect.w) * ratio);
        fillRect(renderer, hud_rect.x, hud_rect.y, prog_w, std::max(2, static_cast<int>(2.0f * ui_scale)), pal.accent);
    }

    const int margin_x = static_cast<int>(16.0f * ui_scale);
    const int badge_w = static_cast<int>(148.0f * ui_scale);
    const int badge_h = static_cast<int>(30.0f * ui_scale);
    const int bx = hud_rect.x + hud_rect.w - badge_w - margin_x;
    const int by = hud_rect.y + (hud_rect.h - badge_h) / 2;
    fillRect(renderer, bx, by, badge_w, badge_h, pal.panel_bg);
    drawRect(renderer, bx, by, badge_w, badge_h, pal.accent);
    drawText(renderer, visualizer.getModeName(), bx + badge_w / 2, by + badge_h / 2,
             font_small, pal.accent, true, true, badge_w - 8);

    std::string time_str = (ti.total_seconds > 0)
        ? (formatTime(ti.seconds) + " / " + formatTime(ti.total_seconds))
        : formatTime(ti.seconds);
    int time_w = measureTextWidth(time_str, font_medium);
    int time_x = bx - static_cast<int>(18.0f * ui_scale) - time_w;
    int time_y = hud_rect.y + hud_rect.h / 2;
    drawText(renderer, time_str, time_x, time_y,
             font_medium, ColorRGBA(245, 250, 255, 255), false, true, time_w + 16);

    if (info_alpha > 0) {
        int left_x = hud_rect.x + margin_x;
        int left_w = std::max(80, time_x - left_x - static_cast<int>(20.0f * ui_scale));

        std::string title;
        std::string chips;
        if (ti.is_playing) {
            title = !ti.song.empty() ? ti.song : extractFileStem(ti.filename);
            chips = !ti.combined_chips.empty() ? ti.combined_chips : ti.system_type;
        } else {
            title = "DualTune NX";
            chips = jp ? "停止中" : "Stopped";
        }

        drawText(renderer, title,
                 left_x, hud_rect.y + static_cast<int>(hud_rect.h * 0.31f),
                 font_medium, ColorRGBA(245, 250, 255, info_alpha), false, true, left_w);
        if (!chips.empty()) {
            drawText(renderer, chips,
                     left_x, hud_rect.y + static_cast<int>(hud_rect.h * 0.74f),
                     font_small, ColorRGBA(pal.accent.r, pal.accent.g, pal.accent.b, info_alpha),
                     false, true, left_w);
        }
    }
}

void UIController::renderTrackStartAnimation(SDL_Renderer* renderer,
                                             const SDL_Rect& vis_rect,
                                             const SDL_Rect& target_rect) {
    if (!track_anim_active) return;

    const UIStylePalette pal = getUIStylePalette(general_config.ui_theme);
    const bool has_author = !anim_author.empty();
    const int base_w = std::min(vis_rect.w - static_cast<int>(48.0f * ui_scale),
                                static_cast<int>(540.0f * ui_scale));
    const int base_h = static_cast<int>((has_author ? 116.0f : 88.0f) * ui_scale);
    const int center_x = vis_rect.x + vis_rect.w / 2;
    const int center_y = vis_rect.y + vis_rect.h / 2;

    float cur_x = static_cast<float>(center_x - base_w / 2);
    float cur_y = static_cast<float>(center_y - base_h / 2);
    float cur_w = static_cast<float>(base_w);
    float cur_h = static_cast<float>(base_h);
    float card_alpha = 1.0f;
    float author_alpha = 1.0f;

    const float t = track_anim_timer;
    if (t < 0.35f) {
        float p = std::clamp(t / 0.35f, 0.0f, 1.0f);
        constexpr float c1 = 1.70158f;
        constexpr float c3 = c1 + 1.0f;
        float pm1 = p - 1.0f;
        float back = 1.0f + c3 * pm1 * pm1 * pm1 + c1 * pm1 * pm1;
        float scale = 0.78f + 0.22f * back;
        cur_w = static_cast<float>(base_w) * scale;
        cur_h = static_cast<float>(base_h) * scale;
        cur_x = static_cast<float>(center_x) - cur_w * 0.5f;
        cur_y = static_cast<float>(center_y) - cur_h * 0.5f;
        card_alpha = std::clamp(p * 1.4f, 0.0f, 1.0f);
    } else if (t >= 2.05f) {
        float p = std::clamp((t - 2.05f) / 0.90f, 0.0f, 1.0f);
        float e = (p < 0.5f)
            ? (4.0f * p * p * p)
            : (1.0f - 0.5f * std::pow(-2.0f * p + 2.0f, 3.0f));
        cur_x += (static_cast<float>(target_rect.x) - cur_x) * e;
        cur_y += (static_cast<float>(target_rect.y) - cur_y) * e;
        cur_w += (static_cast<float>(target_rect.w) - cur_w) * e;
        cur_h += (static_cast<float>(target_rect.h) - cur_h) * e;
        author_alpha = std::clamp(1.0f - p * 2.4f, 0.0f, 1.0f);
        card_alpha = (p < 0.65f) ? 1.0f : std::clamp((1.0f - p) / 0.35f, 0.0f, 1.0f);
    }

    const uint8_t a_bg = static_cast<uint8_t>(232.0f * card_alpha);
    const uint8_t a_fg = static_cast<uint8_t>(255.0f * card_alpha);
    if (a_fg == 0) return;

    const int rx = static_cast<int>(cur_x + 0.5f);
    const int ry = static_cast<int>(cur_y + 0.5f);
    const int rw = std::max(60, static_cast<int>(cur_w + 0.5f));
    const int rh = std::max(32, static_cast<int>(cur_h + 0.5f));

    fillRect(renderer, rx, ry, rw, rh, ColorRGBA(pal.panel_hdr_bg.r, pal.panel_hdr_bg.g, pal.panel_hdr_bg.b, a_bg));
    drawRect(renderer, rx, ry, rw, rh, ColorRGBA(pal.accent.r, pal.accent.g, pal.accent.b, a_fg));
    const int accent_w = std::max(3, static_cast<int>(4.0f * ui_scale));
    fillRect(renderer, rx + 1, ry + 1, accent_w, std::max(1, rh - 2),
             ColorRGBA(pal.accent.r, pal.accent.g, pal.accent.b, a_fg));

    const int pad_left = accent_w + static_cast<int>(14.0f * ui_scale);
    const int pad_right = static_cast<int>(12.0f * ui_scale);
    const int tx = rx + pad_left;
    const bool docked_size = (cur_h < 76.0f * ui_scale);
    const bool show_author = has_author && !docked_size && (author_alpha > 0.02f);
    TTF_Font* title_font = docked_size ? font_medium : font_large;
    const int fixed_mw = std::max(24, (docked_size ? target_rect.w : base_w) - pad_left - pad_right);

    SDL_Rect inner_clip{tx, ry + 2, std::max(1, rw - pad_left - 4), std::max(1, rh - 4)};
    SDL_RenderSetClipRect(renderer, &inner_clip);

    if (!show_author) {
        drawText(renderer, anim_title, tx, ry + static_cast<int>(rh * 0.32f),
                 title_font, ColorRGBA(245, 250, 255, a_fg), false, true, fixed_mw);
        if (!anim_chips.empty()) {
            drawText(renderer, anim_chips, tx, ry + static_cast<int>(rh * 0.74f),
                     font_small, ColorRGBA(pal.accent.r, pal.accent.g, pal.accent.b, a_fg),
                     false, true, fixed_mw);
        }
    } else {
        drawText(renderer, anim_title, tx, ry + static_cast<int>(rh * 0.25f),
                 title_font, ColorRGBA(245, 250, 255, a_fg), false, true, fixed_mw);
        uint8_t a_auth = static_cast<uint8_t>(255.0f * card_alpha * author_alpha);
        if (a_auth >= 4) {
            drawText(renderer, anim_author, tx, ry + static_cast<int>(rh * 0.54f),
                     font_medium, ColorRGBA(pal.sub_text.r, pal.sub_text.g, pal.sub_text.b, a_auth),
                     false, true, fixed_mw);
        }
        if (!anim_chips.empty()) {
            drawText(renderer, anim_chips, tx, ry + static_cast<int>(rh * 0.80f),
                     font_small, ColorRGBA(pal.accent.r, pal.accent.g, pal.accent.b, a_fg),
                     false, true, fixed_mw);
        }
    }

    SDL_RenderSetClipRect(renderer, nullptr);
}
