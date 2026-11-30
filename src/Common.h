#ifndef COMMON_H
#define COMMON_H

#include <SDL.h>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#ifndef IRAM_ATTR
#define IRAM_ATTR
#endif
#ifndef DRAM_ATTR
#define DRAM_ATTR
#endif
#ifndef FASTRUN
#define FASTRUN
#endif
#ifndef FLASHMEM
#define FLASHMEM
#endif

// 64-byte aligned allocation matching ARM64 cache line alignment
static inline void* aligned_malloc64(size_t size) {
    return memalign(64, size > 0 ? size : 64);
}

static inline void aligned_free64(void* ptr) {
    if (ptr) free(ptr);
}

static inline void* psp_malloc_aligned(size_t size) {
    return aligned_malloc64(size);
}

static inline void psp_free_aligned(void* ptr) {
    aligned_free64(ptr);
}

// Strict-alignment safe little-endian readers
static inline uint16_t read_le16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

static inline uint32_t read_le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

// Fast branchless 16-bit signed saturation clamp
static inline int16_t clamp16(int32_t val) {
    if (static_cast<int16_t>(val) == val) return static_cast<int16_t>(val);
    return static_cast<int16_t>((val >> 31) ^ 0x7FFF);
}

// Audio defaults (Switch native 48kHz stereo)
constexpr int DEFAULT_SAMPLE_RATE = 48000;
constexpr int AUDIO_CHANNELS = 2;
constexpr int AUDIO_FRAME_SAMPLES = 1024;

// Nintendo Switch display geometry
constexpr int SWITCH_HANDHELD_WIDTH = 1280;
constexpr int SWITCH_HANDHELD_HEIGHT = 720;
constexpr int SWITCH_DOCKED_WIDTH = 1920;
constexpr int SWITCH_DOCKED_HEIGHT = 1080;

// Piano roll & high-precision FFT settings (MIDI note 0..127 canonical)
constexpr int MAX_PIANO_KEYS = 128;
constexpr int NUM_PIANO_KEYS = 72; // Default 6-octave window size
constexpr int MIDI_NOTE_OFFSET = 0;
constexpr int FFT_SIZE = 2048;
constexpr int MAX_SPECTRUM_BARS = 96;

enum PianoOctaveMode {
    PIANO_4_OCT = 0, // 48 keys: C2 (MIDI 36) .. B5 (MIDI 83)
    PIANO_6_OCT = 1, // 72 keys: C1 (MIDI 24) .. B6 (MIDI 95)
    PIANO_8_OCT = 2, // 88 keys: A0 (MIDI 21) .. C8 (MIDI 108) (~8 octaves)
    PIANO_OCT_COUNT = 3
};

inline void getPianoKeyRange(PianoOctaveMode mode, int& out_start_midi, int& out_num_keys) {
    switch (mode) {
        case PIANO_4_OCT:
            out_start_midi = 36; // C2
            out_num_keys = 48;   // 4 octaves
            break;
        case PIANO_8_OCT:
            out_start_midi = 21; // A0
            out_num_keys = 88;   // Full 88-key (~8 octaves)
            break;
        case PIANO_6_OCT:
        default:
            out_start_midi = 24; // C1
            out_num_keys = 72;   // 6 octaves
            break;
    }
}

enum AppLanguage {
    LANG_EN = 0,
    LANG_JP = 1,
    LANG_COUNT = 2
};

enum VisualizerMode {
    VIS_MODE_SPECTRUM = 0,
    VIS_MODE_PIANOROLL = 1,
    VIS_MODE_COMBO = 2,
    VIS_MODE_COUNT = 3
};

enum RegionSetting {
    REGION_AUTO = 0,
    REGION_NTSC = 1, // 60Hz
    REGION_PAL  = 2  // 50Hz
};

enum FalloffSpeed {
    FALLOFF_SLOW = 0,
    FALLOFF_NORMAL = 1,
    FALLOFF_FAST = 2
};

enum RollSpeed {
    SPEED_SLOW = 0,
    SPEED_NORMAL = 1,
    SPEED_FAST = 2,
    SPEED_VERY_FAST = 3
};

enum ColorTheme {
    THEME_DEFAULT = 0,
    THEME_NEON = 1,
    THEME_RETRO = 2,
    THEME_CYBER = 3,
    THEME_PASTEL = 4,
    THEME_COUNT = 5
};

enum SpectrumColorMode {
    SPEC_COLOR_RAINBOW = 0,
    SPEC_COLOR_CYAN_BLUE = 1,
    SPEC_COLOR_NEON_PINK = 2,
    SPEC_COLOR_EMERALD_GREEN = 3,
    SPEC_COLOR_SUNSET_GOLD = 4,
    SPEC_COLOR_MONO_WHITE = 5,
    SPEC_COLOR_COUNT = 6
};

