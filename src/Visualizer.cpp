#include "Visualizer.h"

#ifdef __SWITCH__
#include <switch.h>
#endif

#include <algorithm>
#include <cmath>

namespace {

constexpr double PI_VAL = 3.14159265358979323846;
constexpr int LOG2_N = 11;
static_assert((1 << LOG2_N) == FFT_SIZE, "FFT_SIZE must match 2^LOG2_N (2048)");

ColorRGBA hslToRgb(float h, float s, float l) {
    float c = (1.0f - std::abs(2.0f * l - 1.0f)) * s;
    float x = c * (1.0f - std::abs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
    float m = l - c * 0.5f;
    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (h < 60.0f) { r = c; g = x; b = 0.0f; }
    else if (h < 120.0f) { r = x; g = c; b = 0.0f; }
    else if (h < 180.0f) { r = 0.0f; g = c; b = x; }
    else if (h < 240.0f) { r = 0.0f; g = x; b = c; }
    else if (h < 300.0f) { r = x; g = 0.0f; b = c; }
    else { r = c; g = 0.0f; b = x; }
    return ColorRGBA(
        static_cast<uint8_t>((r + m) * 255.0f),
        static_cast<uint8_t>((g + m) * 255.0f),
        static_cast<uint8_t>((b + m) * 255.0f),
        255);
}

} // namespace

Visualizer::Visualizer() {
    for (int i = 0; i < 64; i++) {
        channel_last_active_key[i] = -1;
    }

    // Precompute Hann window & 11-bit bit-reversal table (2^11 = 2048)
    for (int i = 0; i < FFT_SIZE; i++) {
        double w = 0.5 * (1.0 - std::cos((2.0 * PI_VAL * i) / (FFT_SIZE - 1)));
        window_float[i] = static_cast<float>(w);

        uint16_t rev = 0;
        uint16_t x = static_cast<uint16_t>(i);
        for (int b = 0; b < LOG2_N; b++) {
            rev = static_cast<uint16_t>((rev << 1) | (x & 1u));
            x >>= 1;
        }
        bitrev[i] = rev;
    }

    // Precompute Radix-2 twiddle factors
    for (int k = 0; k < FFT_SIZE / 2; k++) {
        double angle = (2.0 * PI_VAL * k) / FFT_SIZE;
        twiddle_cos[k] = static_cast<float>(std::cos(angle));
        twiddle_sin[k] = static_cast<float>(-std::sin(angle));
    }

    active_notes.reserve(1024);
    pending_samples.reserve(FFT_SIZE);
    worker_samples.reserve(FFT_SIZE);
    batch_verts.reserve(8192);
    batch_indices.reserve(12288);
}

Visualizer::~Visualizer() {
    shutdown();
}

bool Visualizer::init(int width, int height) {
    view_width = width;
    view_height = height;
    applyConfig(current_config);

    if (!fft_running.exchange(true)) {
        fft_thread = std::thread(&Visualizer::fftWorkerLoop, this);
    }
    return true;
}

void Visualizer::shutdown() {
    if (fft_running.exchange(false)) {
        {
            std::lock_guard<std::mutex> lk(fft_mutex);
            fft_cv.notify_all();
        }
        if (fft_thread.joinable()) {
            fft_thread.join();
        }
    }
}

void Visualizer::applyConfig(const VisualConfig& config) {
    current_config = config;
    current_mode = config.vis_mode;
    if (config.note_speed_px >= 40.0f) {
        scroll_speed_px = config.note_speed_px;
    } else {
        switch (config.roll_speed) {
            case SPEED_SLOW:      scroll_speed_px = 160.0f; break;
            case SPEED_NORMAL:    scroll_speed_px = 260.0f; break;
            case SPEED_FAST:      scroll_speed_px = 380.0f; break;
            case SPEED_VERY_FAST: scroll_speed_px = 520.0f; break;
        }
        current_config.note_speed_px = scroll_speed_px;
    }
}

void Visualizer::toggleMode() {
    int next = (static_cast<int>(current_mode) + 1) % VIS_MODE_COUNT;
    setMode(static_cast<VisualizerMode>(next));
}

const char* Visualizer::getModeName() const {
    switch (current_mode) {
        case VIS_MODE_SPECTRUM:  return "SPECTRUM";
        case VIS_MODE_PIANOROLL: return "PIANO ROLL";
        case VIS_MODE_COMBO:     return "COMBO";
        default:                 return "VIS";
    }
}

void Visualizer::setSpeed(RollSpeed speed) {
    current_config.roll_speed = speed;
    switch (speed) {
        case SPEED_SLOW:      current_config.note_speed_px = 160.0f; break;
        case SPEED_NORMAL:    current_config.note_speed_px = 260.0f; break;
        case SPEED_FAST:      current_config.note_speed_px = 380.0f; break;
        case SPEED_VERY_FAST: current_config.note_speed_px = 520.0f; break;
    }
    applyConfig(current_config);
}

void Visualizer::setSpeedPx(float px) {
    scroll_speed_px = std::clamp(px, 60.0f, 900.0f);
    current_config.note_speed_px = scroll_speed_px;
}

void Visualizer::setColorTheme(ColorTheme theme) {
    current_config.color_theme = theme;
}

const char* Visualizer::getThemeName() const {
    switch (current_config.color_theme) {
        case THEME_NEON:   return "NEON";
        case THEME_RETRO:  return "RETRO";
        case THEME_CYBER:  return "CYBER";
        case THEME_PASTEL: return "PASTEL";
        case THEME_DEFAULT:
        default:           return "DEFAULT";
    }
}

void Visualizer::setSpectrumColorMode(SpectrumColorMode mode) {
    current_config.spectrum_color = mode;
}

const char* Visualizer::getSpectrumColorName(bool jp) const {
    switch (current_config.spectrum_color) {
        case SPEC_COLOR_CYAN_BLUE:
            return jp ? "シアン・ブルー (Cyan Blue)" : "Cyan / Ice Blue";
        case SPEC_COLOR_NEON_PINK:
            return jp ? "ネオンピンク・紫 (Neon Pink)" : "Neon Pink / Purple";
        case SPEC_COLOR_EMERALD_GREEN:
            return jp ? "エメラルド・ライム (Emerald)" : "Emerald / Lime";
        case SPEC_COLOR_SUNSET_GOLD:
            return jp ? "サンセット・ゴールド (Sunset)" : "Sunset / Gold";
        case SPEC_COLOR_MONO_WHITE:
            return jp ? "モノクロ・ホワイト (Mono White)" : "Pure White / Silver";
        case SPEC_COLOR_RAINBOW:
        default:
            return jp ? "レインボー (Rainbow / 標準)" : "Rainbow (Default)";
    }
}

void Visualizer::setSpectrumBars(int bars) {
    current_config.spectrum_bars = std::clamp(bars, 16, MAX_SPECTRUM_BARS);
}

void Visualizer::setFalloffSpeed(FalloffSpeed falloff) {
    current_config.falloff = falloff;
}

void Visualizer::setVolumeVisualMode(VolumeVisualMode mode) {
    current_config.volume_visual = mode;
}

const char* Visualizer::getVolumeVisualName(bool jp) const {
    switch (current_config.volume_visual) {
        case VOL_VIS_OFF:
            return jp ? "OFF (変化なし)" : "OFF (Fixed)";
        case VOL_VIS_OPACITY:
            return jp ? "透明度変化 (Opacity)" : "Opacity (Alpha)";
        case VOL_VIS_BRIGHTNESS:
        default:
            return jp ? "明るさ変化 (Brightness)" : "Brightness";
    }
}

void Visualizer::setVolumeEffectDepth(VolumeEffectDepth depth) {
    current_config.volume_depth = depth;
}

const char* Visualizer::getVolumeEffectDepthName(bool jp) const {
    switch (current_config.volume_depth) {
        case VOL_DEPTH_LOW:
            return jp ? "弱 (LOW / 明るめ)" : "LOW (Mild)";
        case VOL_DEPTH_HIGH:
            return jp ? "強 (HIGH / くっきり)" : "HIGH (Deep)";
        case VOL_DEPTH_MEDIUM:
        default:
            return jp ? "中 (MEDIUM / 標準)" : "MEDIUM (Balanced)";
    }
}

void Visualizer::setVolumeMaxRange(VolumeMaxRange range) {
    current_config.volume_max_range = range;
}

const char* Visualizer::getVolumeMaxRangeName(bool jp) const {
    switch (current_config.volume_max_range) {
        case VOL_RANGE_13:
            return jp ? "0 - 13 (13以上で最大)" : "0 - 13 (13+ = Max)";
        case VOL_RANGE_10:
            return jp ? "0 - 10 (10以上で最大)" : "0 - 10 (10+ = Max)";
        case VOL_RANGE_15:
        default:
            return jp ? "0 - 15 (標準)" : "0 - 15 (Full)";
    }
}

void Visualizer::setPianoOctaveMode(PianoOctaveMode mode) {
    current_config.piano_octaves = mode;
}

const char* Visualizer::getPianoOctaveName() const {
    switch (current_config.piano_octaves) {
        case PIANO_4_OCT: return "4 Octaves (48 Keys)";
        case PIANO_8_OCT: return "Full ~8 Octaves (88 Keys)";
        case PIANO_6_OCT:
        default:          return "6 Octaves (72 Keys)";
    }
}

void Visualizer::resetPianoRoll() {
    active_notes.clear();
    std::fill(std::begin(key_active), std::end(key_active), false);
    std::fill(std::begin(channel_last_active_key), std::end(channel_last_active_key), -1);

    {
        std::lock_guard<std::mutex> rlk(fft_result_mutex);
        std::fill(std::begin(render_spectrum_peaks), std::end(render_spectrum_peaks), 0.0f);
        std::fill(std::begin(render_peak_holds), std::end(render_peak_holds), 0.0f);
    }
    {
        std::lock_guard<std::mutex> lk(fft_mutex);
        fft_reset_requested = true;
        fft_job_pending = false;
        fft_cv.notify_one();
    }
}

ColorRGBA Visualizer::getChannelColor(int channelIndex, int channelType, const std::string& chip_name, int volume) const {
    (void)channelIndex;

    std::string base_chip = chip_name;
    bool is_secondary_part = false;
    if (base_chip.size() >= 4 && base_chip[0] == '[' &&
        (base_chip[1] == '1' || base_chip[1] == '2') &&
        base_chip[2] == ']' && base_chip[3] == ' ') {
        is_secondary_part = (base_chip[1] == '2');
        base_chip = base_chip.substr(4);
    }

    float hue = 0.0f;
    float lit_offset = 0.0f;
    bool matched = false;

    if (base_chip == "2A03") {
        static const float hues[5] = { 0.0f, 212.0f, 140.0f, 30.0f, 282.0f };
        static const float lits[5] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.03f };
        int idx = (channelType >= 0 && channelType < 5) ? channelType : 0;
        hue = hues[idx];
        lit_offset = lits[idx];
        matched = true;
    } else if (base_chip == "VRC6") {
        static const float hues[3] = { 54.0f, 180.0f, 326.0f };
        static const float lits[3] = { 0.02f, 0.0f, 0.02f };
        int idx = (channelType >= 0 && channelType < 3) ? channelType : 0;
        hue = hues[idx];
        lit_offset = lits[idx];
        matched = true;
    } else if (base_chip == "VRC7") {
        static const float hues[6] = { 42.0f, 166.0f, 238.0f, 348.0f, 88.0f, 264.0f };
        static const float lits[6] = { 0.04f, 0.0f, 0.05f, 0.03f, 0.02f, 0.06f };
        int idx = (channelType >= 0 && channelType < 6) ? channelType : 0;
        hue = hues[idx];
        lit_offset = lits[idx];
        matched = true;
    } else if (base_chip == "FDS") {
        hue = 196.0f;
        lit_offset = 0.05f;
        matched = true;
    } else if (base_chip == "MMC5") {
        static const float hues[2] = { 74.0f, 12.0f };
        static const float lits[2] = { 0.04f, 0.06f };
        int idx = (channelType >= 0 && channelType < 2) ? channelType : 0;
        hue = hues[idx];
        lit_offset = lits[idx];
        matched = true;
    } else if (base_chip == "Sunsoft 5B" || base_chip == "FME-7") {
        static const float hues[3] = { 156.0f, 248.0f, 308.0f };
        static const float lits[3] = { 0.05f, 0.07f, 0.04f };
        int idx = (channelType >= 0 && channelType < 3) ? channelType : 0;
        hue = hues[idx];
        lit_offset = lits[idx];
        matched = true;
    } else if (base_chip == "N163") {
        int idx = (channelType >= 0) ? (channelType % 8) : 0;
        hue = std::fmod(20.0f + static_cast<float>(idx) * 45.0f, 360.0f);
        lit_offset = (idx % 2 == 0) ? 0.02f : 0.06f;
        matched = true;
    } else if (base_chip == "YM2612") {
        static const float hues[7] = { 204.0f, 240.0f, 168.0f, 276.0f, 312.0f, 348.0f, 32.0f };
        static const float lits[7] = { 0.00f, 0.03f, 0.01f, 0.04f, 0.02f, 0.00f, 0.05f };
        int idx = (channelType >= 0 && channelType < 7) ? channelType : (std::abs(channelType) % 7);
        hue = hues[idx];
        lit_offset = lits[idx];
        matched = true;
    } else if (base_chip == "SN76489") {
        static const float hues[4] = { 52.0f, 92.0f, 136.0f, 22.0f };
        static const float lits[4] = { 0.02f, 0.00f, 0.03f, 0.02f };
        int idx = (channelType >= 0 && channelType < 4) ? channelType : (std::abs(channelType) % 4);
        hue = hues[idx];
        lit_offset = lits[idx];
        matched = true;
    } else if (base_chip == "YM2151") {
        static const float hues[8] = { 336.0f, 14.0f, 52.0f, 98.0f, 154.0f, 204.0f, 252.0f, 296.0f };
        static const float lits[8] = { 0.00f, 0.03f, 0.01f, 0.04f, 0.00f, 0.03f, 0.05f, 0.02f };
        int idx = (channelType >= 0 && channelType < 8) ? channelType : (std::abs(channelType) % 8);
        hue = hues[idx];
        lit_offset = lits[idx];
        matched = true;
    } else if (base_chip.rfind("YMZ280B", 0) == 0) {
        static const float hues[8] = { 148.0f, 182.0f, 216.0f, 248.0f, 282.0f, 316.0f, 350.0f, 26.0f };
        static const float lits[8] = { 0.00f, 0.03f, 0.01f, 0.04f, 0.02f, 0.05f, 0.01f, 0.03f };
        int idx = (channelType >= 0 && channelType < 8) ? channelType : (std::abs(channelType) % 8);
        hue = hues[idx] + (base_chip == "YMZ280B#2" ? 18.0f : 0.0f);
        lit_offset = lits[idx];
        matched = true;
    } else if (base_chip == "YM2413") {
        static const float hues[9] = { 28.0f, 64.0f, 100.0f, 140.0f, 180.0f, 220.0f, 260.0f, 300.0f, 340.0f };
        int idx = (channelType >= 0 && channelType < 9) ? channelType : (std::abs(channelType) % 9);
        hue = hues[idx];
        lit_offset = (idx % 2 == 0) ? 0.01f : 0.05f;
        matched = true;
    } else if (base_chip == "GB DMG" || base_chip.find("Game Boy") != std::string::npos) {
        static const float hues[4] = { 86.0f, 146.0f, 206.0f, 38.0f };
        int idx = (channelType >= 0 && channelType < 4) ? channelType : (std::abs(channelType) % 4);
        hue = hues[idx];
        lit_offset = (idx % 2 == 0) ? 0.01f : 0.04f;
        matched = true;
    } else if (base_chip == "AY8910") {
        static const float hues[3] = { 272.0f, 192.0f, 332.0f };
        int idx = (channelType >= 0 && channelType < 3) ? channelType : (std::abs(channelType) % 3);
        hue = hues[idx];
        lit_offset = 0.02f;
        matched = true;
    }

