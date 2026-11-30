#include "AudioEngine.h"
#include "vgm/vgm_player.h"
extern "C" {
#include "vgm/miniz.h"
}

#ifdef __SWITCH__
#include <switch.h>
#endif

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>

#include "gme.h"
#include "Music_Emu.h"
#include "Nsf_Emu.h"
#include "Nes_Apu.h"
#include "Nes_Oscs.h"
#include "Nes_Vrc6_Apu.h"
#include "Nes_Mmc5_Apu.h"
#include "Nes_Namco_Apu.h"
#include "Nes_Fds_Apu.h"
#include "Nes_Fme7_Apu.h"
#include "Nes_Vrc7_Apu.h"

namespace {

std::string sanitizeString(const std::string& input) {
    std::string result;
    result.reserve(input.size());
    for (unsigned char c : input) {
        if (c >= 0x20 && c <= 0x7E) result += static_cast<char>(c);
        else if (c >= 0x80) result += static_cast<char>(c);
        else if (c == ' ' || c == '\t') result += static_cast<char>(c);
    }
    return result;
}

bool hasExtension(const std::string& path, const std::string& ext) {
    if (path.length() < ext.length()) return false;
    std::string sub = path.substr(path.length() - ext.length());
    for (char& ch : sub) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return sub == ext;
}

bool isSupportedMusicFileName(const std::string& name) {
    return hasExtension(name, ".vgm")  || hasExtension(name, ".vgz") ||
           hasExtension(name, ".nsf")  || hasExtension(name, ".nsfe") ||
           hasExtension(name, ".mp3");
}

std::string extractFilename(const std::string& path) {
    size_t pos = path.find_last_of("/\\");
    return (pos == std::string::npos) ? path : path.substr(pos + 1);
}

std::string extractDirectory(const std::string& path) {
    size_t pos = path.find_last_of("/\\");
    return (pos == std::string::npos) ? "." : path.substr(0, pos);
}

std::string extractStem(const std::string& path) {
    std::string name = extractFilename(path);
    size_t dot = name.find_last_of('.');
    return (dot == std::string::npos) ? name : name.substr(0, dot);
}

std::string stripChipPartPrefix(const std::string& chip) {
    if (chip.size() >= 4 && chip[0] == '[' &&
        (chip[1] == '1' || chip[1] == '2') &&
        chip[2] == ']' && chip[3] == ' ') {
        return chip.substr(4);
    }
    return chip;
}

mpg123_ssize_t mp3MemRead(void* handle, void* dst, size_t count) {
    Mp3MemReader* r = static_cast<Mp3MemReader*>(handle);
    if (!r || !r->data || r->pos >= r->size) return 0;
    const size_t avail = r->size - r->pos;
    const size_t n = std::min(count, avail);
    std::memcpy(dst, r->data + r->pos, n);
    r->pos += n;
    return static_cast<mpg123_ssize_t>(n);
}

off_t mp3MemSeek(void* handle, off_t offset, int whence) {
    Mp3MemReader* r = static_cast<Mp3MemReader*>(handle);
    if (!r || !r->data) return -1;
    int64_t next = 0;
    if (whence == SEEK_SET) {
        next = static_cast<int64_t>(offset);
    } else if (whence == SEEK_CUR) {
        next = static_cast<int64_t>(r->pos) + static_cast<int64_t>(offset);
    } else if (whence == SEEK_END) {
        next = static_cast<int64_t>(r->size) + static_cast<int64_t>(offset);
    } else {
        return -1;
    }
    if (next < 0) return -1;
    if (next > static_cast<int64_t>(r->size)) {
        next = static_cast<int64_t>(r->size);
    }
    r->pos = static_cast<size_t>(next);
    return static_cast<off_t>(r->pos);
}

void resetMp3Resampler(TrackInstance& inst) {
    inst.mp3_resamp_buf.clear();
    inst.mp3_resamp_read_idx = 0;
    inst.mp3_resamp_frac = 0.0;
}

bool openMp3HandleFromMemory(TrackInstance& inst, bool parse_id3, bool reset_resampler = true) {
    if (!inst.raw_buffer || inst.raw_size == 0) return false;

    if (inst.mp3) {
        mpg123_close(inst.mp3);
        mpg123_delete(inst.mp3);
        inst.mp3 = nullptr;
    }

    inst.mp3_mem.data = inst.raw_buffer;
    inst.mp3_mem.size = inst.raw_size;
    inst.mp3_mem.pos = 0;

    int err = MPG123_OK;
    mpg123_handle* mh = mpg123_new(nullptr, &err);
    if (!mh) return false;

    // Decode at native MP3 sample rate in stereo S16 with exact in-RAM frame seeking (no MPG123_FORCE_RATE / MPG123_FUZZY).
    mpg123_param(mh, MPG123_ADD_FLAGS, MPG123_FORCE_STEREO | MPG123_QUIET, 0.0);
    if (mpg123_replace_reader_handle(mh, mp3MemRead, mp3MemSeek, nullptr) != MPG123_OK ||
        mpg123_open_handle(mh, &inst.mp3_mem) != MPG123_OK) {
        mpg123_close(mh);
        mpg123_delete(mh);
        return false;
    }

    long mp3_rate = 0;
    int mp3_channels = 0;
    int mp3_encoding = 0;
    if (mpg123_getformat(mh, &mp3_rate, &mp3_channels, &mp3_encoding) != MPG123_OK || mp3_rate <= 0) {
        mpg123_close(mh);
        mpg123_delete(mh);
        return false;
    }

    mpg123_format_none(mh);
    mpg123_format(mh, mp3_rate, MPG123_STEREO, MPG123_ENC_SIGNED_16);
    mpg123_scan(mh);

    off_t total_frames = mpg123_length(mh);
    inst.mp3_native_rate = mp3_rate;
    inst.mp3_total_frames = (total_frames > 0) ? total_frames : 0;
    inst.mp3_duration_sec = (inst.mp3_total_frames > 0 && mp3_rate > 0)
        ? static_cast<double>(inst.mp3_total_frames) / static_cast<double>(mp3_rate)
        : 0.0;

    if (parse_id3) {
        auto trimId3Fixed = [](const char* s, size_t max_len) -> std::string {
            size_t len = 0;
            while (len < max_len && s[len] != '\0') ++len;
            while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\0')) --len;
            return sanitizeString(std::string(s, len));
        };

        mpg123_id3v1* v1 = nullptr;
        mpg123_id3v2* v2 = nullptr;
        if (mpg123_id3(mh, &v1, &v2) == MPG123_OK) {
            if (v2) {
                if (v2->title && v2->title->p && v2->title->fill > 0) {
                    inst.mp3_title = sanitizeString(std::string(v2->title->p));
                }
                if (v2->artist && v2->artist->p && v2->artist->fill > 0) {
                    inst.mp3_artist = sanitizeString(std::string(v2->artist->p));
                }
                if (v2->album && v2->album->p && v2->album->fill > 0) {
                    inst.mp3_album = sanitizeString(std::string(v2->album->p));
                }
            }
            if (v1) {
                if (inst.mp3_title.empty()) inst.mp3_title = trimId3Fixed(v1->title, sizeof(v1->title));
                if (inst.mp3_artist.empty()) inst.mp3_artist = trimId3Fixed(v1->artist, sizeof(v1->artist));
                if (inst.mp3_album.empty()) inst.mp3_album = trimId3Fixed(v1->album, sizeof(v1->album));
            }
        }
    }

    mpg123_seek(mh, 0, SEEK_SET);
    inst.mp3 = mh;
    inst.mp3_last_good_frame = 0;
    inst.mp3_current_sec = 0.0;
    inst.mp3_stream_eof = false;
    inst.mp3_ended = false;
    if (reset_resampler) resetMp3Resampler(inst);
    return true;
}

bool seekMp3Instance(TrackInstance& inst, int target_sec) {
    if (!inst.mp3 || inst.mp3_native_rate <= 0) return false;
    int clamped_sec = std::max(0, target_sec);
    off_t target_frame = static_cast<off_t>(clamped_sec) * static_cast<off_t>(inst.mp3_native_rate);
    if (inst.mp3_total_frames > inst.mp3_native_rate) {
        off_t max_frame = inst.mp3_total_frames - (inst.mp3_native_rate / 2);
        if (target_frame > max_frame) target_frame = max_frame;
    } else if (inst.mp3_total_frames > 0 && target_frame >= inst.mp3_total_frames) {
        target_frame = std::max<off_t>(0, inst.mp3_total_frames - 1);
    }
    if (target_frame < 0) target_frame = 0;

    off_t actual = mpg123_seek(inst.mp3, target_frame, SEEK_SET);
    if (actual < 0 && openMp3HandleFromMemory(inst, false)) {
        actual = mpg123_seek(inst.mp3, target_frame, SEEK_SET);
        if (actual < 0) {
            actual = mpg123_seek(inst.mp3, 0, SEEK_SET);
        }
    }

    resetMp3Resampler(inst);
    if (actual >= 0) {
        inst.mp3_last_good_frame = actual;
        inst.mp3_current_sec = static_cast<double>(actual) / static_cast<double>(inst.mp3_native_rate);
    } else {
        inst.mp3_last_good_frame = 0;
        inst.mp3_current_sec = 0.0;
    }
    inst.mp3_stream_eof = false;
    inst.mp3_ended = false;
    return actual >= 0;
}

size_t decodeNativeMp3Frames(TrackInstance& inst, int16_t* out, size_t want_frames) {
    if (!inst.mp3 || inst.mp3_stream_eof || want_frames == 0) return 0;

    const size_t bytes_wanted = want_frames * AUDIO_CHANNELS * sizeof(int16_t);
    size_t total_got = 0;
    int zero_reads = 0;
    int err_retries = 0;
    bool recovered = false;
    unsigned char* out_bytes = reinterpret_cast<unsigned char*>(out);

    while (total_got < bytes_wanted) {
        size_t chunk_done = 0;
        int rc = mpg123_read(inst.mp3, out_bytes + total_got, bytes_wanted - total_got, &chunk_done);
        total_got += chunk_done;
        if (rc == MPG123_DONE) {
            inst.mp3_stream_eof = true;
            break;
        }
        if (rc == MPG123_NEW_FORMAT) {
            long r = 0;
            int c = 0, e = 0;
            if (mpg123_getformat(inst.mp3, &r, &c, &e) == MPG123_OK && r > 0) {
                inst.mp3_native_rate = r;
            }
            continue;
        }
        if (rc != MPG123_OK) {
            ++err_retries;
            if (!recovered && (chunk_done == 0 || err_retries >= 2)) {
                recovered = true;
                off_t resume_frame = inst.mp3_last_good_frame +
                    static_cast<off_t>(total_got / (AUDIO_CHANNELS * sizeof(int16_t)));
                if (openMp3HandleFromMemory(inst, false, false)) {
                    if (inst.mp3_total_frames > 0 && resume_frame >= inst.mp3_total_frames) {
                        inst.mp3_stream_eof = true;
                        break;
                    }
                    mpg123_seek(inst.mp3, resume_frame, SEEK_SET);
                    inst.mp3_last_good_frame = resume_frame -
                        static_cast<off_t>(total_got / (AUDIO_CHANNELS * sizeof(int16_t)));
                    err_retries = 0;
                    continue;
                }
            }
            if (chunk_done == 0 && err_retries >= 4) {
                break;
            }
            continue;
        }
        if (chunk_done == 0) {
            if (++zero_reads >= 4) break;
        } else {
            zero_reads = 0;
        }
    }

    const size_t frames_got = total_got / (AUDIO_CHANNELS * sizeof(int16_t));
    inst.mp3_last_good_frame += static_cast<off_t>(frames_got);
    return frames_got;
}

void assignNoteFromFreq(ChannelInfo& ch, float freq, float min_freq = 20.0f, float max_freq = 8000.0f) {
    if (freq < min_freq || freq > max_freq) return;
    float midi_note = 12.0f * std::log2(freq / 440.0f) + 69.0f;
    int key = static_cast<int>(std::round(midi_note));
    if (key >= 21 && key <= 108) {
        ch.active = true;
        ch.noteIndex = key;
        ch.freq = freq;
    }
}

void extractNsfChannels(Nsf_Emu* nsf, std::vector<ChannelInfo>& channels, const std::string& chip_prefix) {
    if (!nsf) return;
    auto prefChip = [&](const std::string& name) -> std::string {
        return chip_prefix.empty() ? name : (chip_prefix + name);
    };

    // 1. 2A03 (Pulse1, Pulse2, Triangle, Noise, DPCM = 5ch)
    Nes_Apu* apu = nsf->apu_();
    if (apu) {
        for (int s = 0; s < 2; s++) {
            ChannelInfo ch;
            auto& osc = (s == 0) ? apu->get_square1() : apu->get_square2();
            int period = osc.period();
            int vol = osc.volume();
            ch.channelType = s;
            ch.name = (s == 0) ? "Pulse 1" : "Pulse 2";
            ch.chip = prefChip("2A03");
            ch.volume = vol;
            if (vol > 0 && period > 8) {
                float freq = 1789773.0f / (16.0f * static_cast<float>(period + 1));
                assignNoteFromFreq(ch, freq, 20.0f, 6000.0f);
            }
            channels.push_back(ch);
        }

        // Triangle
        {
            ChannelInfo ch;
            auto& osc = apu->get_triangle();
            int period = osc.period();
            ch.channelType = 2;
            ch.name = "Triangle";
            ch.chip = prefChip("2A03");
            ch.volume = (period > 8) ? 15 : 0;
            if (period > 8) {
                float freq = 1789773.0f / (32.0f * static_cast<float>(period + 1));
                assignNoteFromFreq(ch, freq, 20.0f, 4000.0f);
            }
            channels.push_back(ch);
        }

        // Noise
        {
            ChannelInfo ch;
            auto& osc = apu->get_noise();
            int period = osc.period();
            int vol = osc.volume();
            ch.channelType = 3;
            ch.name = "Noise";
            ch.chip = prefChip("2A03");
            ch.volume = vol;
            if (vol > 0) {
                ch.active = true;
                ch.noteIndex = 29 + (period & 0x0F) * 2;
                ch.freq = 440.0f;
            }
            channels.push_back(ch);
        }

        // DPCM
        {
            ChannelInfo ch;
            auto& dmc = apu->get_dmc();
            ch.channelType = 4;
            ch.name = "DPCM";
            ch.chip = prefChip("2A03");
            ch.volume = dmc.dac > 0 ? (dmc.dac / 8) : 0;
            if (dmc.dac > 0 && !dmc.silence) {
                ch.active = true;
                ch.noteIndex = 36;
                ch.freq = 200.0f;
            }
            channels.push_back(ch);
        }
    }

    // 2. VRC6
    Nes_Vrc6_Apu* vrc6 = nsf->vrc6_();
    if (vrc6) {
        vrc6_apu_state_t state;
        vrc6->save_state(&state);
        static const char* vrc6_names[3] = {"VRC6 Pulse1", "VRC6 Pulse2", "VRC6 Saw"};
        for (int i = 0; i < 3; i++) {
            ChannelInfo ch;
            ch.channelType = i;
            ch.name = vrc6_names[i];
            ch.chip = prefChip("VRC6");
            int raw_vol = (i < 2) ? (state.regs[i][0] & 0x0F) : (state.regs[i][0] & 0x3F);
            int period = (state.regs[i][2] & 0x0F) * 256 + state.regs[i][1] + 1;
            bool enabled = (state.regs[i][2] & 0x80) != 0;
            ch.volume = (i < 2) ? raw_vol : (raw_vol / 4);
            if (enabled && raw_vol > 0 && period > 8) {
                float divisor = (i < 2) ? 16.0f : 14.0f;
                float freq = 1789773.0f / (divisor * static_cast<float>(period));
                assignNoteFromFreq(ch, freq, 20.0f, 6000.0f);
            }
            channels.push_back(ch);
        }
    }

    // 3. VRC7
    Nes_Vrc7_Apu* vrc7 = nsf->vrc7_();
    if (vrc7) {
        vrc7_snapshot_t snap{};
        vrc7->save_snapshot(&snap);
        for (int i = 0; i < 6; i++) {
            ChannelInfo ch;
            ch.channelType = i;
            ch.name = "VRC7 FM" + std::to_string(i + 1);
            ch.chip = prefChip("VRC7");
            int fnum = snap.regs[i][0] | ((snap.regs[i][1] & 0x01) << 8);
            int block = (snap.regs[i][1] >> 1) & 0x07;
            bool key_on = (snap.regs[i][1] & 0x10) != 0;
            int att = snap.regs[i][2] & 0x0F;
            int vol = 15 - att;
            ch.volume = vol;
            if (key_on && vol > 0 && fnum > 0) {
                float freq = static_cast<float>(
                    (3579545.0 / 72.0) * static_cast<double>(fnum) /
                    static_cast<double>(1u << (19 - block)));
                assignNoteFromFreq(ch, freq, 20.0f, 8000.0f);
            }
            channels.push_back(ch);
        }
    }

    // 4. FDS
    Nes_Fds_Apu* fds = nsf->fds_();
    if (fds) {
        ChannelInfo ch;
        ch.channelType = 0;
        ch.name = "FDS Wave";
        ch.chip = prefChip("FDS");
        int wave_freq = ((fds->get_reg(0x4083) & 0x0F) << 8) | fds->get_reg(0x4082);
        bool halt = ((fds->get_reg(0x4089) | fds->get_reg(0x4083)) & 0x80) != 0;
        int mvol_idx = fds->get_reg(0x4089) & 0x03;
        static const float mvol_scale[4] = {1.0f, 0.67f, 0.50f, 0.40f};
        int env = fds->get_env_gain();
        if (env > 32) env = 32;
        int vol = static_cast<int>(std::round((static_cast<float>(env) / 32.0f) * mvol_scale[mvol_idx] * 15.0f));
        ch.volume = vol;
        if (!halt && wave_freq > 0 && vol > 0) {
            float freq = (1789772.727f * static_cast<float>(wave_freq)) / (65536.0f * 64.0f);
            assignNoteFromFreq(ch, freq, 15.0f, 8000.0f);
        }
        channels.push_back(ch);
    }

    // 5. MMC5
    Nes_Mmc5_Apu* mmc5 = nsf->mmc5_();
    if (mmc5) {
        for (int s = 0; s < 2; s++) {
            ChannelInfo ch;
            auto& osc = (s == 0) ? mmc5->get_square1() : mmc5->get_square2();
            int period = osc.period();
            int vol = osc.volume();
            ch.channelType = s;
            ch.name = (s == 0) ? "MMC5 Square1" : "MMC5 Square2";
            ch.chip = prefChip("MMC5");
            ch.volume = vol;
            if (vol > 0 && period > 8) {
                float freq = 1789773.0f / (16.0f * static_cast<float>(period + 1));
                assignNoteFromFreq(ch, freq, 20.0f, 6000.0f);
            }
            channels.push_back(ch);
        }
    }

    // 6. Sunsoft 5B
    Nes_Fme7_Apu* fme7 = nsf->fme7_();
    if (fme7) {
        fme7_apu_state_t state;
        fme7->save_state(&state);
        static const char* names[3] = {"5B ToneA", "5B ToneB", "5B ToneC"};
        for (int i = 0; i < 3; i++) {
            ChannelInfo ch;
            ch.channelType = i;
            ch.name = names[i];
            ch.chip = prefChip("Sunsoft 5B");
            int period = state.regs[i * 2] | ((state.regs[i * 2 + 1] & 0x0F) << 8);
            int vol = state.regs[8 + i] & 0x0F;
            bool env_mode = (state.regs[8 + i] & 0x10) != 0;
            bool enabled = ((state.regs[7] >> i) & 1) == 0 && !env_mode;
            ch.volume = vol;
            if (enabled && vol > 0 && period > 4) {
                float freq = 1789773.0f / (32.0f * static_cast<float>(period));
                assignNoteFromFreq(ch, freq, 20.0f, 6000.0f);
            }
            channels.push_back(ch);
        }
    }

    // 7. Namco 163
    Nes_Namco_Apu* namco = nsf->namco_();
    if (namco) {
        int active_oscs = ((namco->get_reg(0x7F) >> 4) & 7) + 1;
        for (int slot = 0; slot < 8; slot++) {
            ChannelInfo ch;
            ch.channelType = slot;
            ch.name = "N163 Wave" + std::to_string(slot + 1);
            ch.chip = prefChip("N163");
            if (slot < active_oscs) {
                int osc_idx = 7 - slot;
                int base = osc_idx * 8 + 0x40;
                uint8_t r0 = namco->get_reg(base + 0);
                uint8_t r2 = namco->get_reg(base + 2);
                uint8_t r4 = namco->get_reg(base + 4);
                uint8_t r7 = namco->get_reg(base + 7);
                int wave_size = 256 - (r4 & 0xFC);
                int vol = r7 & 0x0F;
                uint32_t raw_freq = static_cast<uint32_t>((r4 & 3) * 0x10000 + r2 * 0x100 + r0);
                ch.volume = vol;
                if (vol > 0 && wave_size > 0 && raw_freq >= static_cast<uint32_t>(8 * active_oscs)) {
                    float freq = (1789772.727f * static_cast<float>(raw_freq)) /
                                 (983040.0f * static_cast<float>(active_oscs) * static_cast<float>(wave_size));
                    assignNoteFromFreq(ch, freq, 15.0f, 8000.0f);
                }
            }
            channels.push_back(ch);
        }
    }
}

bool loadEmuInstance(const std::string& path,
                     TrackInstance& inst,
                     int sample_rate,
                     bool ignore_silence,
                     std::function<bool(const std::string&, TrackInstance&)> load_raw_fn) {
    if (!load_raw_fn(path, inst)) return false;

    if (hasExtension(path, ".nsf")) {
        Nsf_Emu* nsf = new Nsf_Emu();
        nsf->set_sample_rate(sample_rate);
        if (nsf->load_mem(inst.raw_buffer, static_cast<long>(inst.raw_size))) {
            delete nsf;
            return false;
        }
        nsf->ignore_silence(ignore_silence);
        inst.emu = nsf;
        inst.nsf = nsf;
        return true;
    }

    Music_Emu* emu = nullptr;
    if (gme_open_data(inst.raw_buffer, static_cast<long>(inst.raw_size), &emu, sample_rate) || !emu) {
        return false;
    }
    emu->ignore_silence(ignore_silence);
    emu->mute_voices(0);
    inst.emu = emu;
    inst.nsf = nullptr;
    return true;
}

} // namespace