enum UITheme {
    UI_THEME_CYBER_DARK = 0,
    UI_THEME_MIDNIGHT_BLUE = 1,
    UI_THEME_RETRO_FAMICOM = 2,
    UI_THEME_SYNTHWAVE = 3,
    UI_THEME_EMERALD_MATRIX = 4,
    UI_THEME_SLATE_MONO = 5,
    UI_THEME_COUNT = 6
};

enum ViewTab {
    TAB_PLAYER = 0,
    TAB_MIXER = 1,
    TAB_SETTINGS = 2,
    TAB_COUNT = 3
};

enum VolumeVisualMode {
    VOL_VIS_OFF = 0,        // No register-volume visual change
    VOL_VIS_BRIGHTNESS = 1, // Modulate brightness by register volume
    VOL_VIS_OPACITY = 2,    // Modulate opacity (alpha) by register volume
    VOL_VIS_COUNT = 3
};

enum VolumeEffectDepth {
    VOL_DEPTH_LOW = 0,
    VOL_DEPTH_MEDIUM = 1,
    VOL_DEPTH_HIGH = 2,
    VOL_DEPTH_COUNT = 3
};

enum VolumeMaxRange {
    VOL_RANGE_15 = 0, // 0-15 (Full)
    VOL_RANGE_13 = 1, // 0-13 (13+ = 100% opaque / full brightness)
    VOL_RANGE_10 = 2, // 0-10 (10+ = 100% opaque / full brightness)
    VOL_RANGE_COUNT = 3
};

struct ChannelInfo {
    bool active = false;
    int noteIndex = -1;  // 0 .. NUM_PIANO_KEYS-1
    int channelType = 0; // 0:Pulse1, 1:Pulse2, 2:Triangle, 3:Noise, 4:DPCM/DAC, 5..:Expansion
    int volume = 0;      // 0 .. 15
    float freq = 0.0f;   // Hz
    std::string name;
    std::string chip;
    float user_volume = 1.0f; // 0.0f .. 1.0f
    bool is_muted = false;
};

struct TrackInfo {
    std::string filename;
    std::string song;
    std::string game;
    std::string author;
    std::string copyright;
    std::string system_type;
    int current_track = 0;
    int total_tracks = 0;
    int seconds = 0;
    int total_seconds = 0;
    bool is_playing = false;
    bool is_paused = false;
    bool is_dual_mode = false;
    bool has_note_data = true;
    std::string secondary_filename;
    std::string combined_chips;
};

struct FileItem {
    std::string name;
    std::string full_path;
    bool is_directory = false;
    size_t file_size = 0;
    bool is_multi_part = false;
    int part_number = 0; // 1 or 2
};

struct ColorRGBA {
    uint8_t r, g, b, a;
    ColorRGBA(uint8_t r = 255, uint8_t g = 255, uint8_t b = 255, uint8_t a = 255)
        : r(r), g(g), b(b), a(a) {}

    SDL_Color toSDL() const {
        return SDL_Color{r, g, b, a};
    }

    SDL_Color toSDL(uint8_t override_alpha) const {
        return SDL_Color{r, g, b, override_alpha};
    }
};

struct AudioConfig {
    int sample_rate = DEFAULT_SAMPLE_RATE;
    int buffer_ms = 120;
    RegionSetting region = REGION_AUTO;
    float master_volume = 0.8f;     // 0.0f .. 1.5f
    float main_part_volume = 1.0f;  // 0.0f .. 1.5f
    float sub_part_volume = 1.0f;   // 0.0f .. 1.5f
    bool auto_next_on_end = false;
    int loop_timeout_sec = 0;       // 0 = infinite
    bool dual_enabled = true;       // Ver 1.0 standard: Dual synchronous playback enabled
    bool rstick_volume_enabled = false; // Disabled by default to prevent accidental changes
};

struct VisualConfig {
    VisualizerMode vis_mode = VIS_MODE_COMBO;
    int spectrum_bars = 48;         // 24, 36, 48, 64, 96
    FalloffSpeed falloff = FALLOFF_NORMAL;
    bool fps_half = false;          // false = 60fps, true = 30fps
    RollSpeed roll_speed = SPEED_NORMAL;
    float note_speed_px = 260.0f;   // tuned for 720p/1080p height
    ColorTheme color_theme = THEME_DEFAULT;
    SpectrumColorMode spectrum_color = SPEC_COLOR_RAINBOW;
    VolumeVisualMode volume_visual = VOL_VIS_BRIGHTNESS;
    VolumeEffectDepth volume_depth = VOL_DEPTH_MEDIUM;
    VolumeMaxRange volume_max_range = VOL_RANGE_15;
    PianoOctaveMode piano_octaves = PIANO_6_OCT;
    bool show_debug_overlay = false;
};