    if (!matched) {
        uint32_t h = 2166136261u;
        for (unsigned char c : base_chip) {
            h ^= c;
            h *= 16777619u;
        }
        hue = std::fmod(static_cast<float>(h % 360u) + static_cast<float>(std::max(0, channelType)) * 47.0f, 360.0f);
    }

    if (is_secondary_part) {
        hue = std::fmod(hue + 16.0f, 360.0f);
    } else {
        hue = std::fmod(hue, 360.0f);
        if (hue < 0.0f) hue += 360.0f;
    }

    float sat = 0.88f;
    float lit = 0.60f;
    switch (current_config.color_theme) {
        case THEME_NEON:   sat = 0.98f; lit = 0.58f; break;
        case THEME_RETRO:  sat = 0.75f; lit = 0.54f; break;
        case THEME_CYBER:  sat = 0.95f; lit = 0.56f; break;
        case THEME_PASTEL: sat = 0.70f; lit = 0.73f; break;
        case THEME_DEFAULT:
        default:           sat = 0.88f; lit = 0.60f; break;
    }

    float max_lit = std::clamp(lit + lit_offset, 0.38f, 0.85f);
    uint8_t out_alpha = 240;
    int max_vol = 15;
    if (current_config.volume_max_range == VOL_RANGE_13) max_vol = 13;
    else if (current_config.volume_max_range == VOL_RANGE_10) max_vol = 10;
    const float vnorm = static_cast<float>(std::clamp(volume, 0, max_vol)) / static_cast<float>(max_vol);

