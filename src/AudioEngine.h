#ifndef AUDIO_ENGINE_H
#define AUDIO_ENGINE_H

#include "Common.h"
#include <SDL.h>
#include <mpg123.h>
#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class Music_Emu;
class Nsf_Emu;
struct vgm_player;
typedef struct vgm_player vgm_player_t;

struct Mp3MemReader {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t pos = 0;
};

struct TrackInstance {
    Music_Emu* emu = nullptr;
    Nsf_Emu* nsf = nullptr;
    vgm_player_t* vgm = nullptr;
    mpg123_handle* mp3 = nullptr;
    Mp3MemReader mp3_mem;
    long mp3_native_rate = 44100;
    off_t mp3_total_frames = 0;
    off_t mp3_last_good_frame = 0;
    double mp3_duration_sec = 0.0;
    double mp3_current_sec = 0.0;
    bool mp3_stream_eof = false;
    bool mp3_ended = false;
    std::vector<int16_t> mp3_resamp_buf;
    size_t mp3_resamp_read_idx = 0;
    double mp3_resamp_frac = 0.0;
    std::string mp3_title;
    std::string mp3_artist;
    std::string mp3_album;
    uint8_t* raw_buffer = nullptr; // 64-byte aligned resident memory for VGM/GME/MP3
    size_t raw_size = 0;
    std::string filepath;
    std::string system_name;
    bool active = false;
};

class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    bool init(const AudioConfig& config = AudioConfig());
    void shutdown();

    // File & track control
    bool loadFile(const std::string& filepath);
    void play();
    void pause();
    void togglePause();
    void stop();
    void stopAndUnload();

    void nextTrack();
    void prevTrack();
    void setTrack(int track_no);

    void seek(int seconds);
    void skipSeconds(int delta_seconds);
    bool isTrackEnded();

    // Master & Dual-Part volumes (float mixing: 0.0f .. 1.5f)
    void setMasterVolume(float vol);
    float getMasterVolume() const { return master_volume.load(); }

    void setMainPartVolume(float vol);
    float getMainPartVolume() const { return main_part_volume.load(); }

    void setSubPartVolume(float vol);
    float getSubPartVolume() const { return sub_part_volume.load(); }

    // Configuration
    void setRegion(RegionSetting reg);
    RegionSetting getRegion() const { return current_config.region; }
    void setAutoNextOnEnd(bool enable);
    bool getAutoNextOnEnd() const { return current_config.auto_next_on_end; }
    void setLoopTimeout(int sec);
    int getLoopTimeout() const { return current_config.loop_timeout_sec; }
    void setDualEnabled(bool enable);
    bool isDualEnabled() const { return dual_enabled.load(); }
    void setRStickVolumeEnabled(bool enable) { current_config.rstick_volume_enabled = enable; }
    bool isRStickVolumeEnabled() const { return current_config.rstick_volume_enabled; }
    void applyConfig(const AudioConfig& cfg);
    const AudioConfig& getConfig() const { return current_config; }

    // Channel mixer
    int getNumChannels() const;
    void setChannelVolume(int index, float vol);
    void toggleChannelMute(int index);

    // Thread-safe snapshots for UI & visualizer (latency-compensated)
    TrackInfo getTrackInfo();
    std::vector<ChannelInfo> getChannelInfos();
    void getChannelInfos(std::vector<ChannelInfo>& out_channels);
    void getRecentAudioSamples(std::vector<float>& out_samples, size_t count);

    bool isPlaying() const { return is_playing.load(); }
    bool isPaused() const { return is_paused.load(); }
    bool hasSecondaryTrack() const { return has_secondary.load(); }
    int getCurrentTrackIndex() const { return current_track_index; }
    int getTotalTrackCount() const { return total_track_count; }
    const std::string& getLoadedFilePath() const { return current_loaded_path; }
    float getAudioCpuPercent() const { return audio_cpu_percent.load(); }

private:
    bool openAudioDevice();
    void closeAudioDevice();
    Uint32 getQueuedAudioBytes() const;
    void clearQueuedAudio();
    void audioThreadLoop();

    void updateChannelInfos();
    void applyRegionTempo();
    void detectDualTrack(const std::string& main_path, std::string& out_secondary_path);
    std::string detectChips(TrackInstance& inst);
    bool loadVgmFile(const std::string& path, TrackInstance& inst, uint8_t ymz_base_id);
    bool loadMp3File(const std::string& path, TrackInstance& inst);
    void renderMp3Frames(TrackInstance& inst, int16_t* dst, int frames);
    bool loadRawFileAligned(const std::string& path, TrackInstance& inst);
    void cleanupTrackInstance(TrackInstance& inst);

    AudioConfig current_config;
    std::atomic<bool> dual_enabled{true};
    bool mp3_lib_inited = false;

    std::atomic<SDL_AudioDeviceID> audio_device{0};
    mutable std::mutex audio_device_mutex;

    std::thread audio_thread;
    std::atomic<bool> thread_running{false};
    std::recursive_mutex engine_mutex;

    // Ping-pong & mix buffers (64-byte aligned)
    int16_t* mix_buffer_main = nullptr;
    int16_t* mix_buffer_sub = nullptr;
    int16_t* mixed_out_buffer = nullptr;

    // Latency-compensated visualizer history (3s mono float ring buffer)
    std::vector<float> sample_history;
    size_t sample_history_pos = 0;
    mutable std::mutex sample_history_mutex;

    struct TimedChannelSnapshot {
        double time_sec = 0.0;
        std::vector<ChannelInfo> channels;
    };
    std::deque<TimedChannelSnapshot> channel_history;
    std::atomic<double> accum_decoded_time{0.0};

    // Track instances (Ver 1.0 standard: Dual synchronous playback)
    TrackInstance main_instance;
    TrackInstance secondary_instance;
    std::atomic<bool> has_secondary{false};
    int main_channel_count = 0;

    // Channel info cache
    std::vector<ChannelInfo> cached_channels;
    mutable std::mutex channel_lock;
    int hold_ticks[64] = {};
    int last_notes[64] = {};

    // Playback state
    std::atomic<bool> is_playing{false};
    std::atomic<bool> is_paused{false};
    std::atomic<float> master_volume{0.8f};
    std::atomic<float> main_part_volume{1.0f};
    std::atomic<float> sub_part_volume{1.0f};
    std::atomic<float> audio_cpu_percent{0.0f};
    int current_track_index = 0;
    int total_track_count = 0;
    std::string current_loaded_path;
    TrackInfo current_track_info;
};

#endif // AUDIO_ENGINE_H