struct GeneralConfig {
    AppLanguage language = LANG_EN;
    UITheme ui_theme = UI_THEME_CYBER_DARK;
    std::string startup_dir;        // Empty = auto-detect default folders
};

inline char* getAppDirBuf() {
    static char app_dir[512] = "sdmc:/switch/DualTune_NX";
    return app_dir;
}

inline void setAppDir(const char* path) {
    if (!path) return;
    std::snprintf(getAppDirBuf(), 512, "%s", path);
}

inline std::string getAppDir() {
    return std::string(getAppDirBuf());
}

inline std::string getSettingsFilePath() {
    return getAppDir() + "/player_settings.cfg";
}

inline bool saveSettingsHelper(const AudioConfig& acfg, const VisualConfig& vcfg, const GeneralConfig& gcfg) {
    std::string dir = getAppDir();
    if (!dir.empty()) {
        mkdir("sdmc:/switch", 0777);
        mkdir(dir.c_str(), 0777);
    }
    FILE* f = std::fopen(getSettingsFilePath().c_str(), "w");
    if (!f) return false;

    std::fprintf(f, "sample_rate=%d\n", acfg.sample_rate);
    std::fprintf(f, "buffer_ms=%d\n", acfg.buffer_ms);
    std::fprintf(f, "region=%d\n", static_cast<int>(acfg.region));
    std::fprintf(f, "master_volume=%.3f\n", acfg.master_volume);
    std::fprintf(f, "main_part_volume=%.3f\n", acfg.main_part_volume);
    std::fprintf(f, "sub_part_volume=%.3f\n", acfg.sub_part_volume);
    std::fprintf(f, "auto_next_on_end=%d\n", acfg.auto_next_on_end ? 1 : 0);
    std::fprintf(f, "loop_timeout_sec=%d\n", acfg.loop_timeout_sec);
    std::fprintf(f, "dual_enabled=%d\n", acfg.dual_enabled ? 1 : 0);
    std::fprintf(f, "rstick_volume_enabled=%d\n", acfg.rstick_volume_enabled ? 1 : 0);
    std::fprintf(f, "vis_mode=%d\n", static_cast<int>(vcfg.vis_mode));
    std::fprintf(f, "spectrum_bars=%d\n", vcfg.spectrum_bars);
    std::fprintf(f, "falloff=%d\n", static_cast<int>(vcfg.falloff));
    std::fprintf(f, "fps_half=%d\n", vcfg.fps_half ? 1 : 0);
    std::fprintf(f, "roll_speed=%d\n", static_cast<int>(vcfg.roll_speed));
    std::fprintf(f, "note_speed_px=%.1f\n", vcfg.note_speed_px);
    std::fprintf(f, "color_theme=%d\n", static_cast<int>(vcfg.color_theme));
    std::fprintf(f, "spectrum_color=%d\n", static_cast<int>(vcfg.spectrum_color));
    std::fprintf(f, "volume_visual=%d\n", static_cast<int>(vcfg.volume_visual));
    std::fprintf(f, "volume_depth=%d\n", static_cast<int>(vcfg.volume_depth));
    std::fprintf(f, "volume_max_range=%d\n", static_cast<int>(vcfg.volume_max_range));
    std::fprintf(f, "piano_octaves=%d\n", static_cast<int>(vcfg.piano_octaves));
    std::fprintf(f, "show_debug_overlay=%d\n", vcfg.show_debug_overlay ? 1 : 0);
    std::fprintf(f, "language=%d\n", static_cast<int>(gcfg.language));
    std::fprintf(f, "ui_theme=%d\n", static_cast<int>(gcfg.ui_theme));
    std::fprintf(f, "startup_dir=%s\n", gcfg.startup_dir.c_str());
    std::fflush(f);
    fsync(fileno(f));
    std::fclose(f);
    return true;
}

