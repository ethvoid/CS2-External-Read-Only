#ifndef CONFIG_H
#define CONFIG_H

#include <vector>
#include <string>
#include <array>
#include <cstdint>
#include "../sdk/color.h"

namespace settings {

    struct combat {
        struct aimbot {
            bool enabled{ false };
            int key{ 0x01 };
            int type{ 0 };
            int fov{ 5 };
            int deadzone{ 0 };
            int speed{ 50 };
            int smoothing{ 10 };
            int target_selection{ 0 }; // 0=crosshair, 1=distance
            bool rcs{ true };
            int rcs_strength{ 100 };
            bool rcs_standalone{ false };
            bool humanization{ false };
            float curve_randomness{ 0.3f };
            int reaction_delay_ms{ 200 };
            int max_lock_time_ms{ 260 };
            float max_distance_m{ 250.0f };
            bool head_only{ false };
            bool teammates{ false };
            bool visible_only{ true };
            bool sticky{ true };
            bool scoped_only{ false };
            bool dynamic_fov{ false };
            int dynamic_fov_bonus{ 6 };
            bool draw_fov{ false };
            draw::rgba fov_color{ 225, 225, 225, 125 };
            bool predictive{ false };
            int hitbox_mask{ 0 };
            float overaim{ 0.0f };
            
            // compatibility for existing code
            bool flash_check = true;
            bool smoke_check = true;
        };

        struct triggerbot {
            bool enabled{ false };
            int key{ 0 };
            int delay{ 0 };
            int hitbox_mask{ 2 };
            int max_bullets{ 0 };

            // compatibility
            bool flash_check = true;
            bool smoke_check = true;
        };

        struct group_config {
            aimbot aimbot{};
            triggerbot triggerbot{};
        };

        static constexpr std::uint32_t k_group_count{ 7 };
        std::array<group_config, k_group_count> groups{};
    };

    struct esp {
        struct player {
            bool enabled{ false };
            struct hitboxes {
                bool enabled{ false };
                bool fill{ true };
                bool outline{ true };
                draw::rgba visible_color{ 255, 255, 255, 255 };
                draw::rgba occluded_color{ 255, 255, 255, 150 };
            } m_hitboxes{};
            struct box {
                enum class style0 : std::uint8_t { full, cornered };
                bool enabled{ false };
                style0 style{ style0::cornered };
                bool fill{ false };
                float corner_length{ 10.0f };
                draw::rgba visible_color{ 255, 255, 255, 255 };
                draw::rgba occluded_color{ 255, 255, 255, 150 };
            } m_box{};

            struct skeleton {
                bool enabled{ false };
                float thickness{ 1.0f };
                draw::rgba visible_color{ 255, 255, 255, 255 };
                draw::rgba occluded_color{ 255, 255, 255, 150 };
            } m_skeleton{};

            struct health_bar {
                enum class position : std::uint8_t { left, top, bottom };
                bool enabled{ false };
                position position{ position::left };
                bool outline{ true };
                bool gradient{ true };
                bool show_value{ true };
                draw::rgba full_color{ 0, 255, 0, 255 };
                draw::rgba low_color{ 255, 0, 0, 255 };
            } m_health_bar{};

            struct info_flags {
                bool enabled{ true };
                int flags{ 0 }; // scoped, defusing, flashed, armor, ping, kit, helmet, money
            } m_info_flags{};

            struct weapon {
                bool enabled{ false };
                bool show_icon{ true };
                draw::rgba text_color{ 255, 255, 255, 255 };
            } m_weapon{};

            bool distance = false;
            bool visible_only = false;
        } m_player{};

        struct item {
            bool enabled{ false };
            bool show_rifles{ true };
            bool show_snipers{ true };
            bool show_smgs{ true };
            bool show_shotguns{ true };
            bool show_lmgs{ true };
            bool show_pistols{ true };
            bool show_grenades{ true };
            bool show_other_items{ true };
        } m_item{};

        struct grenades {
            bool enabled{ false };
            bool prediction{ true };
            draw::rgba prediction_color{ 255, 255, 255, 255 };
            bool per_type_colors{ false };
            draw::rgba color_he{ 255, 255, 255, 255 }, color_flash{ 255, 255, 255, 255 }, color_smoke{ 255, 255, 255, 255 }, color_molotov{ 255, 255, 255, 255 }, color_decoy{ 255, 255, 255, 255 };
            bool local_only{ true };
            float fade_duration{ 0.3f };
        } m_grenades{};