// ============================================================================
// AudioEngine
// ============================================================================

AudioEngine::AudioEngine() {
    const size_t buf_bytes = AUDIO_FRAME_SAMPLES * AUDIO_CHANNELS * sizeof(int16_t);
    mix_buffer_main = static_cast<int16_t*>(aligned_malloc64(buf_bytes));
    mix_buffer_sub = static_cast<int16_t*>(aligned_malloc64(buf_bytes));
    mixed_out_buffer = static_cast<int16_t*>(aligned_malloc64(buf_bytes));

    if (mix_buffer_main) std::memset(mix_buffer_main, 0, buf_bytes);
    if (mix_buffer_sub) std::memset(mix_buffer_sub, 0, buf_bytes);
    if (mixed_out_buffer) std::memset(mixed_out_buffer, 0, buf_bytes);

    // 3 seconds of mono float sample history at up to 96kHz
    sample_history.resize(96000 * 3, 0.0f);

    for (int i = 0; i < 64; i++) {
        hold_ticks[i] = 0;
        last_notes[i] = -1;
    }
}

AudioEngine::~AudioEngine() {
    shutdown();
    aligned_free64(mix_buffer_main);
    aligned_free64(mix_buffer_sub);
    aligned_free64(mixed_out_buffer);
    mix_buffer_main = nullptr;
    mix_buffer_sub = nullptr;
    mixed_out_buffer = nullptr;
}