    if (current_config.volume_visual == VOL_VIS_BRIGHTNESS) {
        float min_lit = 0.34f;
        switch (current_config.volume_depth) {
            case VOL_DEPTH_LOW:    min_lit = 0.46f; break;
            case VOL_DEPTH_HIGH:   min_lit = 0.22f; break;
            case VOL_DEPTH_MEDIUM:
            default:               min_lit = 0.34f; break;
        }
        lit = min_lit + (max_lit - min_lit) * vnorm;
        sat = std::clamp(sat * (0.78f + 0.22f * vnorm), 0.45f, 1.0f);
    } else if (current_config.volume_visual == VOL_VIS_OPACITY) {
        lit = max_lit;
        if (volume <= 0) {
            out_alpha = 0;
        } else if (volume >= max_vol) {
            out_alpha = 255;
        } else {
            float gamma = 1.35f;
            switch (current_config.volume_depth) {
                case VOL_DEPTH_LOW:    gamma = 0.85f; break;
                case VOL_DEPTH_HIGH:   gamma = 2.00f; break;
                case VOL_DEPTH_MEDIUM:
                default:               gamma = 1.35f; break;
            }
            out_alpha = static_cast<uint8_t>(std::round(255.0f * std::pow(vnorm, gamma)));
        }
    } else {
        lit = max_lit;
    }