        bool spectator_list = true;
        bool watermark = true;
        bool radar = false;
        bool bomb = false;
        bool smoke_radius = true;
        float radar_zoom = 16.0f;
        int radar_opacity = 210;
        float radar_size = 180.0f;
        float radar_pos_x = 20.0f;
        float radar_pos_y = 740.0f;
        float spectator_pos_x = 1708.0f;
        float spectator_pos_y = 12.0f;
        float bomb_pos_x = 12.0f;
        float bomb_pos_y = 36.0f;
        bool team_check = true;
    };

    struct misc {
        bool spectator_list = true;
        bool watermark = true;
        bool radar = false;
        bool bomb = false;
        float radar_zoom = 16.0f;
        int radar_opacity = 210;
        float radar_size = 180.0f;
        float radar_pos_x = 20.0f;
        float radar_pos_y = 740.0f;
        float spectator_pos_x = 1708.0f;
        float spectator_pos_y = 12.0f;
        float watermark_pos_x = 12.0f;
        float watermark_pos_y = 10.0f;
        float bomb_pos_x = 12.0f;
        float bomb_pos_y = 36.0f;
        bool team_check = true;
    };

} // namespace settings

struct Config {
    struct nade_helper_cfg {
        bool enabled = false;
        bool show_marker = true;
        bool auto_align = false;
        float auto_align_fov = 20.0f;
        int auto_align_smoothing = 35;
        bool auto_jumpthrow = false;
        bool request_add = false;
        char add_name[64] = "New Lineup";
        int add_grenade = 0; // smoke/he/flash/molotov/decoy
        int add_throw = 0;   // throw/jumpthrow/runthrow
        int activation_key = 0x06; // XBUTTON2
        float activation_distance = 120.0f;
        float aim_tolerance_pitch = 1.0f;
        float aim_tolerance_yaw = 1.0f;
    };

    settings::combat combat;
    settings::esp esp;
    settings::misc misc;
    nade_helper_cfg nade_helper;

    struct {
        int menu_key = 0x2D; // VK_INSERT
        bool streamproof = false;
        bool vsync = false;
        int gpu_priority_mode = 0; // 0=Normal, 1=Elevated, 2=High, 3=Aggressive
        int refresh_rate = 999;
        bool map_vis_check = true;
        char map_vis_reserved[260] = "";
    } settings;

    struct {
        char current_config[64] = "default";
        bool autoload_enabled = false;
        char autoload_config[64] = "default";
        std::vector<std::string> config_list = { "default", "legit", "rage" };
    } configs;

    struct {
        bool menu_snow = false;
        int menu_background_style = 0; // 0=off,1=snow,2=darkened
        bool tooltips = true;

        bool watermark_show_username = true;
        bool watermark_show_time = true;
        bool watermark_show_fps = true;
        char watermark_username[64] = "user";

        bool spotify_enabled = true;
        bool spotify_show_progress = true;
        bool spotify_show_controls = true;
        int spotify_refresh_ms = 2500;
        float spotify_pos_x = 12.0f;
        float spotify_pos_y = 68.0f;
        char spotify_token[768] = "";
        int weapon_icon_source = 0; // fixed standard icon source

        // local flash visual helpers
        bool flash_collision_overlay = true;
        bool flash_black_overlay = false;
        int flash_black_overlay_max_alpha = 150;

        draw::rgba visuals_bomb_color{ 255, 255, 255, 255 };
        bool visuals_aimbot_fov = false;
        draw::rgba visuals_aimbot_fov_color{ 225, 225, 225, 125 };
        bool visuals_sniper_crosshair = false;
        draw::rgba visuals_sniper_crosshair_color{ 255, 255, 255, 255 };

        // Loader/debug console mirrored inside GUI (removed)
    } ui;

    bool menu_open = false;
    bool unload_requested = false;
    int current_weapon_group = 3;
};

extern Config g_Config;

// Global accessors to satisfy menu code (mapping to g_Config)
namespace settings {
    extern combat& g_combat;
    extern esp& g_esp;
    extern misc& g_misc;
}

#endif // CONFIG_H
