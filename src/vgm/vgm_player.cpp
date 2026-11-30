#include "vgm_player.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

extern "C" {
#include "mamedef.h"
#include "sn76489.h"
#include "ym2612.h"
#include "ym2151.h"
#include "ymz280b.h"
#include "ext/emu2413.h"
}

#include "Gb_Apu.h"
#include "Multi_Buffer.h"
#include "Nes_Apu.h"
#include "Ay_Apu.h"

namespace {

int freqToNoteIndex(float freq) {
    if (freq <= 15.0f || freq > 20000.0f) return -1;
    float midi = 69.0f + 12.0f * std::log2(freq / 440.0f);
    int key = static_cast<int>(std::round(midi));
    return (key >= 21 && key <= 108) ? key : -1;
}

// Convert GD3 UTF-16LE string to UTF-8 and return next offset after null terminator
size_t readUtf16LeToUtf8(const uint8_t* base, size_t max_len, size_t offset, char* dst, size_t dst_cap) {
    if (!dst || dst_cap == 0) return max_len;
    dst[0] = '\0';
    size_t out = 0;
    while (offset + 1 < max_len) {
        uint16_t ch = read_le16(base + offset);
        offset += 2;
        if (ch == 0) break;

        uint32_t cp = ch;
        if (ch >= 0xD800 && ch <= 0xDBFF && offset + 1 < max_len) {
            uint16_t low = read_le16(base + offset);
            if (low >= 0xDC00 && low <= 0xDFFF) {
                cp = 0x10000 + (((static_cast<uint32_t>(ch - 0xD800)) << 10) | (low - 0xDC00));
                offset += 2;
            }
        }

        auto push_byte = [&](uint8_t b) {
            if (out + 1 < dst_cap) {
                dst[out++] = static_cast<char>(b);
            }
        };

        if (cp < 0x80) {
            push_byte(static_cast<uint8_t>(cp));
        } else if (cp < 0x800) {
            push_byte(static_cast<uint8_t>(0xC0 | (cp >> 6)));
            push_byte(static_cast<uint8_t>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            push_byte(static_cast<uint8_t>(0xE0 | (cp >> 12)));
            push_byte(static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F)));
            push_byte(static_cast<uint8_t>(0x80 | (cp & 0x3F)));
        } else {
            push_byte(static_cast<uint8_t>(0xF0 | (cp >> 18)));
            push_byte(static_cast<uint8_t>(0x80 | ((cp >> 12) & 0x3F)));
            push_byte(static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F)));
            push_byte(static_cast<uint8_t>(0x80 | (cp & 0x3F)));
        }
    }
    dst[out] = '\0';
    return offset;
}

void copyPreferredUtf8(char* dst, size_t dst_cap, const char* en, const char* jp) {
    const char* src = (jp && jp[0] != '\0') ? jp : ((en && en[0] != '\0') ? en : "");
    std::snprintf(dst, dst_cap, "%s", src);
}

struct PcmBlockInfo {
    size_t offset = 0;
    size_t length = 0;
};

struct DacStreamState {
    bool configured = false;
    bool active = false;
    bool loop = false;
    uint8_t chip_type = 0;
    uint8_t port = 0;
    uint8_t reg = 0x2A;
    uint8_t data_bank_id = 0;
    uint8_t step_size = 1;
    uint8_t step_base = 0;
    uint32_t frequency = 0;
    size_t start_pos = 0;
    size_t cur_pos = 0;
    size_t end_pos = 0;
    uint32_t phase_fp16 = 0;
};

static constexpr int MAX_DAC_STREAMS = 16;

inline bool ym2612IsCarrierSlot(int algo, int slot) {
    switch (algo) {
        case 0: case 1: case 2: case 3: return slot == 3;
        case 4: return (slot == 1 || slot == 3);
        case 5: case 6: return (slot == 1 || slot == 2 || slot == 3);
        case 7: return true;
        default: return slot == 3;
    }
}

} // namespace

struct vgm_player {
    uint32_t sample_rate = 44100;
    uint8_t ymz_base_id = 0;

    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t data_start = 0x40;
    size_t loop_pos = 0;
    size_t pos = 0;

    vgm_meta_t meta{};

    bool playing = false;
    bool paused = false;
    bool ended = false;
    bool data_blocks_parsed_once = false;

    double tempo = 1.0;
    double wait_samples_acc = 0.0;
    uint32_t wait_samples = 0;
    uint64_t rendered_samples = 0;
    int loop_timeout_sec = 0;

    // Chip instances
    ym2612_* ym2612 = nullptr;
    sn76489_t sn76489{};
    bool sn76489_active = false;
    void* ym2151 = nullptr;
    bool ymz280b_active[2] = {false, false};
    int ymz_internal_rate[2] = {0, 0};
    uint32_t ymz_phase_fp16[2] = {0, 0};
    uint32_t ymz_step_fp16[2] = {0, 0};
    int32_t ymz_prev[2][2] = {{0, 0}, {0, 0}};
    int32_t ymz_curr[2][2] = {{0, 0}, {0, 0}};
    OPLL* opll = nullptr;

    std::unique_ptr<Gb_Apu> gb_apu;
    std::unique_ptr<Stereo_Buffer> gb_buf;
    uint8_t gb_regs[0x40] = {};

    std::unique_ptr<Nes_Apu> nes_apu;
    std::unique_ptr<Blip_Buffer> nes_buf;
    uint8_t nes_regs[0x20] = {};

    std::unique_ptr<Ay_Apu> ay_apu;
    std::unique_ptr<Blip_Buffer> ay_buf;
    uint8_t ay_regs[16] = {};

    // Channel mute masks
    uint8_t mute_ym2612 = 0; // bit 0..5 FM, bit 6 DAC
    uint8_t mute_sn76489 = 0;
    uint8_t mute_ym2151 = 0;
    uint8_t mute_ymz280b[2] = {0, 0};
    uint8_t mute_gb = 0;
    uint8_t mute_nes = 0;
    uint32_t mute_opll = 0;
    uint8_t mute_ay = 0;

    // YM2612 PCM data bank: zero-copy pointer when single block, vector when multi-block
    const uint8_t* ym2612_pcm_direct = nullptr;
    size_t ym2612_pcm_direct_size = 0;
    std::vector<uint8_t> ym2612_pcm_bank;
    std::vector<PcmBlockInfo> pcm_blocks;
    size_t ym2612_pcm_pos = 0;
    DacStreamState dac_streams[MAX_DAC_STREAMS];
    bool dac_activity_latch = false;
    int dac_last_sample = 0x80;

    // Pre-allocated scratch buffers (zero heap allocations in render hotpath)
    static constexpr size_t TEMP_CHUNK = 1024;
    int32_t mix_L[TEMP_CHUNK] = {};
    int32_t mix_R[TEMP_CHUNK] = {};
    int temp_L[TEMP_CHUNK] = {};
    int temp_R[TEMP_CHUNK] = {};
    int16_t blip_temp[TEMP_CHUNK * 2] = {};
};