inline bool loadSettingsHelper(AudioConfig& acfg, VisualConfig& vcfg, GeneralConfig& gcfg) {
    FILE* f = std::fopen(getSettingsFilePath().c_str(), "r");
    if (!f) return false;

    char line[640];
    while (std::fgets(line, sizeof(line), f)) {
        size_t len = std::strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        char* eq = std::strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char* key = line;
        const char* val = eq + 1;

        if (std::strcmp(key, "sample_rate") == 0) acfg.sample_rate = std::atoi(val);
        else if (std::strcmp(key, "buffer_ms") == 0) acfg.buffer_ms = std::atoi(val);
        else if (std::strcmp(key, "region") == 0) acfg.region = static_cast<RegionSetting>(std::atoi(val));
        else if (std::strcmp(key, "master_volume") == 0) acfg.master_volume = static_cast<float>(std::atof(val));
        else if (std::strcmp(key, "main_part_volume") == 0) acfg.main_part_volume = static_cast<float>(std::atof(val));
        else if (std::strcmp(key, "sub_part_volume") == 0) acfg.sub_part_volume = static_cast<float>(std::atof(val));
        else if (std::strcmp(key, "auto_next_on_end") == 0) acfg.auto_next_on_end = (std::atoi(val) != 0);
        else if (std::strcmp(key, "loop_timeout_sec") == 0) acfg.loop_timeout_sec = std::atoi(val);
        else if (std::strcmp(key, "dual_enabled") == 0) acfg.dual_enabled = (std::atoi(val) != 0);
        else if (std::strcmp(key, "rstick_volume_enabled") == 0) acfg.rstick_volume_enabled = (std::atoi(val) != 0);
        else if (std::strcmp(key, "vis_mode") == 0) {
            int m = std::atoi(val);
            if (m >= 0 && m < VIS_MODE_COUNT) vcfg.vis_mode = static_cast<VisualizerMode>(m);
        }
        else if (std::strcmp(key, "spectrum_bars") == 0) vcfg.spectrum_bars = std::atoi(val);
        else if (std::strcmp(key, "falloff") == 0) vcfg.falloff = static_cast<FalloffSpeed>(std::atoi(val));
        else if (std::strcmp(key, "fps_half") == 0) vcfg.fps_half = (std::atoi(val) != 0);
        else if (std::strcmp(key, "roll_speed") == 0) {
            int s = std::atoi(val);
            if (s >= 0 && s <= 3) vcfg.roll_speed = static_cast<RollSpeed>(s);
        }
        else if (std::strcmp(key, "note_speed_px") == 0) vcfg.note_speed_px = static_cast<float>(std::atof(val));
        else if (std::strcmp(key, "color_theme") == 0) vcfg.color_theme = static_cast<ColorTheme>(std::atoi(val));
        else if (std::strcmp(key, "spectrum_color") == 0) {
            int sc = std::atoi(val);
            if (sc >= 0 && sc < SPEC_COLOR_COUNT) vcfg.spectrum_color = static_cast<SpectrumColorMode>(sc);
        }
        else if (std::strcmp(key, "volume_visual") == 0) {
            int m = std::atoi(val);
            if (m >= 0 && m < VOL_VIS_COUNT) vcfg.volume_visual = static_cast<VolumeVisualMode>(m);
        }
        else if (std::strcmp(key, "volume_depth") == 0) {
            int d = std::atoi(val);
            if (d >= 0 && d < VOL_DEPTH_COUNT) vcfg.volume_depth = static_cast<VolumeEffectDepth>(d);
        }
        else if (std::strcmp(key, "volume_max_range") == 0) {
            int r = std::atoi(val);
            if (r >= 0 && r < VOL_RANGE_COUNT) vcfg.volume_max_range = static_cast<VolumeMaxRange>(r);
        }
        else if (std::strcmp(key, "volume_brightness") == 0) {
            int m = std::atoi(val);
            if (m == 0) {
                vcfg.volume_visual = VOL_VIS_OFF;
            } else if (m >= 1 && m <= 3) {
                vcfg.volume_visual = VOL_VIS_BRIGHTNESS;
                vcfg.volume_depth = static_cast<VolumeEffectDepth>(m - 1);
            }
        }
        else if (std::strcmp(key, "note_volume_brightness") == 0) {
            vcfg.volume_visual = (std::atoi(val) != 0) ? VOL_VIS_BRIGHTNESS : VOL_VIS_OFF;
        }
        else if (std::strcmp(key, "piano_octaves") == 0) {
            int o = std::atoi(val);
            if (o >= 0 && o < PIANO_OCT_COUNT) vcfg.piano_octaves = static_cast<PianoOctaveMode>(o);
        }
        else if (std::strcmp(key, "show_debug_overlay") == 0) vcfg.show_debug_overlay = (std::atoi(val) != 0);
        else if (std::strcmp(key, "language") == 0) {
            int l = std::atoi(val);
            if (l >= 0 && l < LANG_COUNT) gcfg.language = static_cast<AppLanguage>(l);
        }
        else if (std::strcmp(key, "ui_theme") == 0) {
            int t = std::atoi(val);
            if (t >= 0 && t < UI_THEME_COUNT) gcfg.ui_theme = static_cast<UITheme>(t);
        }
        else if (std::strcmp(key, "startup_dir") == 0) gcfg.startup_dir = val;
    }
    std::fclose(f);
    return true;
}

inline void resetSettingsHelper(AudioConfig& acfg, VisualConfig& vcfg, GeneralConfig& gcfg) {
    acfg = AudioConfig();
    vcfg = VisualConfig();
    gcfg = GeneralConfig();
    std::remove(getSettingsFilePath().c_str());
}

#endif // COMMON_H
