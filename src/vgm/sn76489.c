#include "sn76489.h"
#include <string.h>

#define NOISE_FEEDBACK_WHITE    0x0009 // bits 0 and 3
#define NOISE_FEEDBACK_PERIODIC 0x0001 // bit 0 only

void sn76489_init(sn76489_t* chip, uint32_t clock, uint32_t sample_rate) {
    memset(chip, 0, sizeof(sn76489_t));
    chip->clock = clock;
    chip->sample_rate = sample_rate;

    // Generate volume attenuation table (2dB steps)
    // 0 = 0dB (max), 15 = -infinity (mute)
    double out = 4000.0;
    for (int i = 0; i < 15; i++) {
        chip->vol_table[i] = (int16_t)(out + 0.5);
        out *= 0.7943282347242815; // 10^(-2/20) = -2dB
    }
    chip->vol_table[15] = 0;
    for (int i = 0; i < 4; i++) {
        chip->ch_gain_q8[i] = 256;
    }

    sn76489_reset(chip);
}

void sn76489_set_channel_gain(sn76489_t* chip, int ch, int q8) {
    if (!chip || ch < 0 || ch >= 4) return;
    if (q8 < 0) q8 = 0;
    if (q8 > 256) q8 = 256;
    chip->ch_gain_q8[ch] = (uint16_t)q8;
}

void sn76489_reset(sn76489_t* chip) {
    for (int i = 0; i < 4; i++) {
        chip->registers[i * 2] = 0;     // Tone / Noise freq
        chip->registers[i * 2 + 1] = 15; // Attenuation (mute)
        chip->period[i] = 16;
        chip->count[i] = 0;
        chip->output[i] = 0;
    }
    chip->latched_register = 0;
    chip->noise_shift_register = 0x8000;
    chip->stereo = 0xFF;
}

void sn76489_write(sn76489_t* chip, uint8_t data) {
    if (data & 0x80) {
        // Latch + Data byte
        uint8_t r = (data >> 4) & 0x07;
        chip->latched_register = r;
        if (r & 1) {
            // Volume
            chip->registers[r] = data & 0x0F;
        } else {
            // Frequency low 4 bits
            if (r == 6) {
                // Noise register
                chip->registers[r] = data & 0x07;
                chip->noise_shift_register = 0x8000;
            } else {
                chip->registers[r] = (chip->registers[r] & 0x3F0) | (data & 0x0F);
                chip->period[r >> 1] = chip->registers[r] ? chip->registers[r] : 0x400;
            }
        }
    } else {
        // Data byte
        uint8_t r = chip->latched_register;
        if (r & 1) {
            // Volume
            chip->registers[r] = data & 0x0F;
        } else {
            if (r == 6) {
                chip->registers[r] = data & 0x07;
                chip->noise_shift_register = 0x8000;
            } else {
                chip->registers[r] = (chip->registers[r] & 0x0F) | ((data & 0x3F) << 4);
                chip->period[r >> 1] = chip->registers[r] ? chip->registers[r] : 0x400;
            }
        }
    }
}

void sn76489_write_stereo(sn76489_t* chip, uint8_t data) {
    chip->stereo = data;
}

void sn76489_update(sn76489_t* chip, int16_t* buffer, int samples) {
    // Clock per sample: (clock / 16) / sample_rate
    // Using 16.16 fixed point
    uint32_t step = ((uint64_t)chip->clock << 12) / chip->sample_rate; // 1/16 internal divider factored in: <<16 / 16 = <<12

    for (int s = 0; s < samples; s++) {
        // Update Tone Channels (0, 1, 2)
        for (int ch = 0; ch < 3; ch++) {
            chip->count[ch] += step;
            uint32_t p = (uint32_t)chip->period[ch] << 16;
            if (p < 0x10000) p = 0x10000;
            while (chip->count[ch] >= p) {
                chip->count[ch] -= p;
                chip->output[ch] ^= 1;
            }
        }

        // Update Noise Channel (3)
        uint32_t noise_period;
        switch (chip->registers[6] & 0x03) {
            case 0: noise_period = 0x10 << 16; break;
            case 1: noise_period = 0x20 << 16; break;
            case 2: noise_period = 0x40 << 16; break;
            case 3: noise_period = (uint32_t)chip->period[2] << 16; break;
        }
        if (noise_period < 0x10000) noise_period = 0x10000;

        chip->count[3] += step;
        while (chip->count[3] >= noise_period) {
            chip->count[3] -= noise_period;
            chip->output[3] ^= 1;
            if (chip->output[3]) {
                uint16_t feedback;
                if (chip->registers[6] & 0x04) {
                    // White noise
                    feedback = ((chip->noise_shift_register & 0x0001) ^ ((chip->noise_shift_register >> 3) & 0x0001)) & 1;
                } else {
                    // Periodic noise
                    feedback = chip->noise_shift_register & 1;
                }
                chip->noise_shift_register = (chip->noise_shift_register >> 1) | (feedback << 15);
            }
        }

        int32_t left = 0;
        int32_t right = 0;

        // Tone channels
        for (int ch = 0; ch < 3; ch++) {
            if (chip->output[ch] && !(chip->mute_mask & (1 << ch))) {
                int16_t v = (int16_t)(((int32_t)chip->vol_table[chip->registers[ch * 2 + 1] & 0x0F] * chip->ch_gain_q8[ch]) >> 8);
                // Check GameGear stereo mask: high nibble = Left (ch3, ch2, ch1, ch0), low nibble = Right
                if (chip->stereo & (0x10 << ch)) left += v;
                if (chip->stereo & (0x01 << ch)) right += v;
            }
        }

        // Noise channel
        if ((chip->noise_shift_register & 1) && !(chip->mute_mask & (1 << 3))) {
            int16_t v = (int16_t)(((int32_t)chip->vol_table[chip->registers[7] & 0x0F] * chip->ch_gain_q8[3]) >> 8);
            if (chip->stereo & 0x80) left += v;
            if (chip->stereo & 0x08) right += v;
        }

        // Accumulate into buffer (Stereo 16-bit)
        buffer[s * 2]     += (int16_t)left;
        buffer[s * 2 + 1] += (int16_t)right;
    }
}