    ColorRGBA res = hslToRgb(hue, sat, lit);
    res.a = out_alpha;
    return res;
}

void Visualizer::rebuildBinLookup(int num_bars, int sample_rate) {
    if (cached_bin_bars == num_bars && cached_bin_sr == sample_rate) return;
    cached_bin_bars = num_bars;
    cached_bin_sr = sample_rate;

    constexpr int num_bins = FFT_SIZE / 2;
    const float sr = (sample_rate > 0) ? static_cast<float>(sample_rate) : static_cast<float>(DEFAULT_SAMPLE_RATE);
    const float bin_freq_step = sr / static_cast<float>(FFT_SIZE);

    for (int b = 0; b < num_bars; b++) {
        float f_low = 40.0f * std::pow(18000.0f / 40.0f, static_cast<float>(b) / num_bars);
        float f_high = 40.0f * std::pow(18000.0f / 40.0f, static_cast<float>(b + 1) / num_bars);

        int bin_start = std::max(1, static_cast<int>(f_low / bin_freq_step));
        int bin_end = std::min(num_bins - 1, static_cast<int>(f_high / bin_freq_step));
        if (bin_end < bin_start) bin_end = bin_start;
        bin_starts[b] = bin_start;
        bin_ends[b] = bin_end;
    }
}

void Visualizer::computeFloatFFT(const std::vector<float>& samples) {
    const size_t offset = samples.size() - FFT_SIZE;
    for (int i = 0; i < FFT_SIZE; i++) {
        float s = samples[offset + static_cast<size_t>(i)] * window_float[i];
        uint16_t r = bitrev[i];
        fft_re[r] = s;
        fft_im[r] = 0.0f;
    }

    for (int len = 2; len <= FFT_SIZE; len <<= 1) {
        const int half = len >> 1;
        const int step = FFT_SIZE / len;
        for (int i = 0; i < FFT_SIZE; i += len) {
            for (int k = 0; k < half; k++) {
                const int idx1 = i + k;
                const int idx2 = idx1 + half;
                const int tw = k * step;
                const float wr = twiddle_cos[tw];
                const float wi = twiddle_sin[tw];

                const float xr = fft_re[idx2];
                const float xi = fft_im[idx2];
                const float tr = wr * xr - wi * xi;
                const float ti = wr * xi + wi * xr;

                const float ur = fft_re[idx1];
                const float ui = fft_im[idx1];
                fft_re[idx1] = ur + tr;
                fft_im[idx1] = ui + ti;
                fft_re[idx2] = ur - tr;
                fft_im[idx2] = ui - ti;
            }
        }
    }
}