namespace {

inline size_t pcmBankSize(const vgm_player_t* p) {
    return p->ym2612_pcm_direct ? p->ym2612_pcm_direct_size : p->ym2612_pcm_bank.size();
}

inline uint8_t pcmBankByte(const vgm_player_t* p, size_t idx) {
    return p->ym2612_pcm_direct ? p->ym2612_pcm_direct[idx] : p->ym2612_pcm_bank[idx];
}

void appendYm2612PcmBlock(vgm_player_t* p, const uint8_t* block, size_t bsize) {
    if (p->pcm_blocks.empty() && p->ym2612_pcm_bank.empty() && !p->ym2612_pcm_direct) {
        // Zero-copy reference into resident VGM buffer (saves MBs on PSP 64MB RAM)
        PcmBlockInfo info;
        info.offset = 0;
        info.length = bsize;
        p->pcm_blocks.push_back(info);
        p->ym2612_pcm_direct = block;
        p->ym2612_pcm_direct_size = bsize;
        return;
    }

    if (p->ym2612_pcm_direct) {
        // Migrate first block into contiguous bank when multiple 0x00 blocks exist
        p->ym2612_pcm_bank.assign(p->ym2612_pcm_direct, p->ym2612_pcm_direct + p->ym2612_pcm_direct_size);
        p->ym2612_pcm_direct = nullptr;
        p->ym2612_pcm_direct_size = 0;
    }

    PcmBlockInfo info;
    info.offset = p->ym2612_pcm_bank.size();
    info.length = bsize;
    p->pcm_blocks.push_back(info);
    p->ym2612_pcm_bank.insert(p->ym2612_pcm_bank.end(), block, block + bsize);
}

void freeChips(vgm_player_t* p) {
    if (p->ym2612) {
        YM2612_End(p->ym2612);
        p->ym2612 = nullptr;
    }
    p->sn76489_active = false;
    if (p->ym2151) {
        ym2151_shutdown(p->ym2151);
        p->ym2151 = nullptr;
    }
    for (int i = 0; i < 2; i++) {
        if (p->ymz280b_active[i]) {
            device_stop_ymz280b(static_cast<UINT8>(p->ymz_base_id + i));
            p->ymz280b_active[i] = false;
            p->ymz_internal_rate[i] = 0;
        }
    }
    if (p->opll) {
        OPLL_delete(p->opll);
        p->opll = nullptr;
    }
    p->gb_apu.reset();
    p->gb_buf.reset();
    p->nes_apu.reset();
    p->nes_buf.reset();
    p->ay_apu.reset();
    p->ay_buf.reset();
}

void applyAllMutes(vgm_player_t* p) {
    if (p->ym2612) YM2612_SetMute(p->ym2612, p->mute_ym2612);
    if (p->sn76489_active) p->sn76489.mute_mask = p->mute_sn76489 & 0x0F;
    if (p->ym2151) ym2151_set_mutemask(p->ym2151, p->mute_ym2151);
    for (int i = 0; i < 2; i++) {
        if (p->ymz280b_active[i]) {
            ymz280b_set_mute_mask(static_cast<UINT8>(p->ymz_base_id + i), p->mute_ymz280b[i]);
        }
    }
    if (p->opll) OPLL_SetMuteMask(p->opll, p->mute_opll);
    if (p->gb_apu && p->gb_buf) {
        for (int i = 0; i < Gb_Apu::osc_count; i++) {
            bool muted = (p->mute_gb & (1u << i)) != 0;
            if (muted) {
                p->gb_apu->osc_output(i, nullptr, nullptr, nullptr);
            } else {
                p->gb_apu->osc_output(i, p->gb_buf->center(), p->gb_buf->left(), p->gb_buf->right());
            }
        }
    }
    if (p->nes_apu && p->nes_buf) {
        for (int i = 0; i < Nes_Apu::osc_count; i++) {
            bool muted = (p->mute_nes & (1u << i)) != 0;
            p->nes_apu->osc_output(i, muted ? nullptr : p->nes_buf.get());
        }
    }
    if (p->ay_apu && p->ay_buf) {
        for (int i = 0; i < Ay_Apu::osc_count; i++) {
            bool muted = (p->mute_ay & (1u << i)) != 0;
            p->ay_apu->osc_output(i, muted ? nullptr : p->ay_buf.get());
        }
    }
}

bool initChipsFromMeta(vgm_player_t* p) {
    freeChips(p);

    const uint32_t sr = p->sample_rate;
    const vgm_meta_t& m = p->meta;

    if (m.has_ym2612) {
        uint32_t clk = (m.clk_ym2612 & 0x3FFFFFFFu);
        if (clk == 0) clk = 7670453;
        p->ym2612 = YM2612_Init(static_cast<int>(clk), static_cast<int>(sr), 0);
        if (p->ym2612) {
            YM2612_Reset(p->ym2612);
        }
    }

    if (m.has_sn76489) {
        uint32_t clk = (m.clk_sn76489 & 0x3FFFFFFFu);
        if (clk == 0) clk = 3579545;
        sn76489_init(&p->sn76489, clk, sr);
        p->sn76489_active = true;
    }

    if (m.has_ym2151) {
        uint32_t clk = (m.clk_ym2151 & 0x3FFFFFFFu);
        if (clk == 0) clk = 3579545;
        p->ym2151 = ym2151_init(static_cast<int>(clk), static_cast<int>(sr));
        if (p->ym2151) {
            ym2151_reset_chip(p->ym2151);
        }
    }

    if (m.has_ymz280b) {
        uint32_t clk = (m.clk_ymz280b & 0x3FFFFFFFu);
        if (clk == 0) clk = 16934400;
        int num_chips = m.has_ymz280b_dual ? 2 : 1;
        for (int i = 0; i < num_chips; i++) {
            UINT8 chip_id = static_cast<UINT8>(p->ymz_base_id + i);
            int irate = device_start_ymz280b(chip_id, static_cast<int>(clk));
            if (irate > 0) {
                device_reset_ymz280b(chip_id);
                p->ymz280b_active[i] = true;
                p->ymz_internal_rate[i] = irate;
                p->ymz_phase_fp16[i] = 0;
                p->ymz_step_fp16[i] = static_cast<uint32_t>(
                    (static_cast<uint64_t>(irate) << 16) / sr);
                p->ymz_prev[i][0] = p->ymz_prev[i][1] = 0;
                p->ymz_curr[i][0] = p->ymz_curr[i][1] = 0;
            }
        }
    }

    if (m.has_ym2413) {
        uint32_t clk = (m.clk_ym2413 & 0x3FFFFFFFu);
        if (clk == 0) clk = 3579545;
        p->opll = OPLL_new(clk, sr);
        if (p->opll) {
            OPLL_reset(p->opll);
        }
    }

    if (m.has_gb_dmg) {
        uint32_t clk = (m.clk_gb_dmg & 0x3FFFFFFFu);
        if (clk == 0) clk = 4194304;
        p->gb_buf = std::make_unique<Stereo_Buffer>();
        p->gb_buf->set_sample_rate(static_cast<long>(sr));
        p->gb_buf->clock_rate(static_cast<long>(clk));
        p->gb_apu = std::make_unique<Gb_Apu>();
        p->gb_apu->treble_eq(blip_eq_t(-1.0, 120, static_cast<long>(sr)));
        p->gb_apu->output(p->gb_buf->center(), p->gb_buf->left(), p->gb_buf->right());
        p->gb_apu->reset();
        std::memset(p->gb_regs, 0, sizeof(p->gb_regs));
    }

    if (m.has_nes_apu) {
        uint32_t clk = (m.clk_nes_apu & 0x3FFFFFFFu);
        if (clk == 0) clk = 1789773;
        p->nes_buf = std::make_unique<Blip_Buffer>();
        p->nes_buf->set_sample_rate(static_cast<long>(sr));
        p->nes_buf->clock_rate(static_cast<long>(clk));
        p->nes_apu = std::make_unique<Nes_Apu>();
        p->nes_apu->treble_eq(blip_eq_t(-1.0, 120, static_cast<long>(sr)));
        p->nes_apu->output(p->nes_buf.get());
        p->nes_apu->reset();
        std::memset(p->nes_regs, 0, sizeof(p->nes_regs));
    }

    if (m.has_ay8910) {
        uint32_t clk = (m.clk_ay8910 & 0x3FFFFFFFu);
        if (clk == 0) clk = 1789773;
        p->ay_buf = std::make_unique<Blip_Buffer>();
        p->ay_buf->set_sample_rate(static_cast<long>(sr));
        p->ay_buf->clock_rate(static_cast<long>(clk));
        p->ay_apu = std::make_unique<Ay_Apu>();
        p->ay_apu->treble_eq(blip_eq_t(-1.0, 120, static_cast<long>(sr)));
        p->ay_apu->output(p->ay_buf.get());
        p->ay_apu->reset();
        std::memset(p->ay_regs, 0, sizeof(p->ay_regs));
    }

    applyAllMutes(p);
    return true;
}

size_t unknownCommandExtraBytes(uint8_t cmd) {
    if (cmd >= 0x30 && cmd <= 0x3F) return 1;
    if (cmd >= 0x40 && cmd <= 0x4E) return 2;
    if (cmd >= 0x51 && cmd <= 0x5F) return 2;
    if (cmd >= 0xA0 && cmd <= 0xBF) return 2;
    if (cmd >= 0xC0 && cmd <= 0xDF) return 3;
    if (cmd >= 0xE0) return 4;
    return 0;
}

void handleDataBlock(vgm_player_t* p, uint8_t btype, uint32_t raw_size, const uint8_t* block) {
    uint8_t chip_idx = (raw_size & 0x80000000u) ? 1 : 0;
    uint32_t bsize = raw_size & 0x7FFFFFFFu;
    if (block + bsize > p->data + p->size) return;

    if (btype == 0x00) {
        if (!p->data_blocks_parsed_once) {
            appendYm2612PcmBlock(p, block, bsize);
        }
    } else if (btype == 0x86 && bsize >= 8) {
        // YMZ280B ROM/RAM zero-copy mapping
        uint32_t rom_size = read_le32(block);
        uint32_t start_addr = read_le32(block + 4);
        uint32_t payload_len = bsize - 8;
        if (chip_idx < 2 && p->ymz280b_active[chip_idx]) {
            ymz280b_write_rom(
                static_cast<UINT8>(p->ymz_base_id + chip_idx),
                rom_size ? rom_size : (start_addr + payload_len),
                start_addr,
                payload_len,
                block + 8);
        }
    }
}

void scanStreamLayout(vgm_player_t* p, bool detect_chips, bool map_blocks) {
    size_t scan_pos = p->data_start;
    bool found_pcm_block = false;

    while (scan_pos < p->size) {
        uint8_t cmd = p->data[scan_pos++];
        if (cmd == 0x66) break;

        if (cmd >= 0x70 && cmd <= 0x8F) {
            continue;
        }

        switch (cmd) {
            case 0x4F:
            case 0x50:
                if (detect_chips) p->meta.has_sn76489 = true;
                scan_pos += 1;
                break;
            case 0x51:
                if (detect_chips) p->meta.has_ym2413 = true;
                scan_pos += 2;
                break;
            case 0x52:
            case 0x53:
                if (detect_chips) p->meta.has_ym2612 = true;
                scan_pos += 2;
                break;
            case 0x54:
                if (detect_chips) p->meta.has_ym2151 = true;
                scan_pos += 2;
                break;
            case 0x55:
            case 0x5D:
                if (detect_chips) p->meta.has_ymz280b = true;
                scan_pos += 2;
                break;
            case 0xAD:
                if (detect_chips) {
                    p->meta.has_ymz280b = true;
                    p->meta.has_ymz280b_dual = true;
                }
                scan_pos += 2;
                break;
            case 0xA0:
                if (detect_chips) p->meta.has_ay8910 = true;
                scan_pos += 2;
                break;
            case 0xB3:
                if (detect_chips) p->meta.has_gb_dmg = true;
                scan_pos += 2;
                break;
            case 0xB4:
                if (detect_chips) p->meta.has_nes_apu = true;
                scan_pos += 2;
                break;
            case 0x61:
                scan_pos += 2;
                break;
            case 0x62:
            case 0x63:
                break;
            case 0x67:
                if (scan_pos + 6 <= p->size && p->data[scan_pos] == 0x66) {
                    scan_pos++; // 0x66
                    uint8_t btype = p->data[scan_pos++];
                    uint32_t raw_sz = read_le32(p->data + scan_pos);
                    scan_pos += 4;
                    uint32_t bsz = raw_sz & 0x7FFFFFFFu;
                    if (scan_pos + bsz <= p->size) {
                        if (detect_chips) {
                            if (btype == 0x00) p->meta.has_ym2612 = true;
                            else if (btype == 0x86) {
                                p->meta.has_ymz280b = true;
                                if (raw_sz & 0x80000000u) p->meta.has_ymz280b_dual = true;
                            }
                        }
                        if (map_blocks) {
                            if (btype == 0x00) found_pcm_block = true;
                            handleDataBlock(p, btype, raw_sz, p->data + scan_pos);
                        }
                        scan_pos += bsz;
                    } else {
                        scan_pos = p->size;
                    }
                } else {
                    scan_pos = p->size;
                }
                break;
            case 0x68: scan_pos += 11; break;
            case 0x90: scan_pos += 4; break;
            case 0x91: scan_pos += 4; break;
            case 0x92: scan_pos += 5; break;
            case 0x93: scan_pos += 10; break;
            case 0x94: scan_pos += 1; break;
            case 0x95: scan_pos += 4; break;
            case 0xE0: scan_pos += 4; break;
            default:
                scan_pos += unknownCommandExtraBytes(cmd);
                break;
        }
    }

    if (map_blocks && found_pcm_block) {
        p->data_blocks_parsed_once = true;
    }
}

void resetPlaybackState(vgm_player_t* p, bool keep_mutes) {
    if (!keep_mutes) {
        p->mute_ym2612 = 0;
        p->mute_sn76489 = 0;
        p->mute_ym2151 = 0;
        p->mute_ymz280b[0] = p->mute_ymz280b[1] = 0;
        p->mute_gb = 0;
        p->mute_nes = 0;
        p->mute_opll = 0;
        p->mute_ay = 0;
    }
    p->pos = p->data_start;
    p->wait_samples = 0;
    p->wait_samples_acc = 0.0;
    p->rendered_samples = 0;
    p->meta.current_sample = 0;
    p->meta.loop_count = 0;
    p->ended = false;
    p->data_blocks_parsed_once = false;
    p->ym2612_pcm_direct = nullptr;
    p->ym2612_pcm_direct_size = 0;
    p->ym2612_pcm_bank.clear();
    p->pcm_blocks.clear();
    p->ym2612_pcm_pos = 0;
    p->dac_activity_latch = false;
    p->dac_last_sample = 0x80;
    for (auto& st : p->dac_streams) {
        st = DacStreamState{};
    }

    initChipsFromMeta(p);
    scanStreamLayout(p, false, true);
}

void addScaledWait(vgm_player_t* p, uint32_t vgm_samples_44k) {
    if (vgm_samples_44k == 0) return;
    double scale = static_cast<double>(p->sample_rate) / (44100.0 * p->tempo);
    p->wait_samples_acc += static_cast<double>(vgm_samples_44k) * scale;
    uint32_t int_wait = static_cast<uint32_t>(p->wait_samples_acc);
    p->wait_samples_acc -= static_cast<double>(int_wait);
    p->wait_samples += int_wait;
}

void handleDacStreamCommand(vgm_player_t* p, uint8_t cmd) {
    switch (cmd) {
        case 0x90: {
            if (p->pos + 4 > p->size) { p->pos = p->size; return; }
            uint8_t sid = p->data[p->pos++];
            uint8_t tt = p->data[p->pos++];
            uint8_t pp = p->data[p->pos++];
            uint8_t cc = p->data[p->pos++];
            if (sid < MAX_DAC_STREAMS) {
                auto& st = p->dac_streams[sid];
                st.configured = true;
                st.chip_type = tt;
                st.port = pp;
                st.reg = cc;
            }
            break;
        }
        case 0x91: {
            if (p->pos + 4 > p->size) { p->pos = p->size; return; }
            uint8_t sid = p->data[p->pos++];
            uint8_t db = p->data[p->pos++];
            uint8_t step_sz = p->data[p->pos++];
            uint8_t step_base = p->data[p->pos++];
            if (sid < MAX_DAC_STREAMS) {
                auto& st = p->dac_streams[sid];
                st.data_bank_id = db;
                st.step_size = (step_sz == 0) ? 1 : step_sz;
                st.step_base = step_base;
            }
            break;
        }
        case 0x92: {
            if (p->pos + 5 > p->size) { p->pos = p->size; return; }
            uint8_t sid = p->data[p->pos++];
            uint32_t freq = read_le32(p->data + p->pos);
            p->pos += 4;
            if (sid < MAX_DAC_STREAMS) {
                p->dac_streams[sid].frequency = freq;
            }
            break;
        }
        case 0x93: {
            if (p->pos + 10 > p->size) { p->pos = p->size; return; }
            uint8_t sid = p->data[p->pos++];
            uint32_t start_off = read_le32(p->data + p->pos); p->pos += 4;
            uint8_t length_mode = p->data[p->pos++];
            uint32_t data_len = read_le32(p->data + p->pos); p->pos += 4;
            if (sid < MAX_DAC_STREAMS) {
                auto& st = p->dac_streams[sid];
                size_t bank_sz = pcmBankSize(p);
                size_t start = std::min<size_t>(start_off + st.step_base, bank_sz);
                size_t end = bank_sz;
                if ((length_mode & 0x03) == 1) {
                    end = std::min(start + static_cast<size_t>(data_len) * st.step_size, bank_sz);
                } else if ((length_mode & 0x03) == 2 && st.frequency > 0) {
                    size_t samples_by_ms = static_cast<size_t>(
                        (static_cast<uint64_t>(data_len) * st.frequency) / 1000ULL);
                    end = std::min(start + samples_by_ms * st.step_size, bank_sz);
                } else if ((length_mode & 0x03) == 3) {
                    end = bank_sz;
                }
                st.loop = (length_mode & 0x80) != 0;
                st.start_pos = start;
                st.cur_pos = start;
                st.end_pos = end;
                st.phase_fp16 = 0;
                st.active = (start < end && st.frequency > 0);
            }
            break;
        }
        case 0x94: {
            if (p->pos + 1 > p->size) { p->pos = p->size; return; }
            uint8_t sid = p->data[p->pos++];
            if (sid == 0xFF) {
                for (auto& st : p->dac_streams) st.active = false;
            } else if (sid < MAX_DAC_STREAMS) {
                p->dac_streams[sid].active = false;
            }
            break;
        }
        case 0x95: {
            if (p->pos + 4 > p->size) { p->pos = p->size; return; }
            uint8_t sid = p->data[p->pos++];
            uint16_t block_id = read_le16(p->data + p->pos); p->pos += 2;
            uint8_t flags = p->data[p->pos++];
            if (sid < MAX_DAC_STREAMS && block_id < p->pcm_blocks.size()) {
                auto& st = p->dac_streams[sid];
                const auto& blk = p->pcm_blocks[block_id];
                size_t bank_sz = pcmBankSize(p);
                st.start_pos = std::min(blk.offset + st.step_base, blk.offset + blk.length);
                st.cur_pos = st.start_pos;
                st.end_pos = std::min(blk.offset + blk.length, bank_sz);
                st.loop = (flags & 0x01) != 0;
                st.phase_fp16 = 0;
                st.active = (st.cur_pos < st.end_pos && st.frequency > 0);
            }
            break;
        }
        default:
            break;
    }
}

void writeYm2612DacByte(vgm_player_t* p, uint8_t reg, uint8_t val) {
    if (!p->ym2612) return;
    YM2612_Write(p->ym2612, 0, reg);
    YM2612_Write(p->ym2612, 1, val);
    p->dac_last_sample = val;
    p->dac_activity_latch = true;
}

void advanceDacStreamsOneSample(vgm_player_t* p) {
    size_t bank_sz = pcmBankSize(p);
    if (!p->ym2612 || bank_sz == 0) return;

    const double sr = static_cast<double>(p->sample_rate) / p->tempo;
    for (auto& st : p->dac_streams) {
        if (!st.active || st.frequency == 0) continue;
        if (st.chip_type == 0x02 && st.cur_pos < st.end_pos) {
            uint32_t step_fp16 = static_cast<uint32_t>((static_cast<double>(st.frequency) * 65536.0) / sr);
            st.phase_fp16 += step_fp16;
            while (st.phase_fp16 >= 0x10000u && st.active) {
                st.phase_fp16 -= 0x10000u;
                uint8_t sample_byte = pcmBankByte(p, st.cur_pos);
                writeYm2612DacByte(p, st.reg, sample_byte);
                st.cur_pos += st.step_size;
                if (st.cur_pos >= st.end_pos) {
                    if (st.loop && st.start_pos < st.end_pos) {
                        st.cur_pos = st.start_pos;
                    } else {
                        st.active = false;
                    }
                }
            }
        }
    }
}

void stepCommands(vgm_player_t* p) {
    while (p->wait_samples == 0 && !p->ended) {
        if (p->pos >= p->size) {
            if (p->loop_pos > 0 && p->loop_pos < p->size) {
                p->pos = p->loop_pos;
                p->meta.loop_count++;
                p->data_blocks_parsed_once = true;
                continue;
            }
            p->ended = true;
            p->playing = false;
            return;
        }

        uint8_t cmd = p->data[p->pos++];

        if (cmd >= 0x70 && cmd <= 0x7F) {
            addScaledWait(p, static_cast<uint32_t>((cmd & 0x0F) + 1));
            continue;
        }
        if (cmd >= 0x80 && cmd <= 0x8F) {
            uint8_t byte = 0x80;
            size_t bank_sz = pcmBankSize(p);
            if (p->ym2612_pcm_pos < bank_sz) {
                byte = pcmBankByte(p, p->ym2612_pcm_pos++);
            }
            writeYm2612DacByte(p, 0x2A, byte);
            addScaledWait(p, static_cast<uint32_t>(cmd & 0x0F));
            continue;
        }

        switch (cmd) {
            case 0x4F: {
                if (p->pos < p->size) {
                    uint8_t dd = p->data[p->pos++];
                    if (p->sn76489_active) sn76489_write_stereo(&p->sn76489, dd);
                }
                break;
            }
            case 0x50: {
                if (p->pos < p->size) {
                    uint8_t dd = p->data[p->pos++];
                    if (p->sn76489_active) sn76489_write(&p->sn76489, dd);
                }
                break;
            }
            case 0x51: {
                if (p->pos + 2 <= p->size) {
                    uint8_t aa = p->data[p->pos++];
                    uint8_t dd = p->data[p->pos++];
                    if (p->opll) OPLL_writeReg(p->opll, aa, dd);
                } else {
                    p->pos = p->size;
                }
                break;
            }
            case 0x52:
            case 0x53: {
                if (p->pos + 2 <= p->size) {
                    uint8_t aa = p->data[p->pos++];
                    uint8_t dd = p->data[p->pos++];
                    if (p->ym2612) {
                        int port_off = (cmd == 0x52) ? 0 : 2;
                        YM2612_Write(p->ym2612, port_off, aa);
                        YM2612_Write(p->ym2612, port_off + 1, dd);
                        if (cmd == 0x52 && aa == 0x2A) {
                            p->dac_last_sample = dd;
                            p->dac_activity_latch = true;
                        }
                    }
                } else {
                    p->pos = p->size;
                }
                break;
            }
            case 0x54: {
                if (p->pos + 2 <= p->size) {
                    uint8_t aa = p->data[p->pos++];
                    uint8_t dd = p->data[p->pos++];
                    if (p->ym2151) ym2151_write_reg(p->ym2151, aa, dd);
                } else {
                    p->pos = p->size;
                }
                break;
            }
            case 0x55:
            case 0x5D:
            case 0xAD: {
                if (p->pos + 2 <= p->size) {
                    uint8_t aa = p->data[p->pos++];
                    uint8_t dd = p->data[p->pos++];
                    int chip = (cmd == 0xAD) ? 1 : 0;
                    if (p->ymz280b_active[chip]) {
                        UINT8 cid = static_cast<UINT8>(p->ymz_base_id + chip);
                        ymz280b_w(cid, 0, aa);
                        ymz280b_w(cid, 1, dd);
                    }
                } else {
                    p->pos = p->size;
                }
                break;
            }
            case 0x61: {
                if (p->pos + 2 <= p->size) {
                    uint16_t w = read_le16(p->data + p->pos);
                    p->pos += 2;
                    addScaledWait(p, w);
                } else {
                    p->pos = p->size;
                }
                break;
            }
            case 0x62:
                addScaledWait(p, 735);
                break;
            case 0x63:
                addScaledWait(p, 882);
                break;
            case 0x66: {
                if (p->loop_pos > 0 && p->loop_pos < p->size) {
                    p->pos = p->loop_pos;
                    p->meta.loop_count++;
                    p->data_blocks_parsed_once = true;
                } else {
                    p->ended = true;
                    p->playing = false;
                    return;
                }
                break;
            }
            case 0x67: {
                if (p->pos + 6 <= p->size && p->data[p->pos] == 0x66) {
                    p->pos++;
                    uint8_t btype = p->data[p->pos++];
                    uint32_t raw_sz = read_le32(p->data + p->pos);
                    p->pos += 4;
                    uint32_t bsz = raw_sz & 0x7FFFFFFFu;
                    if (p->pos + bsz <= p->size) {
                        handleDataBlock(p, btype, raw_sz, p->data + p->pos);
                        p->pos += bsz;
                    } else {
                        p->pos = p->size;
                    }
                } else {
                    p->pos = p->size;
                }
                break;
            }
            case 0x68: {
                if (p->pos + 11 <= p->size) {
                    p->pos += 11;
                } else {
                    p->pos = p->size;
                }
                break;
            }
            case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95:
                handleDacStreamCommand(p, cmd);
                break;
            case 0xA0: {
                if (p->pos + 2 <= p->size) {
                    uint8_t aa = p->data[p->pos++];
                    uint8_t dd = p->data[p->pos++];
                    if (p->ay_apu) {
                        uint8_t reg = aa & 0x0F;
                        p->ay_regs[reg] = dd;
                        p->ay_apu->write(0, reg, dd);
                    }
                } else {
                    p->pos = p->size;
                }
                break;
            }
            case 0xB3: {
                if (p->pos + 2 <= p->size) {
                    uint8_t aa = p->data[p->pos++];
                    uint8_t dd = p->data[p->pos++];
                    if (p->gb_apu && aa < 0x30) {
                        p->gb_regs[aa] = dd;
                        p->gb_apu->write_register(0, 0xFF10 + aa, dd);
                    }
                } else {
                    p->pos = p->size;
                }
                break;
            }
            case 0xB4: {
                if (p->pos + 2 <= p->size) {
                    uint8_t aa = p->data[p->pos++];
                    uint8_t dd = p->data[p->pos++];
                    if (p->nes_apu && aa < 0x20) {
                        p->nes_regs[aa] = dd;
                        p->nes_apu->write_register(0, 0x4000 + aa, dd);
                    }
                } else {
                    p->pos = p->size;
                }
                break;
            }
            case 0xE0: {
                if (p->pos + 4 <= p->size) {
                    p->ym2612_pcm_pos = read_le32(p->data + p->pos);
                    p->pos += 4;
                } else {
                    p->pos = p->size;
                }
                break;
            }
            default: {
                size_t skip = unknownCommandExtraBytes(cmd);
                if (p->pos + skip <= p->size) {
                    p->pos += skip;
                } else {
                    p->pos = p->size;
                }
                break;
            }
        }
    }
}

void renderChipsChunk(vgm_player_t* p, size_t step, int32_t* mix_L, int32_t* mix_R) {
    int n = static_cast<int>(step);

    if (p->ym2612) {
        std::memset(p->temp_L, 0, step * sizeof(int));
        std::memset(p->temp_R, 0, step * sizeof(int));
        int* ptrs[2] = {p->temp_L, p->temp_R};
        YM2612_Update(p->ym2612, ptrs, n);
        YM2612_DacAndTimers_Update(p->ym2612, ptrs, n);
        for (size_t i = 0; i < step; i++) {
            mix_L[i] += p->temp_L[i];
            mix_R[i] += p->temp_R[i];
        }
    }

    if (p->sn76489_active) {
        std::memset(p->blip_temp, 0, step * 2 * sizeof(int16_t));
        sn76489_update(&p->sn76489, p->blip_temp, n);
        for (size_t i = 0; i < step; i++) {
            mix_L[i] += p->blip_temp[i * 2];
            mix_R[i] += p->blip_temp[i * 2 + 1];
        }
    }

    if (p->ym2151) {
        std::memset(p->temp_L, 0, step * sizeof(int));
        std::memset(p->temp_R, 0, step * sizeof(int));
        SAMP* ptrs[2] = {p->temp_L, p->temp_R};
        ym2151_update_one(p->ym2151, ptrs, n);
        for (size_t i = 0; i < step; i++) {
            mix_L[i] += p->temp_L[i];
            mix_R[i] += p->temp_R[i];
        }
    }

    // YMZ280B: 16.16 fixed-point resampling & linear interpolation (zero FPU division)
    for (int chip = 0; chip < 2; chip++) {
        if (!p->ymz280b_active[chip] || p->ymz_internal_rate[chip] <= 0) continue;
        const UINT8 cid = static_cast<UINT8>(p->ymz_base_id + chip);
        const uint32_t step_fp16 = p->ymz_step_fp16[chip];
        for (size_t i = 0; i < step; i++) {
            p->ymz_phase_fp16[chip] += step_fp16;
            while (p->ymz_phase_fp16[chip] >= 0x10000u) {
                p->ymz_phase_fp16[chip] -= 0x10000u;
                p->ymz_prev[chip][0] = p->ymz_curr[chip][0];
                p->ymz_prev[chip][1] = p->ymz_curr[chip][1];
                stream_sample_t cur_l = 0, cur_r = 0;
                stream_sample_t* ptrs[2] = {&cur_l, &cur_r};
                ymz280b_update(cid, ptrs, 1);
                p->ymz_curr[chip][0] = cur_l;
                p->ymz_curr[chip][1] = cur_r;
            }
            const int32_t frac = static_cast<int32_t>(p->ymz_phase_fp16[chip] & 0xFFFFu);
            const int32_t inv = 65536 - frac;
            mix_L[i] += static_cast<int32_t>(
                (static_cast<int64_t>(p->ymz_prev[chip][0]) * inv +
                 static_cast<int64_t>(p->ymz_curr[chip][0]) * frac) >> 16);
            mix_R[i] += static_cast<int32_t>(
                (static_cast<int64_t>(p->ymz_prev[chip][1]) * inv +
                 static_cast<int64_t>(p->ymz_curr[chip][1]) * frac) >> 16);
        }
    }

    if (p->opll) {
        for (size_t i = 0; i < step; i++) {
            int32_t s = static_cast<int32_t>(OPLL_calc(p->opll));
            mix_L[i] += s;
            mix_R[i] += s;
        }
    }

    if (p->gb_apu && p->gb_buf) {
        uint32_t clk = (p->meta.clk_gb_dmg & 0x3FFFFFFFu);
        if (clk == 0) clk = 4194304;
        blip_time_t clocks = static_cast<blip_time_t>(
            (static_cast<uint64_t>(step) * clk) / p->sample_rate);
        if (clocks < 1) clocks = 1;
        p->gb_apu->end_frame(clocks);
        p->gb_buf->end_frame(clocks);
        long avail = p->gb_buf->samples_avail();
        long to_read = std::min<long>(avail, static_cast<long>(step * 2));
        if (to_read > 0) {
            long got = p->gb_buf->read_samples(p->blip_temp, to_read);
            long pairs = got / 2;
            for (long i = 0; i < pairs && i < n; i++) {
                mix_L[i] += p->blip_temp[i * 2];
                mix_R[i] += p->blip_temp[i * 2 + 1];
            }
        }
    }

    if (p->nes_apu && p->nes_buf) {
        uint32_t clk = (p->meta.clk_nes_apu & 0x3FFFFFFFu);
        if (clk == 0) clk = 1789773;
        blip_time_t clocks = static_cast<blip_time_t>(
            (static_cast<uint64_t>(step) * clk) / p->sample_rate);
        if (clocks < 1) clocks = 1;
        p->nes_apu->end_frame(clocks);
        p->nes_buf->end_frame(clocks);
        long avail = p->nes_buf->samples_avail();
        long to_read = std::min<long>(avail, static_cast<long>(step));
        if (to_read > 0) {
            long got = p->nes_buf->read_samples(p->blip_temp, to_read);
            for (long i = 0; i < got && i < n; i++) {
                mix_L[i] += p->blip_temp[i];
                mix_R[i] += p->blip_temp[i];
            }
        }
    }

    if (p->ay_apu && p->ay_buf) {
        uint32_t clk = (p->meta.clk_ay8910 & 0x3FFFFFFFu);
        if (clk == 0) clk = 1789773;
        blip_time_t clocks = static_cast<blip_time_t>(
            (static_cast<uint64_t>(step) * clk) / p->sample_rate);
        if (clocks < 1) clocks = 1;
        p->ay_apu->end_frame(clocks);
        p->ay_buf->end_frame(clocks);
        long avail = p->ay_buf->samples_avail();
        long to_read = std::min<long>(avail, static_cast<long>(step));
        if (to_read > 0) {
            long got = p->ay_buf->read_samples(p->blip_temp, to_read);
            for (long i = 0; i < got && i < n; i++) {
                mix_L[i] += p->blip_temp[i];
                mix_R[i] += p->blip_temp[i];
            }
        }
    }
}

uint32_t fadeGainQ8ForSample(vgm_player_t* p, uint64_t sample_idx) {
    if (p->loop_timeout_sec <= 0 || p->loop_pos == 0) return 256;
    uint64_t fade_start = static_cast<uint64_t>(p->loop_timeout_sec) * p->sample_rate;
    uint64_t fade_len = static_cast<uint64_t>(p->sample_rate) * 5ULL;
    if (sample_idx < fade_start) return 256;
    if (sample_idx >= fade_start + fade_len) {
        p->ended = true;
        p->playing = false;
        return 0;
    }
    uint64_t rem = (fade_start + fade_len) - sample_idx;
    return static_cast<uint32_t>((rem * 256ULL) / fade_len);
}

} // namespace

