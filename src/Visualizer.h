#ifndef VISUALIZER_H
#define VISUALIZER_H

#include "Common.h"
#include <SDL.h>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct PianoRollNote {
    int key_index = 0;      // 0 .. NUM_PIANO_KEYS-1
    float y = 0.0f;         // Bottom edge Y coordinate
    float length = 0.0f;    // Note bar length in px
    bool is_sustaining = false;
    int channel = 0;
    int last_volume = 15;
    ColorRGBA color;
};

class Visualizer {
public:
    Visualizer();
    ~Visualizer();

    bool init(int width, int height);
    void shutdown();

    void update(float delta_time,
                const std::vector<float>& audio_samples,
                int sample_rate,
                const std::vector<ChannelInfo>& channels);
    void render(SDL_Renderer* renderer, const SDL_Rect& render_area);

    void setMode(VisualizerMode mode) { current_mode = mode; current_config.vis_mode = mode; }
    VisualizerMode getMode() const { return current_mode; }
    void toggleMode();
    const char* getModeName() const;

    void applyConfig(const VisualConfig& config);
    const VisualConfig& getConfig() const { return current_config; }

    void setSpeed(RollSpeed speed);
    void setSpeedPx(float px);
    float getSpeedPx() const { return current_config.note_speed_px; }
    void setColorTheme(ColorTheme theme);
    const char* getThemeName() const;
    void setSpectrumColorMode(SpectrumColorMode mode);
    SpectrumColorMode getSpectrumColorMode() const { return current_config.spectrum_color; }
    const char* getSpectrumColorName(bool jp = false) const;
    void setSpectrumBars(int bars);
    void setFalloffSpeed(FalloffSpeed falloff);
    void setVolumeVisualMode(VolumeVisualMode mode);
    VolumeVisualMode getVolumeVisualMode() const { return current_config.volume_visual; }
    const char* getVolumeVisualName(bool jp = false) const;
    void setVolumeEffectDepth(VolumeEffectDepth depth);
    VolumeEffectDepth getVolumeEffectDepth() const { return current_config.volume_depth; }
    const char* getVolumeEffectDepthName(bool jp = false) const;
    void setVolumeMaxRange(VolumeMaxRange range);
    VolumeMaxRange getVolumeMaxRange() const { return current_config.volume_max_range; }
    const char* getVolumeMaxRangeName(bool jp = false) const;
    void setPianoOctaveMode(PianoOctaveMode mode);
    PianoOctaveMode getPianoOctaveMode() const { return current_config.piano_octaves; }
    const char* getPianoOctaveName() const;
    void setShowDebugOverlay(bool show) { current_config.show_debug_overlay = show; }
    void setHasNoteData(bool has_notes) { has_note_data = has_notes; }
    bool hasNoteData() const { return has_note_data; }

    void resetPianoRoll();

    ColorRGBA getChannelColor(int channelIndex, int channelType, const std::string& chip_name, int volume = 15) const;

private:
    void fftWorkerLoop();
    void computeFloatFFT(const std::vector<float>& samples);
    void rebuildBinLookup(int num_bars, int sample_rate);
    void renderSpectrum(SDL_Renderer* renderer, const SDL_Rect& area, uint8_t alpha = 255);
    void renderPianoRoll(SDL_Renderer* renderer, const SDL_Rect& area);

    void pushBatchQuad(float x1, float y1, float x2, float y2, SDL_Color col);
    void pushBatchOutline(float x1, float y1, float x2, float y2, SDL_Color col);
    void flushBatch(SDL_Renderer* renderer);

    VisualizerMode current_mode = VIS_MODE_COMBO;
    VisualConfig current_config;
    int view_width = SWITCH_HANDHELD_WIDTH;
    int view_height = SWITCH_HANDHELD_HEIGHT;

    // 2048-point Float Radix-2 FFT tables & scratch buffers (Core 2 worker owned)
    float window_float[FFT_SIZE] = {};
    uint16_t bitrev[FFT_SIZE] = {};
    float twiddle_cos[FFT_SIZE / 2] = {};
    float twiddle_sin[FFT_SIZE / 2] = {};
    float fft_re[FFT_SIZE] = {};
    float fft_im[FFT_SIZE] = {};

    // Cached logarithmic FFT bin ranges
    int cached_bin_bars = 0;
    int cached_bin_sr = 0;
    int bin_starts[MAX_SPECTRUM_BARS] = {};
    int bin_ends[MAX_SPECTRUM_BARS] = {};

    // Worker-side & render-side spectrum states
    float spectrum_peaks[MAX_SPECTRUM_BARS] = {};
    float peak_holds[MAX_SPECTRUM_BARS] = {};
    int peak_hold_ticks[MAX_SPECTRUM_BARS] = {};
    float render_spectrum_peaks[MAX_SPECTRUM_BARS] = {};
    float render_peak_holds[MAX_SPECTRUM_BARS] = {};

    // Core 2 FFT worker synchronization
    std::thread fft_thread;
    std::atomic<bool> fft_running{false};
    std::mutex fft_mutex;
    std::condition_variable fft_cv;
    std::vector<float> pending_samples;
    std::vector<float> worker_samples;
    int pending_sample_rate = DEFAULT_SAMPLE_RATE;
    float pending_dt = 0.016f;
    int pending_num_bars = 48;
    FalloffSpeed pending_falloff = FALLOFF_NORMAL;
    bool fft_job_pending = false;
    bool fft_reset_requested = false;
    std::mutex fft_result_mutex;

    // Piano roll state (Core 0)
    std::vector<PianoRollNote> active_notes;
    float scroll_speed_px = 260.0f;
    bool has_note_data = true;
    bool key_active[MAX_PIANO_KEYS] = {};
    ColorRGBA key_colors[MAX_PIANO_KEYS];
    int channel_last_active_key[64] = {};
    SDL_Rect current_area = {486, 104, 794, 540};

    // Reusable GPU geometry batch buffers (zero per-frame heap allocations)
    std::vector<SDL_Vertex> batch_verts;
    std::vector<int> batch_indices;
};

#endif // VISUALIZER_H