void Visualizer::fftWorkerLoop() {
#ifdef __SWITCH__
    // Pin 2048-point FFT & spectrum analysis worker to Switch CPU Core 2
    svcSetThreadCoreMask(threadGetCurHandle(), 2, 1u << 2);
#endif

    while (fft_running.load()) {
        int local_sr = DEFAULT_SAMPLE_RATE;
        float local_dt = 0.016f;
        int local_bars = 48;
        FalloffSpeed local_falloff = FALLOFF_NORMAL;
        bool do_reset = false;
        bool has_job = false;

        {
            std::unique_lock<std::mutex> lk(fft_mutex);
            fft_cv.wait(lk, [this]() {
                return !fft_running.load() || fft_job_pending || fft_reset_requested;
            });
            if (!fft_running.load()) break;

            if (fft_reset_requested) {
                do_reset = true;
                fft_reset_requested = false;
            }
            if (fft_job_pending && pending_samples.size() >= FFT_SIZE) {
                worker_samples.swap(pending_samples);
                local_sr = pending_sample_rate;
                local_dt = pending_dt;
                local_bars = pending_num_bars;
                local_falloff = pending_falloff;
                fft_job_pending = false;
                has_job = true;
            } else {
                fft_job_pending = false;
            }
        }

        if (do_reset) {
            std::fill(std::begin(spectrum_peaks), std::end(spectrum_peaks), 0.0f);
            std::fill(std::begin(peak_holds), std::end(peak_holds), 0.0f);
            std::fill(std::begin(peak_hold_ticks), std::end(peak_hold_ticks), 0);
        }

        if (!has_job || worker_samples.size() < FFT_SIZE) {
            continue;
        }

        computeFloatFFT(worker_samples);
        rebuildBinLookup(local_bars, local_sr);

        float falloff_rate = 2.2f;
        switch (local_falloff) {
            case FALLOFF_SLOW:   falloff_rate = 1.0f; break;
            case FALLOFF_NORMAL: falloff_rate = 2.2f; break;
            case FALLOFF_FAST:   falloff_rate = 3.8f; break;
        }

        constexpr float inv_norm = 1.0f / (static_cast<float>(FFT_SIZE) * 0.25f);
        for (int b = 0; b < local_bars; b++) {
            int bin_start = bin_starts[b];
            int bin_end = bin_ends[b];

            float max_mag_sq = 0.0f;
            for (int k = bin_start; k <= bin_end; k++) {
                float re = fft_re[k];
                float im = fft_im[k];
                float mag_sq = re * re + im * im;
                if (mag_sq > max_mag_sq) max_mag_sq = mag_sq;
            }
            float max_mag = std::sqrt(max_mag_sq) * inv_norm;

            float target_level = std::log10(1.0f + max_mag * 12.0f) * 1.3f;
            if (target_level > 1.0f) target_level = 1.0f;

            if (target_level > spectrum_peaks[b]) {
                spectrum_peaks[b] = target_level;
            } else {
                spectrum_peaks[b] = std::max(0.0f, spectrum_peaks[b] - falloff_rate * local_dt);
            }

            if (spectrum_peaks[b] >= peak_holds[b]) {
                peak_holds[b] = spectrum_peaks[b];
                peak_hold_ticks[b] = 18;
            } else {
                if (peak_hold_ticks[b] > 0) {
                    peak_hold_ticks[b]--;
                } else {
                    peak_holds[b] = std::max(0.0f, peak_holds[b] - (falloff_rate * 0.7f) * local_dt);
                }
            }
        }

        {
            std::lock_guard<std::mutex> rlk(fft_result_mutex);
            std::copy(spectrum_peaks, spectrum_peaks + local_bars, render_spectrum_peaks);
            std::copy(peak_holds, peak_holds + local_bars, render_peak_holds);
        }
    }
}

void Visualizer::update(float delta_time,
                        const std::vector<float>& audio_samples,
                        int sample_rate,
                        const std::vector<ChannelInfo>& channels) {
    // 1. Dispatch 2048-point FFT job asynchronously to Core 2 worker
    if (current_mode != VIS_MODE_PIANOROLL && audio_samples.size() >= FFT_SIZE) {
        std::lock_guard<std::mutex> lk(fft_mutex);
        pending_samples = audio_samples;
        pending_sample_rate = sample_rate;
        pending_dt = delta_time;
        pending_num_bars = std::clamp(current_config.spectrum_bars, 16, MAX_SPECTRUM_BARS);
        pending_falloff = current_config.falloff;
        fft_job_pending = true;
        fft_cv.notify_one();
    }

    // 2. Piano Roll scrolling & note generation (Core 0)
    std::fill(std::begin(key_active), std::end(key_active), false);
    float scroll_delta = scroll_speed_px * delta_time;

    for (auto& note : active_notes) {
        note.y += scroll_delta;
        if (note.is_sustaining) {
            note.length += scroll_delta;
        }
    }

    float max_bottom = static_cast<float>(current_area.y + current_area.h + 120);
    active_notes.erase(
        std::remove_if(active_notes.begin(), active_notes.end(),
            [max_bottom](const PianoRollNote& n) {
                return (n.y - n.length) > max_bottom;
            }),
        active_notes.end()
    );

    const float keyboard_height = static_cast<float>(std::clamp(current_area.h / 20, 22, 34));
    const float note_start_y = static_cast<float>(current_area.y) + keyboard_height;
    const bool use_vol_bright = (current_config.volume_visual != VOL_VIS_OFF);

    for (size_t ch_idx = 0; ch_idx < channels.size() && ch_idx < 64; ch_idx++) {
        const auto& ch = channels[ch_idx];
        if (ch.is_muted) {
            if (channel_last_active_key[ch_idx] != -1) {
                for (auto& n : active_notes) {
                    if (n.channel == static_cast<int>(ch_idx) && n.is_sustaining) {
                        n.is_sustaining = false;
                    }
                }
                channel_last_active_key[ch_idx] = -1;
            }
            continue;
        }

        int reg_vol = std::clamp(ch.volume, 0, 15);
        ColorRGBA col = getChannelColor(static_cast<int>(ch_idx), ch.channelType, ch.chip, reg_vol);

        if (ch.active && ch.noteIndex >= 0 && ch.noteIndex < MAX_PIANO_KEYS) {
            int key = ch.noteIndex;
            key_active[key] = true;
            key_colors[key] = col;
            key_colors[key].a = 255;

            if (channel_last_active_key[ch_idx] != key) {
                for (auto& n : active_notes) {
                    if (n.channel == static_cast<int>(ch_idx) && n.is_sustaining) {
                        n.is_sustaining = false;
                    }
                }
                if (active_notes.size() < 1536) {
                    PianoRollNote new_note;
                    new_note.key_index = key;
                    new_note.y = note_start_y;
                    new_note.length = 3.0f;
                    new_note.is_sustaining = true;
                    new_note.channel = static_cast<int>(ch_idx);
                    new_note.last_volume = reg_vol;
                    new_note.color = col;
                    active_notes.push_back(new_note);
                }
                channel_last_active_key[ch_idx] = key;
            } else if (use_vol_bright) {
                bool need_split = false;
                for (auto& n : active_notes) {
                    if (n.channel == static_cast<int>(ch_idx) && n.is_sustaining) {
                        if (n.last_volume != reg_vol) {
                            if (n.length < 3.0f) {
                                n.last_volume = reg_vol;
                                n.color = col;
                            } else {
                                n.is_sustaining = false;
                                need_split = true;
                            }
                        }
                        break;
                    }
                }
                if (need_split && active_notes.size() < 1536) {
                    PianoRollNote new_note;
                    new_note.key_index = key;
                    new_note.y = note_start_y;
                    new_note.length = 2.0f;
                    new_note.is_sustaining = true;
                    new_note.channel = static_cast<int>(ch_idx);
                    new_note.last_volume = reg_vol;
                    new_note.color = col;
                    active_notes.push_back(new_note);
                }
            }
        } else {
            if (channel_last_active_key[ch_idx] != -1) {
                for (auto& n : active_notes) {
                    if (n.channel == static_cast<int>(ch_idx) && n.is_sustaining) {
                        n.is_sustaining = false;
                    }
                }
                channel_last_active_key[ch_idx] = -1;
            }
        }
    }
}

