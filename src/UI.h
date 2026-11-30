#ifndef UI_H
#define UI_H

#include "Common.h"
#include <SDL.h>
#include <SDL_ttf.h>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

class AudioEngine;
class Visualizer;

struct DebugStats {
    float fps = 60.0f;
    float audio_cpu_pct = 0.0f;
    float render_cpu_pct = 0.0f;
    int screen_w = SWITCH_HANDHELD_WIDTH;
    int screen_h = SWITCH_HANDHELD_HEIGHT;
    bool docked_mode = false;
};

class UIController {
public:
    UIController();
    ~UIController();

    bool init(SDL_Renderer* renderer, int width, int height);
    void shutdown();
    void resize(int width, int height);

    void handlePadInput(uint64_t kDown,
                        uint64_t kHeld,
                        uint64_t kUp,
                        int stick_lx,
                        int stick_ly,
                        int stick_rx,
                        int stick_ry,
                        float delta_time,
                        AudioEngine& audio,
                        Visualizer& visualizer,
                        bool& out_quit);

    void handleEvent(const SDL_Event& event,
                     AudioEngine& audio,
                     Visualizer& visualizer);

    void update(float delta_time);
    void render(SDL_Renderer* renderer,
                AudioEngine& audio,
                Visualizer& visualizer,
                const DebugStats& stats);

    void setDirectory(const std::string& path);
    const std::string& getCurrentDirectory() const { return current_path; }
    bool selectFileByPath(const std::string& filepath);

    void nextFile(AudioEngine& audio, Visualizer& visualizer);
    void prevFile(AudioEngine& audio, Visualizer& visualizer);

    ViewTab getCurrentTab() const { return current_tab; }
    void setTab(ViewTab tab);

    bool isDebugOverlayVisible() const { return show_debug_overlay; }
    void setDebugOverlayVisible(bool show) { show_debug_overlay = show; }
    void setGeneralConfig(const GeneralConfig& cfg) { general_config = cfg; }
    const GeneralConfig& getGeneralConfig() const { return general_config; }
    void showToast(const std::string& msg, uint32_t duration_ms = 2000);

private:
    bool loadFonts();
    void closeFonts();
    void clearTextCache();
    void updateLayout();
    void scanDirectory(const std::string& path);
    void ensureSelectionVisible();
    void activateSelectedFileOrToggle(AudioEngine& audio, Visualizer& visualizer);

    int measureTextWidth(const std::string& text, TTF_Font* font);
    void drawText(SDL_Renderer* renderer,
                  const std::string& text,
                  int x,
                  int y,
                  TTF_Font* font,
                  ColorRGBA c,
                  bool center_x = false,
                  bool center_y = false,
                  int max_width = 0);

    void fillRect(SDL_Renderer* renderer, int x, int y, int w, int h, ColorRGBA c);
    void drawRect(SDL_Renderer* renderer, int x, int y, int w, int h, ColorRGBA c);
    void drawLine(SDL_Renderer* renderer, int x0, int y0, int x1, int y1, ColorRGBA c);

    void renderHeader(SDL_Renderer* renderer, const TrackInfo& ti);
    void renderNavBar(SDL_Renderer* renderer, AudioEngine& audio, Visualizer& visualizer);
    void renderBrowserPane(SDL_Renderer* renderer);
    void renderMixerTab(SDL_Renderer* renderer, AudioEngine& audio);
    void renderSettingsTab(SDL_Renderer* renderer, AudioEngine& audio, Visualizer& visualizer);
    void renderSeekBar(SDL_Renderer* renderer, const TrackInfo& ti);
    void renderFooter(SDL_Renderer* renderer);
    void renderDebugOverlay(SDL_Renderer* renderer, const TrackInfo& ti, const DebugStats& stats);
    void renderDeleteConfirmModal(SDL_Renderer* renderer);
    void renderFullscreenBottomHud(SDL_Renderer* renderer,
                                   const TrackInfo& ti,
                                   Visualizer& visualizer,
                                   const SDL_Rect& hud_rect,
                                   uint8_t info_alpha);
    void renderTrackStartAnimation(SDL_Renderer* renderer,
                                   const SDL_Rect& vis_rect,
                                   const SDL_Rect& target_rect);

    int screen_w = SWITCH_HANDHELD_WIDTH;
    int screen_h = SWITCH_HANDHELD_HEIGHT;
    float ui_scale = 1.0f;

    TTF_Font* font_large = nullptr;
    TTF_Font* font_medium = nullptr;
    TTF_Font* font_small = nullptr;

    struct CachedText {
        SDL_Texture* tex = nullptr;
        int w = 0;
        int h = 0;
        Uint32 last_used = 0;
    };
    SDL_Renderer* cached_renderer = nullptr;
    std::unordered_map<std::string, CachedText> text_cache;

    ViewTab current_tab = TAB_PLAYER;
    bool show_debug_overlay = false;
    GeneralConfig general_config;

    // Layout rects
    SDL_Rect header_rect{};
    SDL_Rect nav_rect{};
    SDL_Rect browser_hdr_rect{};
    SDL_Rect browser_rect{};
    SDL_Rect visualizer_rect{};
    SDL_Rect full_tab_rect{};
    SDL_Rect seekbar_rect{};
    SDL_Rect footer_rect{};
    SDL_Rect tab_btn_rects[TAB_COUNT]{};

    // File browser state
    std::string current_path;
    std::vector<FileItem> file_items;
    int cursor_index = 0;
    int playing_file_index = -1;
    float scroll_offset_y = 0.0f;
    float target_scroll_y = 0.0f;
    int item_height = 38;

    // Mixer tab state
    int mixer_cursor = 0;

    // Settings tab state
    int settings_cursor = 0;

    // D-pad / Left-Stick auto-repeat
    uint64_t held_dir_mask = 0;
    float dir_hold_timer = 0.0f;
    float dir_repeat_timer = 0.0f;

    // Right-stick horizontal seek edge tracking & volume toast cooldown
    int prev_rx_dir = 0;
    float vol_toast_cooldown = 0.0f;

    // Hold-B to exit tracking
    float b_hold_timer = 0.0f;
    bool b_exit_triggered = false;

    // Hold-Y to unload current track
    float y_hold_timer = 0.0f;
    bool y_unload_triggered = false;

    // Hold-X to toggle fullscreen visualizer
    bool visualizer_fullscreen = false;
    float x_hold_timer = 0.0f;
    bool x_fullscreen_triggered = false;

    // Hold-R3 to delete selected file with confirmation modal
    float r3_hold_timer = 0.0f;
    bool r3_delete_triggered = false;
    bool delete_confirm_open = false;
    std::string delete_target_path;
    std::string delete_target_name;

    // Cached debug overlay lines & reusable channel vector
    float dbg_refresh_timer = 0.0f;
    std::string dbg_lines[6];
    std::string dbg_last_file;
    bool dbg_last_dual = false;
    std::vector<ChannelInfo> ui_channels_buf;

    // Toast notification
    std::string toast_message;
    float toast_timer_sec = 0.0f;

    // Track-start center popup -> bottom-HUD animation
    std::string last_anim_track_key;
    bool track_anim_active = false;
    float track_anim_timer = 0.0f;
    std::string anim_title;
    std::string anim_author;
    std::string anim_chips;
};

#endif // UI_H