extern "C" {

vgm_player_t* vgm_player_create_ex(uint32_t sample_rate, uint8_t ymz_base_id) {
    vgm_player_t* p = new vgm_player();
    p->sample_rate = (sample_rate > 0) ? sample_rate : 44100;
    p->ymz_base_id = ymz_base_id;
    return p;
}

vgm_player_t* vgm_player_create(uint32_t sample_rate) {
    return vgm_player_create_ex(sample_rate, 0);
}

void vgm_player_destroy(vgm_player_t* player) {
    if (!player) return;
    freeChips(player);
    delete player;
}

bool vgm_player_load(vgm_player_t* player, const uint8_t* data, size_t size) {
    if (!player || !data || size < 0x40) return false;
    if (std::memcmp(data, "Vgm ", 4) != 0) return false;

    freeChips(player);
    std::memset(&player->meta, 0, sizeof(player->meta));

    player->data = data;
    player->size = size;

    player->meta.version = read_le32(data + 0x08);
    uint32_t gd3_rel = read_le32(data + 0x14);
    player->meta.total_samples = read_le32(data + 0x18);
    uint32_t loop_rel = read_le32(data + 0x1C);
    player->meta.loop_samples = read_le32(data + 0x20);

    player->meta.total_seconds = static_cast<float>(player->meta.total_samples) / 44100.0f;
    player->meta.loop_seconds = static_cast<float>(player->meta.loop_samples) / 44100.0f;

    player->loop_pos = (loop_rel > 0 && (0x1C + loop_rel) < size) ? (0x1C + loop_rel) : 0;

    uint32_t data_rel = 0;
    if (player->meta.version >= 0x150) {
        data_rel = read_le32(data + 0x34);
    }
    player->data_start = (data_rel > 0) ? (0x34 + data_rel) : 0x40;
    if (player->data_start > size) player->data_start = 0x40;

    if (player->data_start > 0x100 && size > 0x107 &&
        data[0x100] == 0x67 && data[0x101] == 0x66) {
        uint64_t blk_sz = read_le32(data + 0x103) & 0x7FFFFFFFu;
        if (0x107ULL + blk_sz < size) {
            player->data_start = 0x100;
        }
    }

    // Header chip clocks
    player->meta.clk_sn76489 = read_le32(data + 0x0C);
    player->meta.has_sn76489 = (player->meta.clk_sn76489 & 0x3FFFFFFFu) != 0;

    player->meta.clk_ym2413 = read_le32(data + 0x10);
    player->meta.has_ym2413 = (player->meta.clk_ym2413 & 0x3FFFFFFFu) != 0;

    if (player->meta.version >= 0x110 && player->data_start >= 0x34) {
        player->meta.clk_ym2612 = read_le32(data + 0x2C);
        player->meta.has_ym2612 = (player->meta.clk_ym2612 & 0x3FFFFFFFu) != 0;

        player->meta.clk_ym2151 = read_le32(data + 0x30);
        player->meta.has_ym2151 = (player->meta.clk_ym2151 & 0x3FFFFFFFu) != 0;
    }

    if (player->meta.version >= 0x151 && player->data_start >= 0x6C && size >= 0x6C) {
        player->meta.clk_ymz280b = read_le32(data + 0x68);
        player->meta.has_ymz280b = (player->meta.clk_ymz280b & 0x3FFFFFFFu) != 0;
        player->meta.has_ymz280b_dual =
            player->meta.has_ymz280b && ((player->meta.clk_ymz280b & 0x40000000u) != 0);
    }

    if (player->meta.version >= 0x151 && player->data_start >= 0x78 && size >= 0x78) {
        player->meta.clk_ay8910 = read_le32(data + 0x74);
        player->meta.has_ay8910 = (player->meta.clk_ay8910 & 0x3FFFFFFFu) != 0;
    }

    if (player->meta.version >= 0x161 && player->data_start >= 0x84 && size >= 0x84) {
        player->meta.clk_gb_dmg = read_le32(data + 0x80);
        player->meta.has_gb_dmg = (player->meta.clk_gb_dmg & 0x3FFFFFFFu) != 0;
    }

    if (player->meta.version >= 0x161 && player->data_start >= 0x88 && size >= 0x88) {
        player->meta.clk_nes_apu = read_le32(data + 0x84);
        player->meta.has_nes_apu = (player->meta.clk_nes_apu & 0x3FFFFFFFu) != 0;
    }

    // Dynamic chip detection fallback from command stream
    scanStreamLayout(player, true, false);

    // Parse GD3 metadata
    if (gd3_rel > 0) {
        size_t gd3_off = 0x14 + gd3_rel;
        if (gd3_off + 12 <= size && std::memcmp(data + gd3_off, "Gd3 ", 4) == 0) {
            size_t str_off = gd3_off + 12;
            char f[11][256];
            for (int i = 0; i < 11; i++) {
                str_off = readUtf16LeToUtf8(data, size, str_off, f[i], sizeof(f[i]));
            }
            copyPreferredUtf8(player->meta.title, sizeof(player->meta.title), f[0], f[1]);
            copyPreferredUtf8(player->meta.game, sizeof(player->meta.game), f[2], f[3]);
            copyPreferredUtf8(player->meta.system, sizeof(player->meta.system), f[4], f[5]);
            copyPreferredUtf8(player->meta.author, sizeof(player->meta.author), f[6], f[7]);
            std::snprintf(player->meta.copyright, sizeof(player->meta.copyright), "%s", f[8]);
        }
    }

    resetPlaybackState(player, false);
    return true;
}

void vgm_player_start(vgm_player_t* player) {
    if (!player || !player->data) return;
    resetPlaybackState(player, true);
    player->playing = true;
    player->paused = false;
}

void vgm_player_stop(vgm_player_t* player) {
    if (!player) return;
    player->playing = false;
    player->paused = false;
}

void vgm_player_pause(vgm_player_t* player, bool pause) {
    if (!player) return;
    player->paused = pause;
}

bool vgm_player_is_playing(vgm_player_t* player) {
    return player && player->playing && !player->paused && !player->ended;
}

bool vgm_player_is_ended(vgm_player_t* player) {
    return !player || player->ended;
}

void vgm_player_set_tempo(vgm_player_t* player, double tempo) {
    if (!player) return;
    player->tempo = (tempo > 0.1 && tempo < 5.0) ? tempo : 1.0;
}

void vgm_player_set_loop_timeout(vgm_player_t* player, int seconds) {
    if (!player) return;
    player->loop_timeout_sec = (seconds > 0) ? seconds : 0;
}

bool vgm_player_seek(vgm_player_t* player, int target_ms) {
    if (!player || !player->data) return false;
    if (target_ms < 0) target_ms = 0;

    bool was_playing = player->playing;
    bool was_paused = player->paused;
    resetPlaybackState(player, true);

    uint64_t target_samples = (static_cast<uint64_t>(target_ms) * player->sample_rate) / 1000ULL;
    std::vector<int> ymz_dummy_L;
    std::vector<int> ymz_dummy_R;
    if (player->ymz280b_active[0] || player->ymz280b_active[1]) {
        ymz_dummy_L.resize(vgm_player::TEMP_CHUNK * 4);
        ymz_dummy_R.resize(vgm_player::TEMP_CHUNK * 4);
    }

    while (player->rendered_samples < target_samples && !player->ended) {
        if (player->wait_samples == 0) {
            stepCommands(player);
            if (player->ended) break;
        }
        uint64_t rem_target = target_samples - player->rendered_samples;
        size_t step = static_cast<size_t>(std::min<uint64_t>(
            rem_target,
            std::min<uint64_t>(player->wait_samples > 0 ? player->wait_samples : 1, vgm_player::TEMP_CHUNK)));

        bool any_dac_stream = false;
        for (const auto& st : player->dac_streams) {
            if (st.active) { any_dac_stream = true; break; }
        }
        if (any_dac_stream) {
            for (size_t i = 0; i < step; i++) {
                advanceDacStreamsOneSample(player);
            }
        }
        for (int chip = 0; chip < 2; chip++) {
            if (!player->ymz280b_active[chip] || player->ymz_internal_rate[chip] <= 0) continue;
            const UINT8 cid = static_cast<UINT8>(player->ymz_base_id + chip);
            const uint64_t exact_fp16 =
                static_cast<uint64_t>(step) * player->ymz_step_fp16[chip] + player->ymz_phase_fp16[chip];
            int int_steps = static_cast<int>(exact_fp16 >> 16);
            player->ymz_phase_fp16[chip] = static_cast<uint32_t>(exact_fp16 & 0xFFFFu);
            while (int_steps > 0) {
                int batch = std::min(int_steps, static_cast<int>(ymz_dummy_L.size()));
                stream_sample_t* ptrs[2] = {ymz_dummy_L.data(), ymz_dummy_R.data()};
                ymz280b_update(cid, ptrs, batch);
                int_steps -= batch;
            }
        }
        if (player->wait_samples >= step) {
            player->wait_samples -= static_cast<uint32_t>(step);
        } else {
            player->wait_samples = 0;
        }
        player->rendered_samples += step;
    }

    player->meta.current_sample = static_cast<uint32_t>(
        (player->rendered_samples * 44100ULL) / player->sample_rate);
    player->playing = was_playing && !player->ended;
    player->paused = was_paused;
    return true;
}

size_t vgm_player_render(vgm_player_t* player, int16_t* out_stereo, size_t frames) {
    if (!player || !out_stereo || frames == 0) return 0;
    std::memset(out_stereo, 0, frames * 2 * sizeof(int16_t));

    if (!player->playing || player->paused || player->ended || !player->data) {
        return frames;
    }

    size_t done = 0;
    while (done < frames && !player->ended) {
        if (player->wait_samples == 0) {
            stepCommands(player);
            if (player->ended) break;
        }

        size_t avail_wait = (player->wait_samples > 0) ? player->wait_samples : 1;
        size_t step = std::min(frames - done, std::min(avail_wait, vgm_player::TEMP_CHUNK));

        bool any_dac_stream = false;
        for (const auto& st : player->dac_streams) {
            if (st.active) { any_dac_stream = true; break; }
        }

        std::memset(player->mix_L, 0, step * sizeof(int32_t));
        std::memset(player->mix_R, 0, step * sizeof(int32_t));

        if (any_dac_stream) {
            for (size_t s = 0; s < step; s++) {
                advanceDacStreamsOneSample(player);
                renderChipsChunk(player, 1, &player->mix_L[s], &player->mix_R[s]);
            }
        } else {
            renderChipsChunk(player, step, player->mix_L, player->mix_R);
        }

        if (player->loop_timeout_sec <= 0 || player->loop_pos == 0) {
            for (size_t i = 0; i < step; i++) {
                out_stereo[(done + i) * 2 + 0] = clamp16(player->mix_L[i]);
                out_stereo[(done + i) * 2 + 1] = clamp16(player->mix_R[i]);
            }
        } else {
            for (size_t i = 0; i < step; i++) {
                int32_t fg_q8 = static_cast<int32_t>(fadeGainQ8ForSample(player, player->rendered_samples + i));
                out_stereo[(done + i) * 2 + 0] = clamp16((player->mix_L[i] * fg_q8) >> 8);
                out_stereo[(done + i) * 2 + 1] = clamp16((player->mix_R[i] * fg_q8) >> 8);
            }
        }

        if (player->wait_samples >= step) {
            player->wait_samples -= static_cast<uint32_t>(step);
        } else {
            player->wait_samples = 0;
        }
        player->rendered_samples += step;
        done += step;
    }

    double elapsed_44k = (static_cast<double>(player->rendered_samples) * 44100.0 * player->tempo) /
                         static_cast<double>(player->sample_rate);
    player->meta.current_sample = static_cast<uint32_t>(elapsed_44k);
    return frames;
}

void vgm_player_get_meta(vgm_player_t* player, vgm_meta_t* out_meta) {
    if (!player || !out_meta) return;
    *out_meta = player->meta;
}

int vgm_player_get_channel_count(vgm_player_t* player) {
    if (!player) return 0;
    int cnt = 0;
    if (player->ym2612) cnt += 7;
    if (player->sn76489_active) cnt += 4;
    if (player->ym2151) cnt += 8;
    for (int i = 0; i < 2; i++) {
        if (player->ymz280b_active[i]) cnt += 8;
    }
    if (player->opll) cnt += 9;
    if (player->gb_apu) cnt += 4;
    if (player->nes_apu) cnt += 5;
    if (player->ay_apu) cnt += 3;
    return cnt;
}

void vgm_player_set_channel_mute(vgm_player_t* player, int channel_index, bool muted) {
    if (!player || channel_index < 0) return;
    int idx = channel_index;

    if (player->ym2612) {
        if (idx < 7) {
            if (muted) player->mute_ym2612 |= static_cast<uint8_t>(1u << idx);
            else player->mute_ym2612 &= static_cast<uint8_t>(~(1u << idx));
            applyAllMutes(player);
            return;
        }
        idx -= 7;
    }
    if (player->sn76489_active) {
        if (idx < 4) {
            if (muted) player->mute_sn76489 |= static_cast<uint8_t>(1u << idx);
            else player->mute_sn76489 &= static_cast<uint8_t>(~(1u << idx));
            applyAllMutes(player);
            return;
        }
        idx -= 4;
    }
    if (player->ym2151) {
        if (idx < 8) {
            if (muted) player->mute_ym2151 |= static_cast<uint8_t>(1u << idx);
            else player->mute_ym2151 &= static_cast<uint8_t>(~(1u << idx));
            applyAllMutes(player);
            return;
        }
        idx -= 8;
    }
    for (int chip = 0; chip < 2; chip++) {
        if (player->ymz280b_active[chip]) {
            if (idx < 8) {
                if (muted) player->mute_ymz280b[chip] |= static_cast<uint8_t>(1u << idx);
                else player->mute_ymz280b[chip] &= static_cast<uint8_t>(~(1u << idx));
                applyAllMutes(player);
                return;
            }
            idx -= 8;
        }
    }
    if (player->opll) {
        if (idx < 9) {
            if (muted) player->mute_opll |= (1u << idx);
            else player->mute_opll &= ~(1u << idx);
            applyAllMutes(player);
            return;
        }
        idx -= 9;
    }
    if (player->gb_apu) {
        if (idx < 4) {
            if (muted) player->mute_gb |= static_cast<uint8_t>(1u << idx);
            else player->mute_gb &= static_cast<uint8_t>(~(1u << idx));
            applyAllMutes(player);
            return;
        }
        idx -= 4;
    }
    if (player->nes_apu) {
        if (idx < 5) {
            if (muted) player->mute_nes |= static_cast<uint8_t>(1u << idx);
            else player->mute_nes &= static_cast<uint8_t>(~(1u << idx));
            applyAllMutes(player);
            return;
        }
        idx -= 5;
    }
    if (player->ay_apu) {
        if (idx < 3) {
            if (muted) player->mute_ay |= static_cast<uint8_t>(1u << idx);
            else player->mute_ay &= static_cast<uint8_t>(~(1u << idx));
            applyAllMutes(player);
            return;
        }
        idx -= 3;
    }
}

void vgm_player_set_channel_volume(vgm_player_t* player, int channel_index, float volume) {
    if (!player || channel_index < 0) return;
    if (volume < 0.0f) volume = 0.0f;
    if (volume > 1.0f) volume = 1.0f;
    int q8 = static_cast<int>(volume * 256.0f + 0.5f);
    if (q8 < 0) q8 = 0;
    if (q8 > 256) q8 = 256;
    int idx = channel_index;

    if (player->ym2612) {
        if (idx < 7) {
            YM2612_SetChannelGain(player->ym2612, idx, q8);
            return;
        }
        idx -= 7;
    }
    if (player->sn76489_active) {
        if (idx < 4) {
            sn76489_set_channel_gain(&player->sn76489, idx, q8);
            return;
        }
        idx -= 4;
    }
    if (player->ym2151) {
        if (idx < 8) {
            ym2151_set_channel_gain(player->ym2151, idx, q8);
            return;
        }
        idx -= 8;
    }
    for (int chip = 0; chip < 2; chip++) {
        if (player->ymz280b_active[chip]) {
            if (idx < 8) {
                ymz280b_set_channel_gain(static_cast<UINT8>(player->ymz_base_id + chip), idx, q8);
                return;
            }
            idx -= 8;
        }
    }
    if (player->opll) {
        if (idx < 9) {
            OPLL_setChannelGain(player->opll, idx, q8);
            return;
        }
        idx -= 9;
    }
    if (player->gb_apu) {
        if (idx < 4) {
            player->gb_apu->set_osc_gain(idx, static_cast<double>(volume));
            return;
        }
        idx -= 4;
    }
    if (player->nes_apu) {
        if (idx < 5) {
            player->nes_apu->set_osc_gain(idx, static_cast<double>(volume));
            return;
        }
        idx -= 5;
    }
    if (player->ay_apu) {
        if (idx < 3) {
            player->ay_apu->set_osc_gain(idx, static_cast<double>(volume));
            return;
        }
        idx -= 3;
    }
}

} // extern "C"