void Visualizer::pushBatchQuad(float x1, float y1, float x2, float y2, SDL_Color col) {
    if (x2 <= x1 || y2 <= y1) return;
    const int base = static_cast<int>(batch_verts.size());
    batch_verts.push_back(SDL_Vertex{{x1, y1}, col, {0.0f, 0.0f}});
    batch_verts.push_back(SDL_Vertex{{x2, y1}, col, {0.0f, 0.0f}});
    batch_verts.push_back(SDL_Vertex{{x2, y2}, col, {0.0f, 0.0f}});
    batch_verts.push_back(SDL_Vertex{{x1, y2}, col, {0.0f, 0.0f}});

    batch_indices.push_back(base + 0);
    batch_indices.push_back(base + 1);
    batch_indices.push_back(base + 2);
    batch_indices.push_back(base + 0);
    batch_indices.push_back(base + 2);
    batch_indices.push_back(base + 3);
}

void Visualizer::pushBatchOutline(float x1, float y1, float x2, float y2, SDL_Color col) {
    if (x2 - x1 < 2.0f || y2 - y1 < 2.0f) return;
    pushBatchQuad(x1, y1, x2, y1 + 1.0f, col);
    pushBatchQuad(x1, y2 - 1.0f, x2, y2, col);
    pushBatchQuad(x1, y1 + 1.0f, x1 + 1.0f, y2 - 1.0f, col);
    pushBatchQuad(x2 - 1.0f, y1 + 1.0f, x2, y2 - 1.0f, col);
}

void Visualizer::flushBatch(SDL_Renderer* renderer) {
    if (batch_verts.empty() || batch_indices.empty()) return;
    SDL_RenderGeometry(renderer, nullptr,
                       batch_verts.data(), static_cast<int>(batch_verts.size()),
                       batch_indices.data(), static_cast<int>(batch_indices.size()));
    batch_verts.clear();
    batch_indices.clear();
}

void Visualizer::render(SDL_Renderer* renderer, const SDL_Rect& render_area) {
    if (!renderer || render_area.w < 16 || render_area.h < 32) return;
    current_area = render_area;

    SDL_RenderSetClipRect(renderer, &render_area);
    // Preserve dstAlpha = 1.0 in Switch NWindow framebuffer across blended draws
    static const SDL_BlendMode opaque_blend = SDL_ComposeCustomBlendMode(
        SDL_BLENDFACTOR_SRC_ALPHA,
        SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
        SDL_BLENDOPERATION_ADD,
        SDL_BLENDFACTOR_ZERO,
        SDL_BLENDFACTOR_ONE,
        SDL_BLENDOPERATION_ADD);
    SDL_SetRenderDrawBlendMode(renderer, opaque_blend);

    SDL_SetRenderDrawColor(renderer, 14, 17, 24, 255);
    SDL_RenderFillRect(renderer, &render_area);

    if (current_mode == VIS_MODE_SPECTRUM) {
        renderSpectrum(renderer, render_area, 255);
    } else if (current_mode == VIS_MODE_PIANOROLL) {
        if (has_note_data) {
            renderPianoRoll(renderer, render_area);
        }
    } else if (current_mode == VIS_MODE_COMBO) {
        renderSpectrum(renderer, render_area, has_note_data ? 95 : 255);
        if (has_note_data) {
            renderPianoRoll(renderer, render_area);
        }
    }

    SDL_SetRenderDrawColor(renderer, 48, 58, 78, 255);
    SDL_RenderDrawRect(renderer, &render_area);
    SDL_RenderSetClipRect(renderer, nullptr);
}

