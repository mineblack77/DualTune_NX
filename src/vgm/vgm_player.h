#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#include <string>
#include <vector>
#include "../Common.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char title[256];
    char game[256];
    char author[256];
    char system[256];
    char copyright[256];
    uint32_t version;
    uint32_t total_samples;
    uint32_t loop_samples;
    uint32_t current_sample;
    float total_seconds;
    float loop_seconds;
    uint32_t loop_count;

    bool has_ym2612;
    bool has_sn76489;
    bool has_ym2151;
    bool has_ymz280b;
    bool has_ymz280b_dual;
    bool has_gb_dmg;
    bool has_nes_apu;
    bool has_ym2413;
    bool has_ay8910;

    uint32_t clk_ym2612;
    uint32_t clk_sn76489;
    uint32_t clk_ym2151;
    uint32_t clk_ymz280b;
    uint32_t clk_gb_dmg;
    uint32_t clk_nes_apu;
    uint32_t clk_ym2413;
    uint32_t clk_ay8910;
} vgm_meta_t;

typedef struct vgm_player vgm_player_t;

vgm_player_t* vgm_player_create_ex(uint32_t sample_rate, uint8_t ymz_base_id);
vgm_player_t* vgm_player_create(uint32_t sample_rate);
void vgm_player_destroy(vgm_player_t* player);

bool vgm_player_load(vgm_player_t* player, const uint8_t* data, size_t size);
void vgm_player_start(vgm_player_t* player);
void vgm_player_stop(vgm_player_t* player);
void vgm_player_pause(vgm_player_t* player, bool pause);
bool vgm_player_is_playing(vgm_player_t* player);
bool vgm_player_is_ended(vgm_player_t* player);

void vgm_player_set_tempo(vgm_player_t* player, double tempo);
void vgm_player_set_loop_timeout(vgm_player_t* player, int seconds);
bool vgm_player_seek(vgm_player_t* player, int target_ms);

size_t vgm_player_render(vgm_player_t* player, int16_t* out_stereo, size_t frames);
void vgm_player_get_meta(vgm_player_t* player, vgm_meta_t* out_meta);

int vgm_player_get_channel_count(vgm_player_t* player);
void vgm_player_set_channel_mute(vgm_player_t* player, int channel_index, bool muted);
void vgm_player_set_channel_volume(vgm_player_t* player, int channel_index, float volume);

#ifdef __cplusplus
}

void vgm_player_extract_channels(
    vgm_player_t* player,
    std::vector<ChannelInfo>& out_channels,
    const std::string& chip_prefix = "");
#endif