void vgm_player_extract_channels(
    vgm_player_t* player,
    std::vector<ChannelInfo>& out_channels,
    const std::string& chip_prefix) {
    if (!player) return;

    auto prefChip = [&](const std::string& name) -> std::string {
        return chip_prefix.empty() ? name : (chip_prefix + name);
    };

    // 1. YM2612 (FM 1..6 + DAC)
    if (player->ym2612) {
        uint32_t clk = (player->meta.clk_ym2612 & 0x3FFFFFFFu);
        if (clk == 0) clk = 7670453;
        for (int c = 0; c < 6; c++) {
            const channel_& ch = player->ym2612->CHANNEL[c];
            ChannelInfo ci;
            ci.chip = prefChip("YM2612");
            ci.name = "FM " + std::to_string(c + 1);
            ci.channelType = c;
            ci.is_muted = (player->mute_ym2612 & (1u << c)) != 0;

            bool carrier_on = false;
            int best_env = 8192;
            for (int s = 0; s < 4; s++) {
                if (ym2612IsCarrierSlot(ch.ALGO, s)) {
                    int ecnt_hi = ch.SLOT[s].Ecnt >> 16;
                    if (ch.SLOT[s].Ecurp != 3 || ecnt_hi < 7200) {
                        carrier_on = true;
                        best_env = std::min(best_env, ecnt_hi);
                    }
                }
            }
            if (c == 5 && player->ym2612->DAC) {
                carrier_on = false;
            }
            if (carrier_on && ch.FNUM[0] > 0) {
                float freq = static_cast<float>(
                    (static_cast<double>(ch.FNUM[0]) * static_cast<double>(clk)) /
                    (144.0 * static_cast<double>(1u << (21 - ch.FOCT[0]))));
                int key = freqToNoteIndex(freq);
                if (key >= 0) {
                    ci.active = true;
                    ci.freq = freq;
                    ci.noteIndex = key;
                    int norm_env = (best_env >= 4096) ? (best_env - 4096) : 0;
                    int vol = 15 - (norm_env * 15 / 4096);
                    ci.volume = std::max(2, std::min(15, vol));
                }
            }
            out_channels.push_back(ci);
        }

        ChannelInfo dac_ci;
        dac_ci.chip = prefChip("YM2612");
        dac_ci.name = "DAC";
        dac_ci.channelType = 6;
        dac_ci.is_muted = (player->mute_ym2612 & (1u << 6)) != 0;
        bool stream_active = false;
        for (const auto& st : player->dac_streams) {
            if (st.active) { stream_active = true; break; }
        }
        if (player->ym2612->DAC && (stream_active || player->dac_activity_latch)) {
            dac_ci.active = true;
            dac_ci.noteIndex = 36;
            int amp = std::abs(player->dac_last_sample - 0x80) * 15 / 128;
            dac_ci.volume = std::max(4, std::min(15, amp));
        }
        player->dac_activity_latch = false;
        out_channels.push_back(dac_ci);
    }

    // 2. SN76489 (Tone1..3 + Noise)
    if (player->sn76489_active) {
        static const char* sn_names[4] = {"PSG1", "PSG2", "PSG3", "Noise"};
        for (int c = 0; c < 4; c++) {
            ChannelInfo ci;
            ci.chip = prefChip("SN76489");
            ci.name = sn_names[c];
            ci.channelType = (c == 3) ? 3 : c;
            ci.is_muted = (player->mute_sn76489 & (1u << c)) != 0;

            int attn = player->sn76489.registers[c * 2 + 1] & 0x0F;
            int vol = 15 - attn;
            if (vol > 0) {
                if (c < 3) {
                    int div = player->sn76489.registers[c * 2] & 0x3FF;
                    if (div > 0) {
                        float freq = static_cast<float>(player->sn76489.clock) / (32.0f * static_cast<float>(div));
                        int key = freqToNoteIndex(freq);
                        if (key >= 0) {
                            ci.active = true;
                            ci.freq = freq;
                            ci.noteIndex = key;
                            ci.volume = vol;
                        }
                    }
                } else {
                    ci.active = true;
                    ci.noteIndex = 34 + ((player->sn76489.registers[6] & 0x03) * 4);
                    ci.volume = vol;
                }
            }
            out_channels.push_back(ci);
        }
    }

    // 3. YM2151 (8ch FM)
    if (player->ym2151) {
        for (int c = 0; c < 8; c++) {
            ChannelInfo ci;
            ci.chip = prefChip("YM2151");
            ci.name = "OPM " + std::to_string(c + 1);
            ci.channelType = c;
            ci.is_muted = (player->mute_ym2151 & (1u << c)) != 0;

            float freq = 0.0f;
            int vol = 0, active = 0;
            ym2151_get_channel_info(player->ym2151, c, &freq, &vol, &active);
            if (active && vol > 0) {
                int key = freqToNoteIndex(freq);
                if (key >= 0) {
                    ci.active = true;
                    ci.freq = freq;
                    ci.noteIndex = key;
                    ci.volume = vol;
                }
            }
            out_channels.push_back(ci);
        }
    }

    // 4. YMZ280B (8ch x 1 or 2)
    for (int chip = 0; chip < 2; chip++) {
        if (!player->ymz280b_active[chip]) continue;
        std::string chip_label = player->ymz280b_active[1]
            ? ("YMZ280B#" + std::to_string(chip + 1))
            : "YMZ280B";
        UINT8 cid = static_cast<UINT8>(player->ymz_base_id + chip);
        for (int v = 0; v < 8; v++) {
            ChannelInfo ci;
            ci.chip = prefChip(chip_label);
            ci.name = "PCM " + std::to_string(v + 1);
            ci.channelType = v;
            ci.is_muted = (player->mute_ymz280b[chip] & (1u << v)) != 0;

            float freq = 0.0f;
            int vol = 0, active = 0;
            ymz280b_get_voice_info(cid, v, &freq, &vol, &active);
            if (active && vol > 0) {
                int key = freqToNoteIndex(freq);
                if (key < 0) key = 36 + v;
                ci.active = true;
                ci.freq = freq;
                ci.noteIndex = key;
                ci.volume = vol;
            }
            out_channels.push_back(ci);
        }
    }

    // 5. YM2413 (9ch FM)
    if (player->opll) {
        uint32_t clk = (player->meta.clk_ym2413 & 0x3FFFFFFFu);
        if (clk == 0) clk = 3579545;
        for (int c = 0; c < 9; c++) {
            ChannelInfo ci;
            ci.chip = prefChip("YM2413");
            ci.name = "OPLL " + std::to_string(c + 1);
            ci.channelType = c;
            ci.is_muted = (player->mute_opll & (1u << c)) != 0;

            if (player->opll->key_status[c]) {
                int fnum = player->opll->reg[0x10 + c] | ((player->opll->reg[0x20 + c] & 0x01) << 8);
                int blk = (player->opll->reg[0x20 + c] >> 1) & 0x07;
                if (fnum > 0) {
                    float freq = static_cast<float>(
                        (static_cast<double>(clk) / 72.0) * static_cast<double>(fnum) /
                        static_cast<double>(1u << (19 - blk)));
                    int key = freqToNoteIndex(freq);
                    if (key >= 0) {
                        ci.active = true;
                        ci.freq = freq;
                        ci.noteIndex = key;
                        int att = player->opll->reg[0x30 + c] & 0x0F;
                        ci.volume = std::max(2, 15 - att);
                    }
                }
            }
            out_channels.push_back(ci);
        }
    }

    // 6. Game Boy DMG
    if (player->gb_apu) {
        static const char* gb_names[4] = {"Pulse1", "Pulse2", "Wave", "Noise"};
        uint32_t clk = (player->meta.clk_gb_dmg & 0x3FFFFFFFu);
        if (clk == 0) clk = 4194304;
        int nr52 = player->gb_apu->read_register(0, 0xFF26);
        for (int c = 0; c < Gb_Apu::osc_count; c++) {
            ChannelInfo ci;
            ci.chip = prefChip("GB DMG");
            ci.name = gb_names[c];
            ci.channelType = c;
            ci.is_muted = (player->mute_gb & (1u << c)) != 0;

            bool ch_enabled = (nr52 & (1 << c)) != 0;
            if (ch_enabled) {
                int base = c * 5;
                int vol = 0;
                if (c == 2) {
                    bool dac_on = (player->gb_regs[base] & 0x80) != 0;
                    int lvl = (player->gb_regs[base + 2] >> 5) & 3;
                    if (dac_on && lvl > 0) vol = 16 - lvl * 4;
                } else {
                    if ((player->gb_regs[base + 2] & 0xF8) != 0) {
                        vol = (player->gb_regs[base + 2] >> 4) & 0x0F;
                        if (vol == 0 && (player->gb_regs[base + 2] & 0x08)) vol = 8;
                    }
                }
                if (vol > 0) {
                    if (c < 3) {
                        int raw_freq = player->gb_regs[base + 3] | ((player->gb_regs[base + 4] & 0x07) << 8);
                        if (raw_freq < 2048) {
                            float divisor = (c == 2) ? 64.0f : 32.0f;
                            float freq = static_cast<float>(clk) / (divisor * static_cast<float>(2048 - raw_freq));
                            int key = freqToNoteIndex(freq);
                            if (key >= 0) {
                                ci.active = true;
                                ci.freq = freq;
                                ci.noteIndex = key;
                                ci.volume = std::max(1, std::min(15, vol));
                            }
                        }
                    } else {
                        ci.active = true;
                        ci.noteIndex = 36 + (player->gb_regs[base + 3] & 0x0F);
                        ci.volume = std::max(1, std::min(15, vol));
                    }
                }
            }
            out_channels.push_back(ci);
        }
    }

    // 7. NES APU
    if (player->nes_apu) {
        static const char* nes_names[5] = {"Pulse1", "Pulse2", "Triangle", "Noise", "DMC"};
        uint32_t clk = (player->meta.clk_nes_apu & 0x3FFFFFFFu);
        if (clk == 0) clk = 1789773;
        uint8_t status = player->nes_regs[0x15];
        for (int c = 0; c < Nes_Apu::osc_count; c++) {
            ChannelInfo ci;
            ci.chip = prefChip("2A03");
            ci.name = nes_names[c];
            ci.channelType = c;
            ci.is_muted = (player->mute_nes & (1u << c)) != 0;

            bool enabled = (status & (1u << c)) != 0;
            if (enabled) {
                if (c < 2) {
                    int base = c * 4;
                    int timer = player->nes_regs[base + 2] | ((player->nes_regs[base + 3] & 7) << 8);
                    int vol = player->nes_regs[base] & 0x0F;
                    bool const_vol = (player->nes_regs[base] & 0x10) != 0;
                    if (!const_vol) {
                        auto& osc = (c == 0) ? player->nes_apu->get_square1() : player->nes_apu->get_square2();
                        vol = osc.volume();
                    }
                    if (timer >= 8 && vol > 0) {
                        float freq = static_cast<float>(clk) / (16.0f * static_cast<float>(timer + 1));
                        int key = freqToNoteIndex(freq);
                        if (key >= 0) {
                            ci.active = true;
                            ci.freq = freq;
                            ci.noteIndex = key;
                            ci.volume = vol;
                        }
                    }
                } else if (c == 2) {
                    int timer = player->nes_regs[0x0A] | ((player->nes_regs[0x0B] & 7) << 8);
                    if (timer >= 2 && (player->nes_regs[0x08] & 0x7F) > 0) {
                        float freq = static_cast<float>(clk) / (32.0f * static_cast<float>(timer + 1));
                        int key = freqToNoteIndex(freq);
                        if (key >= 0) {
                            ci.active = true;
                            ci.freq = freq;
                            ci.noteIndex = key;
                            ci.volume = 15;
                        }
                    }
                } else if (c == 3) {
                    int vol = player->nes_regs[0x0C] & 0x0F;
                    bool const_vol = (player->nes_regs[0x0C] & 0x10) != 0;
                    if (!const_vol) {
                        vol = player->nes_apu->get_noise().volume();
                    }
                    if (vol > 0) {
                        ci.active = true;
                        ci.noteIndex = 36 + (player->nes_regs[0x0E] & 0x0F);
                        ci.volume = vol;
                    }
                } else {
                    ci.active = true;
                    ci.noteIndex = 30;
                    ci.volume = 12;
                }
            }
            out_channels.push_back(ci);
        }
    }

    // 8. AY-3-8910
    if (player->ay_apu) {
        uint32_t clk = (player->meta.clk_ay8910 & 0x3FFFFFFFu);
        if (clk == 0) clk = 1789773;
        for (int c = 0; c < Ay_Apu::osc_count; c++) {
            ChannelInfo ci;
            ci.chip = prefChip("AY8910");
            ci.name = "PSG " + std::to_string(c + 1);
            ci.channelType = c;
            ci.is_muted = (player->mute_ay & (1u << c)) != 0;

            int period = player->ay_regs[c * 2] | ((player->ay_regs[c * 2 + 1] & 0x0F) << 8);
            int amp = player->ay_regs[8 + c] & 0x1F;
            int vol = (amp & 0x10) ? 12 : (amp & 0x0F);
            bool tone_on = (player->ay_regs[7] & (1u << c)) == 0;
            if (vol > 0 && tone_on && period > 0) {
                float freq = static_cast<float>(clk) / (16.0f * static_cast<float>(period));
                int key = freqToNoteIndex(freq);
                if (key >= 0) {
                    ci.active = true;
                    ci.freq = freq;
                    ci.noteIndex = key;
                    ci.volume = vol;
                }
            }
            out_channels.push_back(ci);
        }
    }
}