void Visualizer::renderSpectrum(SDL_Renderer* renderer, const SDL_Rect& area, uint8_t alpha) {
    if (area.w <= 0 || area.h <= 0) return;

    const int num_bars = std::clamp(current_config.spectrum_bars, 16, MAX_SPECTRUM_BARS);
    float local_peaks[MAX_SPECTRUM_BARS];
    float local_holds[MAX_SPECTRUM_BARS];
    {
        std::lock_guard<std::mutex> rlk(fft_result_mutex);
        std::copy(render_spectrum_peaks, render_spectrum_peaks + num_bars, local_peaks);
        std::copy(render_peak_holds, render_peak_holds + num_bars, local_holds);
    }

    float bar_margin = (area.w >= 900) ? 3.0f : 2.0f;
    float total_width = static_cast<float>(area.w);
    float bar_width = (total_width - (num_bars + 1) * bar_margin) / static_cast<float>(num_bars);
    if (bar_width < 2.0f) {
        bar_margin = 1.0f;
        bar_width = (total_width - (num_bars + 1) * bar_margin) / static_cast<float>(num_bars);
    }
    const float bw = std::max(1.0f, std::floor(bar_width));
    const float max_bar_height = static_cast<float>(area.h - 20);
    const float base_y = static_cast<float>(area.y + area.h - 6);

    batch_verts.clear();
    batch_indices.clear();

    // Premix against opaque bg (14, 17, 24) when alpha < 255 so dst alpha stays 255
    const uint8_t bg_r = 14, bg_g = 17, bg_b = 24;
    auto makeOpaque = [&](uint8_t cr, uint8_t cg, uint8_t cb, uint8_t a) -> SDL_Color {
        if (a >= 255) return SDL_Color{cr, cg, cb, 255};
        const uint16_t inv = 255 - a;
        return SDL_Color{
            static_cast<uint8_t>((cr * a + bg_r * inv) / 255),
            static_cast<uint8_t>((cg * a + bg_g * inv) / 255),
            static_cast<uint8_t>((cb * a + bg_b * inv) / 255),
            255
        };
    };

    SDL_Color grid_col = makeOpaque(28, 34, 48, static_cast<uint8_t>(alpha / 2));
    for (int g = 1; g <= 4; g++) {
        float gy = std::floor(base_y - max_bar_height * (static_cast<float>(g) * 0.25f));
        pushBatchQuad(static_cast<float>(area.x + 2), gy, static_cast<float>(area.x + area.w - 2), gy + 1.0f, grid_col);
    }

    SDL_Color peak_col = makeOpaque(240, 245, 255, alpha);
    switch (current_config.spectrum_color) {
        case SPEC_COLOR_CYAN_BLUE:
            peak_col = makeOpaque(200, 250, 255, alpha);
            break;
        case SPEC_COLOR_NEON_PINK:
            peak_col = makeOpaque(255, 210, 245, alpha);
            break;
        case SPEC_COLOR_EMERALD_GREEN:
            peak_col = makeOpaque(215, 255, 225, alpha);
            break;
        case SPEC_COLOR_SUNSET_GOLD:
            peak_col = makeOpaque(255, 245, 200, alpha);
            break;
        case SPEC_COLOR_MONO_WHITE:
            peak_col = makeOpaque(95, 220, 255, alpha);
            break;
        case SPEC_COLOR_RAINBOW:
        default:
            peak_col = makeOpaque(240, 245, 255, alpha);
            break;
    }

    for (int b = 0; b < num_bars; b++) {
        float lvl = std::clamp(local_peaks[b], 0.0f, 1.0f);
        float h = std::max(3.0f, lvl * max_bar_height);
        float x1 = static_cast<float>(area.x) + bar_margin + b * (bar_width + bar_margin);
        float y1 = std::max(static_cast<float>(area.y + 4), base_y - h);

        float ratio = static_cast<float>(b) / static_cast<float>(num_bars);
        uint8_t r = 0, g = 0, b_col = 0;
        switch (current_config.spectrum_color) {
            case SPEC_COLOR_CYAN_BLUE: {
                r = static_cast<uint8_t>(std::clamp(25.0f + ratio * 65.0f + lvl * 45.0f, 0.0f, 255.0f));
                g = static_cast<uint8_t>(std::clamp(115.0f + ratio * 125.0f + lvl * 25.0f, 0.0f, 255.0f));
                b_col = static_cast<uint8_t>(std::clamp(235.0f + ratio * 20.0f, 0.0f, 255.0f));
                break;
            }
            case SPEC_COLOR_NEON_PINK: {
                r = static_cast<uint8_t>(std::clamp(155.0f + ratio * 100.0f, 0.0f, 255.0f));
                g = static_cast<uint8_t>(std::clamp(45.0f + (1.0f - std::abs(ratio - 0.6f)) * 55.0f + lvl * 40.0f, 0.0f, 255.0f));
                b_col = static_cast<uint8_t>(std::clamp(255.0f - ratio * 65.0f, 0.0f, 255.0f));
                break;
            }
            case SPEC_COLOR_EMERALD_GREEN: {
                r = static_cast<uint8_t>(std::clamp(20.0f + ratio * 135.0f + lvl * 35.0f, 0.0f, 255.0f));
                g = static_cast<uint8_t>(std::clamp(175.0f + ratio * 80.0f, 0.0f, 255.0f));
                b_col = static_cast<uint8_t>(std::clamp(145.0f - ratio * 60.0f + lvl * 25.0f, 0.0f, 255.0f));
                break;
            }
            case SPEC_COLOR_SUNSET_GOLD: {
                r = 255;
                g = static_cast<uint8_t>(std::clamp(65.0f + ratio * 165.0f + lvl * 20.0f, 0.0f, 255.0f));
                b_col = static_cast<uint8_t>(std::clamp(35.0f + ratio * 45.0f + lvl * 30.0f, 0.0f, 255.0f));
                break;
            }
            case SPEC_COLOR_MONO_WHITE: {
                float lum = std::clamp(155.0f + ratio * 45.0f + lvl * 55.0f, 0.0f, 255.0f);
                r = static_cast<uint8_t>(lum * 0.94f);
                g = static_cast<uint8_t>(lum * 0.97f);
                b_col = static_cast<uint8_t>(lum);
                break;
            }
            case SPEC_COLOR_RAINBOW:
            default: {
                r = static_cast<uint8_t>(std::min(255.0f, ratio * 2.0f * 255.0f));
                g = static_cast<uint8_t>(std::min(255.0f, (1.0f - std::abs(ratio - 0.5f) * 2.0f) * 255.0f + 60.0f));
                b_col = static_cast<uint8_t>(std::max(0.0f, (1.0f - ratio * 1.8f) * 255.0f));
                break;
            }
        }

        pushBatchQuad(x1, y1, x1 + bw, base_y, makeOpaque(r, g, b_col, alpha));

        float ph = local_holds[b] * max_bar_height;
        float py1 = std::max(static_cast<float>(area.y + 4), base_y - ph - 3.0f);
        pushBatchQuad(x1, py1, x1 + bw, py1 + 3.0f, peak_col);
    }

    flushBatch(renderer);
}