bool AudioEngine::init(const AudioConfig& config) {
    current_config = config;
    if (current_config.sample_rate <= 0) {
        current_config.sample_rate = DEFAULT_SAMPLE_RATE;
    }
    master_volume.store(std::clamp(config.master_volume, 0.0f, 1.5f));
    main_part_volume.store(std::clamp(config.main_part_volume, 0.0f, 1.5f));
    sub_part_volume.store(std::clamp(config.sub_part_volume, 0.0f, 1.5f));
    dual_enabled.store(config.dual_enabled);

    if (!mp3_lib_inited) {
        if (mpg123_init() == MPG123_OK) {
            mp3_lib_inited = true;
        }
    }

    if (!openAudioDevice()) {
        return false;
    }

    thread_running.store(true);
    audio_thread = std::thread(&AudioEngine::audioThreadLoop, this);
    return true;
}

void AudioEngine::shutdown() {
    thread_running.store(false);
    if (audio_thread.joinable()) {
        audio_thread.join();
    }
    closeAudioDevice();

    {
        std::lock_guard<std::recursive_mutex> lock(engine_mutex);
        cleanupTrackInstance(main_instance);
        cleanupTrackInstance(secondary_instance);
        has_secondary.store(false);
    }

    if (mp3_lib_inited) {
        mpg123_exit();
        mp3_lib_inited = false;
    }
}

