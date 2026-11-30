#ifndef SN76489_H
#define SN76489_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t clock;
    uint32_t sample_rate;
    uint32_t step;

    // Registers
    uint16_t registers[8];
    uint8_t  latched_register;
    uint16_t noise_shift_register;
    uint8_t  stereo; // GameGear stereo mask (0xFF default)

    // Channel state
    int32_t  period[4];
    int32_t  count[4];
    int32_t  output[4];

    // Volume table
    int16_t  vol_table[16];
    uint8_t  mute_mask;
    uint16_t ch_gain_q8[4];
} sn76489_t;

void sn76489_init(sn76489_t* chip, uint32_t clock, uint32_t sample_rate);
void sn76489_reset(sn76489_t* chip);
void sn76489_write(sn76489_t* chip, uint8_t data);
void sn76489_write_stereo(sn76489_t* chip, uint8_t data);
void sn76489_set_channel_gain(sn76489_t* chip, int ch, int q8);
void sn76489_update(sn76489_t* chip, int16_t* buffer, int samples);

#ifdef __cplusplus
}
#endif

#endif // SN76489_H