void Visualizer::renderPianoRoll(SDL_Renderer* renderer, const SDL_Rect& area) {
    if (area.w <= 0 || area.h <= 0) return;

    static const bool is_black[12] = {
        false, true, false, true, false, false, true, false, true, false, true, false
    };

    int start_midi = 24;
    int num_keys = 72;
    getPianoKeyRange(current_config.piano_octaves, start_midi, num_keys);

    const float key_width = static_cast<float>(area.w) / static_cast<float>(num_keys);
    const int keyboard_height = std::clamp(area.h / 20, 22, 34);
    const float roll_top = static_cast<float>(area.y + keyboard_height);
    const float area_bottom = static_cast<float>(area.y + area.h);

    batch_verts.clear();
    batch_indices.clear();

    // 1. Subtle vertical octave guide lines & horizontal grid lines
    SDL_Color oct_col{34, 42, 58, 170};
    for (int k = 1; k < num_keys; k++) {
        if (((start_midi + k) % 12) == 0) {
            float kx = static_cast<float>(area.x + static_cast<int>(k * key_width));
            pushBatchQuad(kx, roll_top, kx + 1.0f, area_bottom, oct_col);
        }
    }
    SDL_Color hgrid_col{26, 32, 46, 120};
    for (float gy = roll_top + 64.0f; gy < area_bottom; gy += 64.0f) {
        pushBatchQuad(static_cast<float>(area.x), gy, static_cast<float>(area.x + area.w), gy + 1.0f, hgrid_col);
    }

    // 2. Falling note bars + crisp border highlights in one batch
    for (const auto& note : active_notes) {
        int rel_key = note.key_index - start_midi;
        if (rel_key < 0 || rel_key >= num_keys) continue;
        float note_top = note.y - note.length;
        float note_bottom = note.y;
        if (note_bottom >= roll_top && note_top <= area_bottom) {
            float draw_top = std::max(note_top, roll_top);
            float draw_bottom = std::min(note_bottom, area_bottom);
            if (draw_bottom - draw_top >= 2.0f) {
                float x1 = static_cast<float>(area.x + static_cast<int>(rel_key * key_width));
                float x2 = static_cast<float>(area.x + static_cast<int>((rel_key + 1) * key_width));
                if (x2 - x1 > 2.0f) x2 -= 1.0f;
                if (x2 <= x1) x2 = x1 + 2.0f;

                if (note.color.a > 0) {
                    pushBatchQuad(x1, draw_top, x2, draw_bottom, SDL_Color{note.color.r, note.color.g, note.color.b, note.color.a});
                    if (draw_bottom - draw_top >= 4.0f) {
                        uint8_t border_a = static_cast<uint8_t>((static_cast<int>(note.color.a) * 95) / 245);
                        if (border_a > 0) {
                            pushBatchOutline(x1, draw_top, x2, draw_bottom, SDL_Color{255, 255, 255, border_a});
                        }
                    }
                }
            }
        }
    }

    // 3. Keyboard background strip
    pushBatchQuad(static_cast<float>(area.x), static_cast<float>(area.y),
                  static_cast<float>(area.x + area.w), roll_top, SDL_Color{22, 26, 36, 255});

    // 4. White keys
    SDL_Color white_idle{215, 220, 230, 255};
    SDL_Color white_border{55, 62, 78, 255};
    for (int i = 0; i < num_keys; i++) {
        int midi = start_midi + i;
        int note_in_oct = midi % 12;
        if (!is_black[note_in_oct]) {
            float x1 = static_cast<float>(area.x + static_cast<int>(i * key_width));
            float x2 = static_cast<float>(area.x + static_cast<int>((i + 1) * key_width));
            if (x2 - x1 > 2.0f) x2 -= 1.0f;
            if (x2 <= x1) x2 = x1 + 1.0f;

            SDL_Color kcol = (midi >= 0 && midi < MAX_PIANO_KEYS && key_active[midi]) ? key_colors[midi].toSDL() : white_idle;
            pushBatchQuad(x1, static_cast<float>(area.y), x2, roll_top, kcol);
            pushBatchOutline(x1, static_cast<float>(area.y), x2, roll_top, white_border);
        }
    }

    // 5. Black keys
    const float black_bottom = static_cast<float>(area.y + (keyboard_height * 2) / 3);
    SDL_Color black_idle{28, 32, 42, 255};
    SDL_Color black_border{75, 84, 104, 255};
    for (int i = 0; i < num_keys; i++) {
        int midi = start_midi + i;
        int note_in_oct = midi % 12;
        if (is_black[note_in_oct]) {
            float x1 = static_cast<float>(area.x + static_cast<int>(i * key_width));
            float x2 = static_cast<float>(area.x + static_cast<int>((i + 1) * key_width));
            if (x2 <= x1) x2 = x1 + 1.0f;

            SDL_Color kcol = (midi >= 0 && midi < MAX_PIANO_KEYS && key_active[midi]) ? key_colors[midi].toSDL() : black_idle;
            pushBatchQuad(x1, static_cast<float>(area.y), x2, black_bottom, kcol);
            pushBatchOutline(x1, static_cast<float>(area.y), x2, black_bottom, black_border);
        }
    }

    // 6. Keyboard bottom separator line
    pushBatchQuad(static_cast<float>(area.x), roll_top,
                  static_cast<float>(area.x + area.w), roll_top + 1.0f, SDL_Color{70, 82, 108, 255});

    flushBatch(renderer);
}