bool AudioEngine::openAudioDevice() {
    std::lock_guard<std::mutex> dev_lock(audio_device_mutex);
    SDL_AudioDeviceID old_dev = audio_device.exchange(0);
    if (old_dev != 0) {
        SDL_ClearQueuedAudio(old_dev);
        SDL_CloseAudioDevice(old_dev);
    }

    SDL_AudioSpec desired{}, obtained{};
    desired.freq = current_config.sample_rate;
    desired.format = AUDIO_S16SYS;
    desired.channels = AUDIO_CHANNELS;
    desired.samples = AUDIO_FRAME_SAMPLES;
    desired.callback = nullptr;

    SDL_AudioDeviceID opened = SDL_OpenAudioDevice(nullptr, 0, &desired, &obtained, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
    if (opened == 0) {
        std::fprintf(stderr, "[AudioEngine] SDL_OpenAudioDevice failed: %s\n", SDL_GetError());
        return false;
    }

    audio_device.store(opened);
    current_config.sample_rate = obtained.freq;
    SDL_PauseAudioDevice(opened, 0);
    return true;
}

void AudioEngine::closeAudioDevice() {
    std::lock_guard<std::mutex> dev_lock(audio_device_mutex);
    SDL_AudioDeviceID dev = audio_device.exchange(0);
    if (dev != 0) {
        SDL_ClearQueuedAudio(dev);
        SDL_CloseAudioDevice(dev);
    }
}

Uint32 AudioEngine::getQueuedAudioBytes() const {
    std::lock_guard<std::mutex> dev_lock(audio_device_mutex);
    SDL_AudioDeviceID dev = audio_device.load();
    return (dev != 0) ? SDL_GetQueuedAudioSize(dev) : 0;
}

void AudioEngine::clearQueuedAudio() {
    std::lock_guard<std::mutex> dev_lock(audio_device_mutex);
    SDL_AudioDeviceID dev = audio_device.load();
    if (dev != 0) {
        SDL_ClearQueuedAudio(dev);
    }
}

void AudioEngine::cleanupTrackInstance(TrackInstance& inst) {
    if (inst.mp3) {
        mpg123_close(inst.mp3);
        mpg123_delete(inst.mp3);
        inst.mp3 = nullptr;
    }
    inst.mp3_mem = Mp3MemReader{};
    inst.mp3_native_rate = 44100;
    inst.mp3_total_frames = 0;
    inst.mp3_last_good_frame = 0;
    inst.mp3_duration_sec = 0.0;
    inst.mp3_current_sec = 0.0;
    inst.mp3_stream_eof = false;
    inst.mp3_ended = false;
    resetMp3Resampler(inst);
    inst.mp3_title.clear();
    inst.mp3_artist.clear();
    inst.mp3_album.clear();
    if (inst.vgm) {
        vgm_player_destroy(inst.vgm);
        inst.vgm = nullptr;
    }
    if (inst.emu) {
        delete inst.emu;
        inst.emu = nullptr;
        inst.nsf = nullptr;
    }
    if (inst.raw_buffer) {
        aligned_free64(inst.raw_buffer);
        inst.raw_buffer = nullptr;
    }
    inst.raw_size = 0;
    inst.active = false;
    inst.filepath.clear();
}

void AudioEngine::setAutoNextOnEnd(bool enable) {
    std::lock_guard<std::recursive_mutex> lock(engine_mutex);
    current_config.auto_next_on_end = enable;
    bool ign_sil = !enable;
    if (main_instance.emu) main_instance.emu->ignore_silence(ign_sil);
    if (has_secondary.load() && secondary_instance.emu) secondary_instance.emu->ignore_silence(ign_sil);
}

void AudioEngine::setLoopTimeout(int sec) {
    std::lock_guard<std::recursive_mutex> lock(engine_mutex);
    current_config.loop_timeout_sec = sec;
    if (main_instance.vgm) {
        vgm_player_set_loop_timeout(main_instance.vgm, sec);
    }
    if (has_secondary.load() && secondary_instance.vgm) {
        vgm_player_set_loop_timeout(secondary_instance.vgm, sec);
    }
    if (main_instance.emu) {
        if (sec > 0) {
            main_instance.emu->set_fade(sec * 1000, 5000);
            if (has_secondary.load() && secondary_instance.emu) {
                secondary_instance.emu->set_fade(sec * 1000, 5000);
            }
        } else {
            main_instance.emu->set_fade(-1);
            if (has_secondary.load() && secondary_instance.emu) {
                secondary_instance.emu->set_fade(-1);
            }
        }
    }
}

void AudioEngine::setDualEnabled(bool enable) {
    std::lock_guard<std::recursive_mutex> lock(engine_mutex);
    dual_enabled.store(enable);
    current_config.dual_enabled = enable;

    if (!enable && has_secondary.load()) {
        cleanupTrackInstance(secondary_instance);
        has_secondary.store(false);
        current_track_info.is_dual_mode = false;
        current_track_info.secondary_filename.clear();
        current_track_info.combined_chips = detectChips(main_instance);
        current_track_info.has_note_data = (main_instance.vgm != nullptr || main_instance.emu != nullptr);
        {
            std::lock_guard<std::mutex> ch_lock(channel_lock);
            channel_history.clear();
            cached_channels.clear();
            std::fill(std::begin(hold_ticks), std::end(hold_ticks), 0);
            std::fill(std::begin(last_notes), std::end(last_notes), -1);
        }
        updateChannelInfos();
    } else if (enable && !has_secondary.load() && main_instance.active && !current_loaded_path.empty()) {
        std::string sec_path;
        detectDualTrack(current_loaded_path, sec_path);
        if (!sec_path.empty() && sec_path != current_loaded_path) {
            const int saved_track = current_track_index;
            const bool was_paused = is_paused.load();
            const std::string path_copy = current_loaded_path;
            if (loadFile(path_copy)) {
                if (saved_track > 0 && saved_track < total_track_count) {
                    setTrack(saved_track);
                }
                if (was_paused) {
                    pause();
                }
            }
        }
    }
}

void AudioEngine::applyConfig(const AudioConfig& cfg) {
    std::lock_guard<std::recursive_mutex> lock(engine_mutex);
    setMasterVolume(cfg.master_volume);
    setMainPartVolume(cfg.main_part_volume);
    setSubPartVolume(cfg.sub_part_volume);
    setDualEnabled(cfg.dual_enabled);
    setRStickVolumeEnabled(cfg.rstick_volume_enabled);
    setRegion(cfg.region);
    setAutoNextOnEnd(cfg.auto_next_on_end);
    setLoopTimeout(cfg.loop_timeout_sec);
    current_config.buffer_ms = std::clamp(cfg.buffer_ms, 40, 2000);
}

void AudioEngine::setRegion(RegionSetting reg) {
    current_config.region = reg;
    applyRegionTempo();
}

void AudioEngine::applyRegionTempo() {
    std::lock_guard<std::recursive_mutex> lock(engine_mutex);
    double tempo = 1.0;
    if (current_config.region == REGION_NTSC) {
        tempo = 1.0;
    } else if (current_config.region == REGION_PAL) {
        tempo = 50.0 / 60.0;
    }
    if (main_instance.emu) main_instance.emu->set_tempo(tempo);
    if (secondary_instance.emu) secondary_instance.emu->set_tempo(tempo);
    if (main_instance.vgm) vgm_player_set_tempo(main_instance.vgm, tempo);
    if (secondary_instance.vgm) vgm_player_set_tempo(secondary_instance.vgm, tempo);
}

void AudioEngine::detectDualTrack(const std::string& main_path, std::string& out_secondary_path) {
    out_secondary_path.clear();
    std::string filename = extractFilename(main_path);
    std::string dir_str = extractDirectory(main_path);

    size_t tag1_pos = filename.find("[1]");
    size_t tag2_pos = filename.find("[2]");

    std::string base_pattern;
    int target_num = 0;

    if (tag1_pos != std::string::npos) {
        target_num = 2;
        base_pattern = filename.substr(0, tag1_pos);
    } else if (tag2_pos != std::string::npos) {
        target_num = 1;
        base_pattern = filename.substr(0, tag2_pos);
    }

    if (target_num > 0) {
        std::string target_tag = "[" + std::to_string(target_num) + "]";
        DIR* dir = opendir(dir_str.c_str());
        if (!dir) return;
        struct dirent* ent;
        while ((ent = readdir(dir)) != nullptr) {
            std::string fn = ent->d_name;
            if (fn == "." || fn == "..") continue;
            if (!isSupportedMusicFileName(fn)) continue;
            if (fn.find(base_pattern) == 0 && fn.find(target_tag) != std::string::npos) {
                out_secondary_path = (dir_str.back() == '/') ? (dir_str + fn) : (dir_str + "/" + fn);
                break;
            }
        }
        closedir(dir);
    }
}

std::string AudioEngine::detectChips(TrackInstance& inst) {
    if (inst.mp3) {
        return "MP3 (MPEG Audio)";
    }
    if (inst.vgm) {
        vgm_meta_t m{};
        vgm_player_get_meta(inst.vgm, &m);
        std::vector<std::string> chip_names;
        if (m.has_ym2612) chip_names.emplace_back("YM2612");
        if (m.has_sn76489) chip_names.emplace_back("SN76489");
        if (m.has_ym2151) chip_names.emplace_back("YM2151");
        if (m.has_ymz280b) chip_names.emplace_back(m.has_ymz280b_dual ? "YMZ280B x2" : "YMZ280B");
        if (m.has_ym2413) chip_names.emplace_back("YM2413");
        if (m.has_gb_dmg) chip_names.emplace_back("GB DMG");
        if (m.has_nes_apu) chip_names.emplace_back("2A03");
        if (m.has_ay8910) chip_names.emplace_back("AY8910");

        std::string list;
        for (size_t i = 0; i < chip_names.size(); i++) {
            if (i > 0) list += "+";
            list += chip_names[i];
        }
        std::string sys = sanitizeString(m.system);
        if (!sys.empty() && !list.empty()) return sys + " (" + list + ")";
        if (!list.empty()) return list;
        return sys.empty() ? "VGM Sound Chip" : sys;
    }
    if (!inst.emu) return "";

    if (inst.nsf) {
        std::string chips = "FC (2A03";
        if (inst.nsf->vrc6_()) chips += "+VRC6";
        if (inst.nsf->mmc5_()) chips += "+MMC5";
        if (inst.nsf->namco_()) chips += "+N163";
        if (inst.nsf->fds_()) chips += "+FDS";
        if (inst.nsf->fme7_()) chips += "+5B";
        if (inst.nsf->vrc7_()) chips += "+VRC7";
        chips += ")";
        return chips;
    }
    const char* sys = inst.emu->type()->system;
    return (sys && sys[0]) ? std::string(sys) : std::string("Game Sound Chip");
}

bool AudioEngine::loadRawFileAligned(const std::string& path, TrackInstance& inst) {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return false;

    if (std::fseek(fp, 0, SEEK_END) != 0) {
        std::fclose(fp);
        return false;
    }
    long fsz = std::ftell(fp);
    if (fsz <= 0) {
        std::fclose(fp);
        return false;
    }
    std::fseek(fp, 0, SEEK_SET);

    uint8_t* buf = static_cast<uint8_t*>(aligned_malloc64(static_cast<size_t>(fsz)));
    if (!buf) {
        std::fclose(fp);
        return false;
    }

    size_t got = std::fread(buf, 1, static_cast<size_t>(fsz), fp);
    std::fclose(fp);
    if (got == 0) {
        aligned_free64(buf);
        return false;
    }

    inst.raw_buffer = buf;
    inst.raw_size = got;
    return true;
}

bool AudioEngine::loadVgmFile(const std::string& path, TrackInstance& inst, uint8_t ymz_base_id) {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return false;

    if (std::fseek(fp, 0, SEEK_END) != 0) {
        std::fclose(fp);
        return false;
    }
    long fsz_long = std::ftell(fp);
    if (fsz_long <= 0) {
        std::fclose(fp);
        return false;
    }
    const size_t file_len = static_cast<size_t>(fsz_long);
    std::fseek(fp, 0, SEEK_SET);

    uint8_t hdr[64] = {0};
    size_t hdr_read = std::fread(hdr, 1, sizeof(hdr), fp);
    if (hdr_read < 16) {
        std::fclose(fp);
        return false;
    }

    const bool is_gzip = (hdr[0] == 0x1F && hdr[1] == 0x8B);
    const bool is_pkzip = (hdr_read >= 30 && hdr[0] == 'P' && hdr[1] == 'K' && hdr[2] == 0x03 && hdr[3] == 0x04);

    size_t uncompressed_sz = file_len;
    if (is_gzip && file_len >= 18) {
        std::fseek(fp, static_cast<long>(file_len - 4), SEEK_SET);
        uint8_t isize_buf[4] = {0};
        if (std::fread(isize_buf, 1, 4, fp) == 4) {
            uncompressed_sz = read_le32(isize_buf);
        }
        if (uncompressed_sz == 0 || uncompressed_sz < file_len) {
            uncompressed_sz = file_len * 8;
        }
    } else if (is_pkzip) {
        uncompressed_sz = read_le32(hdr + 22);
        if (uncompressed_sz == 0 || uncompressed_sz == 0xFFFFFFFFu) {
            uncompressed_sz = 64u * 1024u * 1024u;
        }
    }

    const size_t alloc_cap = uncompressed_sz + ((is_gzip || is_pkzip) ? 4096u : 0u);
    uint8_t* out_buf = static_cast<uint8_t*>(aligned_malloc64(alloc_cap));
    if (!out_buf) {
        std::fclose(fp);
        return false;
    }

    size_t final_size = 0;
    if (!is_gzip && !is_pkzip) {
        std::fseek(fp, 0, SEEK_SET);
        final_size = std::fread(out_buf, 1, file_len, fp);
        std::fclose(fp);
    } else {
        constexpr size_t CHUNK_SZ = 32768;
        uint8_t* in_chunk = static_cast<uint8_t*>(aligned_malloc64(CHUNK_SZ));
        if (!in_chunk) {
            aligned_free64(out_buf);
            std::fclose(fp);
            return false;
        }

        size_t payload_offset = 10;
        size_t payload_size = 0;

        if (is_gzip) {
            uint8_t flg = hdr[3];
            if (flg & 4) {
                std::fseek(fp, 10, SEEK_SET);
                uint8_t xl[2] = {0};
                if (std::fread(xl, 1, 2, fp) == 2) {
                    payload_offset = 12 + read_le16(xl);
                }
            }
            if (flg & 8) {
                std::fseek(fp, static_cast<long>(payload_offset), SEEK_SET);
                int c;
                while ((c = std::fgetc(fp)) != EOF && c > 0) payload_offset++;
                payload_offset++;
            }
            if (flg & 16) {
                std::fseek(fp, static_cast<long>(payload_offset), SEEK_SET);
                int c;
                while ((c = std::fgetc(fp)) != EOF && c > 0) payload_offset++;
                payload_offset++;
            }
            if (flg & 2) payload_offset += 2;
            payload_size = (file_len > payload_offset + 8) ? (file_len - payload_offset - 8) : 0;
        } else if (is_pkzip) {
            uint16_t fn_len = read_le16(hdr + 26);
            uint16_t ex_len = read_le16(hdr + 28);
            payload_offset = 30 + fn_len + ex_len;
            uint32_t comp_sz = read_le32(hdr + 18);
            payload_size = (comp_sz > 0) ? comp_sz : ((file_len > payload_offset) ? (file_len - payload_offset) : 0);
        }

        std::fseek(fp, static_cast<long>(payload_offset), SEEK_SET);

        tinfl_decompressor decomp;
        tinfl_init(&decomp);

        size_t out_pos = 0;
        size_t in_buf_size = 0;
        size_t in_buf_ofs = 0;
        size_t total_in_read = 0;

        while (true) {
            if (in_buf_ofs >= in_buf_size) {
                size_t to_read = CHUNK_SZ;
                if (payload_size > 0 && (payload_size - total_in_read) < to_read) {
                    to_read = payload_size - total_in_read;
                }
                if (to_read == 0) break;
                in_buf_size = std::fread(in_chunk, 1, to_read, fp);
                in_buf_ofs = 0;
                total_in_read += in_buf_size;
                if (in_buf_size == 0) break;
            }

            size_t in_left = in_buf_size - in_buf_ofs;
            size_t out_left = alloc_cap - out_pos;
            bool has_more = (payload_size > 0) ? (total_in_read < payload_size) : true;

            tinfl_status status = tinfl_decompress(
                &decomp,
                in_chunk + in_buf_ofs, &in_left,
                out_buf, out_buf + out_pos, &out_left,
                TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF | (has_more ? TINFL_FLAG_HAS_MORE_INPUT : 0)
            );

            in_buf_ofs += in_left;
            out_pos += out_left;

            if (status == TINFL_STATUS_DONE || status < 0) break;
            if (out_pos >= alloc_cap) break;
        }

        aligned_free64(in_chunk);
        std::fclose(fp);
        final_size = out_pos;
    }

    if (final_size < 0x40 || std::memcmp(out_buf, "Vgm ", 4) != 0) {
        aligned_free64(out_buf);
        return false;
    }

    vgm_player_t* vp = vgm_player_create_ex(current_config.sample_rate, ymz_base_id);
    if (!vp) {
        aligned_free64(out_buf);
        return false;
    }
    if (!vgm_player_load(vp, out_buf, final_size)) {
        vgm_player_destroy(vp);
        aligned_free64(out_buf);
        return false;
    }
    vgm_player_set_loop_timeout(vp, current_config.loop_timeout_sec);

    inst.raw_buffer = out_buf;
    inst.raw_size = final_size;
    inst.vgm = vp;
    inst.emu = nullptr;
    inst.nsf = nullptr;
    return true;
}

bool AudioEngine::loadMp3File(const std::string& path, TrackInstance& inst) {
    if (!mp3_lib_inited) {
        if (mpg123_init() == MPG123_OK) {
            mp3_lib_inited = true;
        } else {
            return false;
        }
    }

    if (!loadRawFileAligned(path, inst)) {
        return false;
    }

    if (!openMp3HandleFromMemory(inst, true)) {
        if (inst.raw_buffer) {
            aligned_free64(inst.raw_buffer);
            inst.raw_buffer = nullptr;
        }
        inst.raw_size = 0;
        return false;
    }

    inst.vgm = nullptr;
    inst.emu = nullptr;
    inst.nsf = nullptr;
    return true;
}

void AudioEngine::renderMp3Frames(TrackInstance& inst, int16_t* dst, int frames) {
    if (frames <= 0) return;
    const size_t bytes_wanted = static_cast<size_t>(frames) * AUDIO_CHANNELS * sizeof(int16_t);
    if (!inst.mp3 || inst.mp3_ended) {
        std::memset(dst, 0, bytes_wanted);
        return;
    }

    const long target_rate = (current_config.sample_rate > 0) ? current_config.sample_rate : DEFAULT_SAMPLE_RATE;
    const long native_rate = (inst.mp3_native_rate > 0) ? inst.mp3_native_rate : target_rate;

    if (native_rate == target_rate) {
        const size_t frames_got = decodeNativeMp3Frames(inst, dst, static_cast<size_t>(frames));
        if (frames_got < static_cast<size_t>(frames)) {
            std::memset(dst + frames_got * AUDIO_CHANNELS, 0,
                        (static_cast<size_t>(frames) - frames_got) * AUDIO_CHANNELS * sizeof(int16_t));
        }
        if (inst.mp3_stream_eof) {
            inst.mp3_ended = true;
        }
        if (native_rate > 0) {
            inst.mp3_current_sec = static_cast<double>(inst.mp3_last_good_frame) / static_cast<double>(native_rate);
        }
        return;
    }

    const double ratio = static_cast<double>(native_rate) / static_cast<double>(target_rate);
    int out_i = 0;
    while (out_i < frames) {
        size_t buf_frames = inst.mp3_resamp_buf.size() / AUDIO_CHANNELS;
        size_t avail = (buf_frames > inst.mp3_resamp_read_idx) ? (buf_frames - inst.mp3_resamp_read_idx) : 0;

        if (avail < 2 && !inst.mp3_stream_eof) {
            if (inst.mp3_resamp_read_idx * AUDIO_CHANNELS >= inst.mp3_resamp_buf.size()) {
                inst.mp3_resamp_buf.clear();
                inst.mp3_resamp_read_idx = 0;
            } else if (inst.mp3_resamp_read_idx > 0) {
                const size_t rem_samples = inst.mp3_resamp_buf.size() - inst.mp3_resamp_read_idx * AUDIO_CHANNELS;
                std::memmove(inst.mp3_resamp_buf.data(),
                             inst.mp3_resamp_buf.data() + inst.mp3_resamp_read_idx * AUDIO_CHANNELS,
                             rem_samples * sizeof(int16_t));
                inst.mp3_resamp_buf.resize(rem_samples);
                inst.mp3_resamp_read_idx = 0;
            }

            constexpr size_t CHUNK_FRAMES = 512;
            int16_t chunk_tmp[CHUNK_FRAMES * AUDIO_CHANNELS];
            const size_t got = decodeNativeMp3Frames(inst, chunk_tmp, CHUNK_FRAMES);
            if (got > 0) {
                inst.mp3_resamp_buf.insert(inst.mp3_resamp_buf.end(),
                                           chunk_tmp,
                                           chunk_tmp + got * AUDIO_CHANNELS);
            }

            buf_frames = inst.mp3_resamp_buf.size() / AUDIO_CHANNELS;
            avail = (buf_frames > inst.mp3_resamp_read_idx) ? (buf_frames - inst.mp3_resamp_read_idx) : 0;
        }

        if (avail == 0) {
            if (inst.mp3_stream_eof) {
                inst.mp3_ended = true;
            }
            break;
        }

        const size_t idx0 = inst.mp3_resamp_read_idx * AUDIO_CHANNELS;
        const double s0_l = static_cast<double>(inst.mp3_resamp_buf[idx0 + 0]);
        const double s0_r = static_cast<double>(inst.mp3_resamp_buf[idx0 + 1]);
        double s1_l = s0_l;
        double s1_r = s0_r;
        if (avail >= 2) {
            const size_t idx1 = (inst.mp3_resamp_read_idx + 1) * AUDIO_CHANNELS;
            s1_l = static_cast<double>(inst.mp3_resamp_buf[idx1 + 0]);
            s1_r = static_cast<double>(inst.mp3_resamp_buf[idx1 + 1]);
        }

        const double f = inst.mp3_resamp_frac;
        dst[out_i * AUDIO_CHANNELS + 0] = clamp16(static_cast<int32_t>(std::lrint(s0_l + (s1_l - s0_l) * f)));
        dst[out_i * AUDIO_CHANNELS + 1] = clamp16(static_cast<int32_t>(std::lrint(s0_r + (s1_r - s0_r) * f)));
        ++out_i;

        inst.mp3_resamp_frac += ratio;
        while (inst.mp3_resamp_frac >= 1.0) {
            inst.mp3_resamp_frac -= 1.0;
            ++inst.mp3_resamp_read_idx;
        }
    }

    if (out_i < frames) {
        std::memset(dst + static_cast<size_t>(out_i) * AUDIO_CHANNELS, 0,
                    static_cast<size_t>(frames - out_i) * AUDIO_CHANNELS * sizeof(int16_t));
    }

    const size_t buf_frames = inst.mp3_resamp_buf.size() / AUDIO_CHANNELS;
    const size_t avail_frames = (buf_frames > inst.mp3_resamp_read_idx) ? (buf_frames - inst.mp3_resamp_read_idx) : 0;
    if (inst.mp3_stream_eof && avail_frames == 0) {
        inst.mp3_ended = true;
    }
    if (native_rate > 0) {
        const off_t played_native = std::max<off_t>(0, inst.mp3_last_good_frame - static_cast<off_t>(avail_frames));
        inst.mp3_current_sec = static_cast<double>(played_native) / static_cast<double>(native_rate);
    }
}

bool AudioEngine::loadFile(const std::string& filepath) {
    std::lock_guard<std::recursive_mutex> lock(engine_mutex);

    is_playing.store(false);
    is_paused.store(false);
    clearQueuedAudio();
    accum_decoded_time.store(0.0);

    {
        std::lock_guard<std::mutex> ch_lock(channel_lock);
        channel_history.clear();
        cached_channels.clear();
        main_channel_count = 0;
        std::fill(std::begin(hold_ticks), std::end(hold_ticks), 0);
        std::fill(std::begin(last_notes), std::end(last_notes), -1);
    }
    {
        std::lock_guard<std::mutex> hist_lock(sample_history_mutex);
        sample_history_pos = 0;
        std::fill(sample_history.begin(), sample_history.end(), 0.0f);
    }

    cleanupTrackInstance(main_instance);
    cleanupTrackInstance(secondary_instance);
    has_secondary.store(false);

    current_loaded_path = filepath;
    const bool ign_sil = !current_config.auto_next_on_end;
    const bool is_vgm_file = hasExtension(filepath, ".vgm") || hasExtension(filepath, ".vgz");
    const bool is_mp3_file = hasExtension(filepath, ".mp3");

    if (is_mp3_file) {
        if (!loadMp3File(filepath, main_instance)) {
            current_loaded_path.clear();
            return false;
        }
    } else if (is_vgm_file) {
        if (!loadVgmFile(filepath, main_instance, 0)) {
            current_loaded_path.clear();
            return false;
        }
    } else {
        auto raw_loader = [this](const std::string& p, TrackInstance& ti) {
            return loadRawFileAligned(p, ti);
        };
        if (!loadEmuInstance(filepath, main_instance, current_config.sample_rate, ign_sil, raw_loader)) {
            cleanupTrackInstance(main_instance);
            current_loaded_path.clear();
            return false;
        }
    }

    main_instance.filepath = filepath;
    main_instance.active = true;

    // Ver 1.0 standard: Dual synchronous playback pairing (*[1]* <-> *[2]*)
    if (dual_enabled.load()) {
        std::string sec_path;
        detectDualTrack(filepath, sec_path);
        if (!sec_path.empty() && sec_path != filepath) {
            bool sec_is_mp3 = hasExtension(sec_path, ".mp3");
            bool sec_is_vgm = hasExtension(sec_path, ".vgm") || hasExtension(sec_path, ".vgz");
            if (sec_is_mp3) {
                if (loadMp3File(sec_path, secondary_instance)) {
                    secondary_instance.filepath = sec_path;
                    secondary_instance.active = true;
                    has_secondary.store(true);
                }
            } else if (sec_is_vgm) {
                if (loadVgmFile(sec_path, secondary_instance, 2)) {
                    secondary_instance.filepath = sec_path;
                    secondary_instance.active = true;
                    has_secondary.store(true);
                }
            } else {
                auto raw_loader = [this](const std::string& p, TrackInstance& ti) {
                    return loadRawFileAligned(p, ti);
                };
                if (loadEmuInstance(sec_path, secondary_instance, current_config.sample_rate, ign_sil, raw_loader)) {
                    secondary_instance.filepath = sec_path;
                    secondary_instance.active = true;
                    has_secondary.store(true);
                } else {
                    cleanupTrackInstance(secondary_instance);
                }
            }
        }
    }

    total_track_count = (main_instance.vgm || main_instance.mp3) ? 1 : main_instance.emu->track_count();
    setTrack(0);
    applyRegionTempo();

    {
        std::lock_guard<std::mutex> dev_lock(audio_device_mutex);
        SDL_AudioDeviceID dev = audio_device.load();
        if (dev != 0) SDL_PauseAudioDevice(dev, 0);
    }

    is_playing.store(true);
    is_paused.store(false);
    return true;
}

void AudioEngine::play() {
    std::lock_guard<std::recursive_mutex> lock(engine_mutex);
    if (main_instance.mp3 && main_instance.mp3_ended) {
        seek(0);
    }
    is_paused.store(false);
    std::lock_guard<std::mutex> dev_lock(audio_device_mutex);
    SDL_AudioDeviceID dev = audio_device.load();
    if (dev != 0) SDL_PauseAudioDevice(dev, 0);
}

void AudioEngine::pause() {
    is_paused.store(true);
    std::lock_guard<std::mutex> dev_lock(audio_device_mutex);
    SDL_AudioDeviceID dev = audio_device.load();
    if (dev != 0) SDL_PauseAudioDevice(dev, 1);
}

void AudioEngine::togglePause() {
    if (is_paused.load()) {
        play();
    } else {
        pause();
    }
}

void AudioEngine::stop() {
    is_playing.store(false);
    is_paused.store(false);
    clearQueuedAudio();
}

void AudioEngine::stopAndUnload() {
    std::lock_guard<std::recursive_mutex> lock(engine_mutex);
    stop();

    cleanupTrackInstance(main_instance);
    cleanupTrackInstance(secondary_instance);
    has_secondary.store(false);

    current_loaded_path.clear();
    current_track_index = 0;
    total_track_count = 0;

    current_track_info = TrackInfo();

    accum_decoded_time.store(0.0);
    {
        std::lock_guard<std::mutex> ch_lock(channel_lock);
        channel_history.clear();
        cached_channels.clear();
        main_channel_count = 0;
        std::fill(std::begin(hold_ticks), std::end(hold_ticks), 0);
        std::fill(std::begin(last_notes), std::end(last_notes), -1);
    }
    {
        std::lock_guard<std::mutex> hist_lock(sample_history_mutex);
        sample_history_pos = 0;
        std::fill(sample_history.begin(), sample_history.end(), 0.0f);
    }
}

void AudioEngine::seek(int seconds) {
    std::lock_guard<std::recursive_mutex> lock(engine_mutex);
    if (!main_instance.emu && !main_instance.vgm && !main_instance.mp3) return;

    if (seconds < 0) seconds = 0;
    long target_ms = static_cast<long>(seconds) * 1000L;

    if (main_instance.mp3) {
        seekMp3Instance(main_instance, seconds);
    } else if (main_instance.vgm) {
        vgm_player_seek(main_instance.vgm, static_cast<int>(target_ms));
    } else if (main_instance.emu) {
        main_instance.emu->seek(target_ms);
    }

    if (has_secondary.load()) {
        if (secondary_instance.mp3) {
            seekMp3Instance(secondary_instance, seconds);
        } else if (secondary_instance.vgm) {
            vgm_player_seek(secondary_instance.vgm, static_cast<int>(target_ms));
        } else if (secondary_instance.emu) {
            secondary_instance.emu->seek(target_ms);
        }
    }

    clearQueuedAudio();
    const double synced_sec = main_instance.mp3 ? main_instance.mp3_current_sec : static_cast<double>(seconds);
    accum_decoded_time.store(synced_sec);
    {
        std::lock_guard<std::mutex> ch_lock(channel_lock);
        channel_history.clear();
    }
    {
        std::lock_guard<std::mutex> hist_lock(sample_history_mutex);
        sample_history_pos = 0;
        std::fill(sample_history.begin(), sample_history.end(), 0.0f);
    }
    if (!is_paused.load()) {
        std::lock_guard<std::mutex> dev_lock(audio_device_mutex);
        SDL_AudioDeviceID dev = audio_device.load();
        if (dev != 0) SDL_PauseAudioDevice(dev, 0);
    }
}

void AudioEngine::skipSeconds(int delta_seconds) {
    std::lock_guard<std::recursive_mutex> lock(engine_mutex);
    if (!main_instance.emu && !main_instance.vgm && !main_instance.mp3) return;

    int cur_sec = 0;
    if (main_instance.mp3) {
        cur_sec = static_cast<int>(main_instance.mp3_current_sec);
    } else if (main_instance.vgm) {
        vgm_meta_t m{};
        vgm_player_get_meta(main_instance.vgm, &m);
        cur_sec = static_cast<int>(m.current_sample / 44100U);
    } else {
        cur_sec = static_cast<int>(main_instance.emu->tell() / 1000L);
    }
    int target_sec = std::max(0, cur_sec + delta_seconds);
    if (current_track_info.total_seconds > 0 && target_sec >= current_track_info.total_seconds) {
        if (total_track_count > 1) {
            nextTrack();
            return;
        }
        target_sec = std::max(0, current_track_info.total_seconds - 1);
    }
    seek(target_sec);
}

bool AudioEngine::isTrackEnded() {
    std::lock_guard<std::recursive_mutex> lock(engine_mutex);
    if ((!main_instance.emu && !main_instance.vgm && !main_instance.mp3) || !is_playing.load()) return false;
    bool main_ended = main_instance.mp3 ? main_instance.mp3_ended
                    : (main_instance.vgm ? vgm_player_is_ended(main_instance.vgm) : main_instance.emu->track_ended());
    if (!has_secondary.load()) return main_ended;
    bool sub_ended = secondary_instance.mp3 ? secondary_instance.mp3_ended
                   : (secondary_instance.vgm ? vgm_player_is_ended(secondary_instance.vgm)
                                             : (secondary_instance.emu ? secondary_instance.emu->track_ended() : true));
    return main_ended && sub_ended;
}

void AudioEngine::nextTrack() {
    if (total_track_count <= 0) return;
    setTrack((current_track_index + 1) % total_track_count);
}

void AudioEngine::prevTrack() {
    if (total_track_count <= 0) return;
    setTrack((current_track_index - 1 + total_track_count) % total_track_count);
}

void AudioEngine::setTrack(int track_no) {
    std::lock_guard<std::recursive_mutex> lock(engine_mutex);
    if (!main_instance.emu && !main_instance.vgm && !main_instance.mp3) return;

    if (track_no < 0) track_no = 0;
    if (track_no >= total_track_count) track_no = total_track_count - 1;
    current_track_index = track_no;

    if (main_instance.mp3) {
        seekMp3Instance(main_instance, 0);
    } else if (main_instance.vgm) {
        vgm_player_start(main_instance.vgm);
        vgm_player_set_loop_timeout(main_instance.vgm, current_config.loop_timeout_sec);
    } else if (main_instance.emu) {
        main_instance.emu->start_track(current_track_index);
    }

    if (has_secondary.load()) {
        if (secondary_instance.mp3) {
            seekMp3Instance(secondary_instance, 0);
        } else if (secondary_instance.vgm) {
            vgm_player_start(secondary_instance.vgm);
            vgm_player_set_loop_timeout(secondary_instance.vgm, current_config.loop_timeout_sec);
        } else if (secondary_instance.emu) {
            int sec_tracks = secondary_instance.emu->track_count();
            secondary_instance.emu->start_track(
                (current_track_index < sec_tracks) ? current_track_index : 0);
        }
    }

    if (main_instance.emu) {
        if (current_config.loop_timeout_sec > 0) {
            main_instance.emu->set_fade(current_config.loop_timeout_sec * 1000, 5000);
        } else {
            main_instance.emu->set_fade(-1);
        }
    }
    if (has_secondary.load() && secondary_instance.emu) {
        if (current_config.loop_timeout_sec > 0) {
            secondary_instance.emu->set_fade(current_config.loop_timeout_sec * 1000, 5000);
        } else {
            secondary_instance.emu->set_fade(-1);
        }
    }

    clearQueuedAudio();
    accum_decoded_time.store(0.0);
    {
        std::lock_guard<std::mutex> ch_lock(channel_lock);
        channel_history.clear();
        cached_channels.clear();
        std::fill(std::begin(hold_ticks), std::end(hold_ticks), 0);
        std::fill(std::begin(last_notes), std::end(last_notes), -1);
    }
    {
        std::lock_guard<std::mutex> hist_lock(sample_history_mutex);
        sample_history_pos = 0;
        std::fill(sample_history.begin(), sample_history.end(), 0.0f);
    }

    if (main_instance.mp3) {
        current_track_info.song = !main_instance.mp3_title.empty() ? main_instance.mp3_title : extractStem(current_loaded_path);
        current_track_info.game = main_instance.mp3_album;
        current_track_info.author = main_instance.mp3_artist;
        current_track_info.copyright.clear();
        current_track_info.system_type = "MP3 (MPEG Audio)";
        current_track_info.total_seconds = (main_instance.mp3_duration_sec > 0.0)
            ? static_cast<int>(main_instance.mp3_duration_sec + 0.5)
            : 0;
    } else if (main_instance.vgm) {
        vgm_meta_t m{};
        vgm_player_get_meta(main_instance.vgm, &m);
        std::string title = sanitizeString(m.title);
        std::string game = sanitizeString(m.game);
        current_track_info.song = !title.empty() ? title : (!game.empty() ? game : extractStem(current_loaded_path));
        current_track_info.game = game;
        current_track_info.author = sanitizeString(m.author);
        current_track_info.copyright = sanitizeString(m.copyright);
        current_track_info.system_type = sanitizeString(m.system);
        current_track_info.total_seconds = (m.total_seconds > 0.0f) ? static_cast<int>(m.total_seconds) : 0;
    } else {
        track_info_t ti;
        if (main_instance.emu->track_info(&ti, current_track_index) == 0) {
            current_track_info.song = sanitizeString(ti.song[0] ? ti.song : ti.game);
            if (current_track_info.song.empty()) {
                current_track_info.song = extractStem(current_loaded_path);
            }
            current_track_info.game = sanitizeString(ti.game);
            current_track_info.author = sanitizeString(ti.author);
            current_track_info.copyright = sanitizeString(ti.copyright);
            current_track_info.system_type = sanitizeString(ti.system);
            current_track_info.total_seconds = ti.length > 0 ? (ti.length / 1000) : 0;
        } else {
            current_track_info.song = extractStem(current_loaded_path);
            current_track_info.game.clear();
            current_track_info.author.clear();
            current_track_info.copyright.clear();
            current_track_info.system_type.clear();
            current_track_info.total_seconds = 0;
        }
    }

    current_track_info.filename = current_loaded_path;
    current_track_info.current_track = current_track_index + 1;
    current_track_info.total_tracks = total_track_count;
    current_track_info.is_dual_mode = has_secondary.load();
    current_track_info.has_note_data = (main_instance.vgm != nullptr || main_instance.emu != nullptr) ||
                                       (has_secondary.load() && (secondary_instance.vgm != nullptr || secondary_instance.emu != nullptr));
    if (has_secondary.load()) {
        current_track_info.secondary_filename = secondary_instance.filepath;
        current_track_info.combined_chips = detectChips(main_instance) + " + " + detectChips(secondary_instance);
    } else {
        current_track_info.secondary_filename.clear();
        current_track_info.combined_chips = detectChips(main_instance);
    }

    updateChannelInfos();
}

void AudioEngine::setMasterVolume(float vol) {
    vol = std::clamp(vol, 0.0f, 1.5f);
    master_volume.store(vol);
    current_config.master_volume = vol;
}

void AudioEngine::setMainPartVolume(float vol) {
    vol = std::clamp(vol, 0.0f, 1.5f);
    main_part_volume.store(vol);
    current_config.main_part_volume = vol;
}

void AudioEngine::setSubPartVolume(float vol) {
    vol = std::clamp(vol, 0.0f, 1.5f);
    sub_part_volume.store(vol);
    current_config.sub_part_volume = vol;
}

TrackInfo AudioEngine::getTrackInfo() {
    std::lock_guard<std::recursive_mutex> lock(engine_mutex);
    TrackInfo info = current_track_info;
    if (main_instance.mp3) {
        info.seconds = static_cast<int>(main_instance.mp3_current_sec);
    } else if (main_instance.vgm) {
        vgm_meta_t m{};
        vgm_player_get_meta(main_instance.vgm, &m);
        info.seconds = static_cast<int>(m.current_sample / 44100U);
    } else if (main_instance.emu) {
        info.seconds = static_cast<int>(main_instance.emu->tell() / 1000L);
    }
    info.is_playing = is_playing.load();
    info.is_paused = is_paused.load();
    return info;
}

int AudioEngine::getNumChannels() const {
    std::lock_guard<std::mutex> ch_lock(channel_lock);
    return static_cast<int>(cached_channels.size());
}

void AudioEngine::setChannelVolume(int index, float vol) {
    std::lock_guard<std::recursive_mutex> lock(engine_mutex);
    std::lock_guard<std::mutex> ch_lock(channel_lock);
    if (index < 0 || index >= static_cast<int>(cached_channels.size())) return;

    vol = std::clamp(vol, 0.0f, 1.0f);
    cached_channels[index].user_volume = vol;
    for (auto& snap : channel_history) {
        if (index < static_cast<int>(snap.channels.size())) {
            snap.channels[index].user_volume = vol;
        }
    }

    const std::string base_chip = stripChipPartPrefix(cached_channels[index].chip);
    const int ch_type = cached_channels[index].channelType;

    if (index < main_channel_count) {
        if (main_instance.vgm) {
            vgm_player_set_channel_volume(main_instance.vgm, index, vol);
        } else if (main_instance.nsf) {
            main_instance.nsf->set_channel_gain(base_chip.c_str(), ch_type, vol);
        }
    } else if (has_secondary.load()) {
        int sec_idx = index - main_channel_count;
        if (secondary_instance.vgm) {
            vgm_player_set_channel_volume(secondary_instance.vgm, sec_idx, vol);
        } else if (secondary_instance.nsf) {
            secondary_instance.nsf->set_channel_gain(base_chip.c_str(), ch_type, vol);
        }
    }
}

void AudioEngine::toggleChannelMute(int index) {
    std::lock_guard<std::recursive_mutex> lock(engine_mutex);
    std::lock_guard<std::mutex> ch_lock(channel_lock);
    if (index < 0 || index >= static_cast<int>(cached_channels.size())) return;

    cached_channels[index].is_muted = !cached_channels[index].is_muted;
    bool muted = cached_channels[index].is_muted;

    // Also update snapshots in channel_history so UI doesn't lag behind
    for (auto& snap : channel_history) {
        if (index < static_cast<int>(snap.channels.size())) {
            snap.channels[index].is_muted = muted;
        }
    }

    const std::string base_chip = stripChipPartPrefix(cached_channels[index].chip);
    const int ch_type = cached_channels[index].channelType;

    if (index < main_channel_count) {
        if (main_instance.vgm) {
            vgm_player_set_channel_mute(main_instance.vgm, index, muted);
        } else if (main_instance.nsf) {
            main_instance.nsf->set_channel_mute(base_chip.c_str(), ch_type, muted);
        } else if (main_instance.emu && index < main_instance.emu->voice_count()) {
            main_instance.emu->mute_voice(index, muted ? 1 : 0);
        }
    } else if (has_secondary.load()) {
        int sec_idx = index - main_channel_count;
        if (secondary_instance.vgm) {
            vgm_player_set_channel_mute(secondary_instance.vgm, sec_idx, muted);
        } else if (secondary_instance.nsf) {
            secondary_instance.nsf->set_channel_mute(base_chip.c_str(), ch_type, muted);
        } else if (secondary_instance.emu && sec_idx < secondary_instance.emu->voice_count()) {
            secondary_instance.emu->mute_voice(sec_idx, muted ? 1 : 0);
        }
    }
}

void AudioEngine::getChannelInfos(std::vector<ChannelInfo>& out_channels) {
    std::lock_guard<std::mutex> ch_lock(channel_lock);
    Uint32 queued_bytes = getQueuedAudioBytes();
    double latency_sec = static_cast<double>(queued_bytes) /
                         static_cast<double>(current_config.sample_rate * AUDIO_CHANNELS * sizeof(int16_t));
    double playback_time = accum_decoded_time.load() - latency_sec;

    if (!channel_history.empty()) {
        const TimedChannelSnapshot* best = nullptr;
        for (auto it = channel_history.rbegin(); it != channel_history.rend(); ++it) {
            if (it->time_sec <= playback_time) {
                best = &(*it);
                break;
            }
        }
        if (!best) best = &channel_history.front();
        out_channels = best->channels;
        return;
    }
    out_channels = cached_channels;
}

std::vector<ChannelInfo> AudioEngine::getChannelInfos() {
    std::vector<ChannelInfo> out;
    getChannelInfos(out);
    return out;
}

void AudioEngine::getRecentAudioSamples(std::vector<float>& out_samples, size_t count) {
    std::lock_guard<std::mutex> hist_lock(sample_history_mutex);
    if (out_samples.size() != count) {
        out_samples.resize(count, 0.0f);
    }
    size_t hist_size = sample_history.size();
    if (hist_size == 0 || count == 0) return;

    Uint32 queued_bytes = getQueuedAudioBytes();
    size_t delay_samples = queued_bytes / (AUDIO_CHANNELS * sizeof(int16_t));
    if (delay_samples >= hist_size) delay_samples = hist_size - 1;

    size_t play_head = (sample_history_pos + hist_size - delay_samples) % hist_size;
    size_t start_pos = (play_head + hist_size - (count % hist_size)) % hist_size;
    for (size_t i = 0; i < count; i++) {
        out_samples[i] = sample_history[(start_pos + i) % hist_size];
    }
}

void AudioEngine::audioThreadLoop() {
#ifdef __SWITCH__
    // Pin audio decoding & dual float mixing thread to Switch CPU Core 1
    svcSetThreadCoreMask(threadGetCurHandle(), 1, 1u << 1);
#endif
    const int num_samples = AUDIO_FRAME_SAMPLES * AUDIO_CHANNELS;
    const size_t buf_bytes = static_cast<size_t>(num_samples) * sizeof(int16_t);
    const double frame_budget_us = (static_cast<double>(AUDIO_FRAME_SAMPLES) * 1000000.0) /
                                   static_cast<double>(std::max(8000, current_config.sample_rate));
    float smoothed_cpu = 0.0f;

    while (thread_running.load()) {
        if (!is_playing.load() || is_paused.load() || audio_device.load() == 0) {
            audio_cpu_percent.store(0.0f);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        Uint32 queued_bytes = getQueuedAudioBytes();
        Uint32 target_bytes = static_cast<Uint32>(
            (static_cast<double>(current_config.buffer_ms) / 1000.0) *
            current_config.sample_rate * AUDIO_CHANNELS * sizeof(int16_t));
        if (target_bytes < static_cast<Uint32>(buf_bytes * 3)) {
            target_bytes = static_cast<Uint32>(buf_bytes * 3);
        }

        if (queued_bytes >= target_bytes) {
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
            continue;
        }

        auto t0 = std::chrono::high_resolution_clock::now();

        {
            std::lock_guard<std::recursive_mutex> lock(engine_mutex);
            if (!is_playing.load() || is_paused.load() || (!main_instance.emu && !main_instance.vgm && !main_instance.mp3)) {
                continue;
            }

            if (main_instance.mp3) {
                renderMp3Frames(main_instance, mix_buffer_main, AUDIO_FRAME_SAMPLES);
            } else if (main_instance.vgm) {
                vgm_player_render(main_instance.vgm, mix_buffer_main, AUDIO_FRAME_SAMPLES);
            } else {
                blargg_err_t err1 = main_instance.emu->play(num_samples, mix_buffer_main);
                if (err1) {
                    std::memset(mix_buffer_main, 0, buf_bytes);
                }
            }

            const bool dual_active = has_secondary.load() && dual_enabled.load();
            if (dual_active) {
                if (secondary_instance.mp3) {
                    renderMp3Frames(secondary_instance, mix_buffer_sub, AUDIO_FRAME_SAMPLES);
                } else if (secondary_instance.vgm) {
                    vgm_player_render(secondary_instance.vgm, mix_buffer_sub, AUDIO_FRAME_SAMPLES);
                } else if (secondary_instance.emu) {
                    blargg_err_t err2 = secondary_instance.emu->play(num_samples, mix_buffer_sub);
                    if (err2) {
                        std::memset(mix_buffer_sub, 0, buf_bytes);
                    }
                }
            }

            // ARM64 FPU single-precision float mixing + saturation clamp
            const float m_vol = master_volume.load();
            const float gain1 = m_vol * main_part_volume.load();
            const float gain2 = m_vol * sub_part_volume.load();

            if (!dual_active) {
                for (int i = 0; i < num_samples; i++) {
                    float s = static_cast<float>(mix_buffer_main[i]) * gain1;
                    mixed_out_buffer[i] = clamp16(static_cast<int32_t>(s));
                }
            } else {
                for (int i = 0; i < num_samples; i++) {
                    float s = static_cast<float>(mix_buffer_main[i]) * gain1 +
                              static_cast<float>(mix_buffer_sub[i]) * gain2;
                    mixed_out_buffer[i] = clamp16(static_cast<int32_t>(s));
                }
            }

            {
                std::lock_guard<std::mutex> dev_lock(audio_device_mutex);
                SDL_AudioDeviceID dev = audio_device.load();
                if (dev != 0) {
                    SDL_QueueAudio(dev, mixed_out_buffer, static_cast<Uint32>(buf_bytes));
                }
            }

            {
                std::lock_guard<std::mutex> hist_lock(sample_history_mutex);
                size_t hist_size = sample_history.size();
                constexpr float inv_norm = 1.0f / (2.0f * 32768.0f);
                for (int i = 0; i < num_samples; i += AUDIO_CHANNELS) {
                    float norm = (static_cast<float>(mixed_out_buffer[i]) +
                                  static_cast<float>(mixed_out_buffer[i + 1])) * inv_norm;
                    sample_history[sample_history_pos] = norm;
                    sample_history_pos = (sample_history_pos + 1) % hist_size;
                }
            }

            updateChannelInfos();

            double chunk_dur = static_cast<double>(AUDIO_FRAME_SAMPLES) /
                               static_cast<double>(current_config.sample_rate);
            double cur_time = accum_decoded_time.load() + chunk_dur;
            accum_decoded_time.store(cur_time);

            {
                std::lock_guard<std::mutex> ch_lock(channel_lock);
                TimedChannelSnapshot snap;
                snap.time_sec = cur_time;
                snap.channels = cached_channels;
                channel_history.push_back(std::move(snap));

                double cutoff = cur_time - 3.0;
                while (channel_history.size() > 10 && channel_history.front().time_sec < cutoff) {
                    channel_history.pop_front();
                }
            }
        }

        auto t1 = std::chrono::high_resolution_clock::now();
        double elapsed_us = std::chrono::duration<double, std::micro>(t1 - t0).count();
        float instant_cpu = static_cast<float>((elapsed_us * 100.0) / frame_budget_us);
        smoothed_cpu = smoothed_cpu * 0.85f + instant_cpu * 0.15f;
        audio_cpu_percent.store(smoothed_cpu);
    }
}

void AudioEngine::updateChannelInfos() {
    std::vector<ChannelInfo> channels;
    const bool dual_active = has_secondary.load();

    auto appendEmuVoices = [](Music_Emu* emu, std::vector<ChannelInfo>& out, const std::string& prefix) {
        int vcount = emu->voice_count();
        if (vcount > 16) vcount = 16;
        const char* const* vnames = emu->voice_names();
        std::string sys = emu->type()->system ? emu->type()->system : "Chip";
        for (int i = 0; i < vcount; i++) {
            ChannelInfo ch;
            ch.channelType = i;
            ch.name = (vnames && vnames[i]) ? vnames[i] : ("Ch " + std::to_string(i + 1));
            ch.chip = prefix + sys;
            ch.volume = 12;
            out.push_back(std::move(ch));
        }
    };

    if (main_instance.mp3) {
        // MP3 has no discrete note/channel registers for piano roll
    } else if (main_instance.vgm) {
        vgm_player_extract_channels(main_instance.vgm, channels, dual_active ? "[1] " : "");
    } else if (main_instance.nsf) {
        extractNsfChannels(main_instance.nsf, channels, dual_active ? "[1] " : "");
    } else if (main_instance.emu) {
        appendEmuVoices(main_instance.emu, channels, dual_active ? "[1] " : "");
    }

    const int main_cnt = static_cast<int>(channels.size());

    if (dual_active) {
        if (secondary_instance.vgm) {
            vgm_player_extract_channels(secondary_instance.vgm, channels, "[2] ");
        } else if (secondary_instance.nsf) {
            extractNsfChannels(secondary_instance.nsf, channels, "[2] ");
        } else if (secondary_instance.emu) {
            appendEmuVoices(secondary_instance.emu, channels, "[2] ");
        }
    }

    constexpr int MAX_HOLD_TICKS = 3;
    for (size_t ch = 0; ch < channels.size() && ch < 64; ch++) {
        if (channels[ch].active && channels[ch].noteIndex >= 0) {
            last_notes[ch] = channels[ch].noteIndex;
            hold_ticks[ch] = MAX_HOLD_TICKS;
        } else if (hold_ticks[ch] > 0) {
            hold_ticks[ch]--;
            channels[ch].active = true;
            channels[ch].noteIndex = last_notes[ch];
        }
    }

    {
        std::lock_guard<std::mutex> ch_lock(channel_lock);
        main_channel_count = main_cnt;
        if (cached_channels.size() == channels.size()) {
            for (size_t i = 0; i < channels.size(); i++) {
                channels[i].is_muted = cached_channels[i].is_muted;
                channels[i].user_volume = cached_channels[i].user_volume;
            }
        }
        cached_channels = std::move(channels);
    }
}
