#pragma once
#include <windows.h>
#include "../sdk/config.h"
#include "../ui/imgui_layer.h"

class menu {
public:
    void draw();
    void draw_loader(bool& out_clicked_load);
    [[nodiscard]] bool is_open() const noexcept { return g_Config.menu_open; }
    [[nodiscard]] int active_tab_index() const noexcept { return static_cast<int>(m_tab); }
    [[nodiscard]] ui::rect bounds() const noexcept { return ui::rect{ m_x, m_y, m_w, m_h }; }

private:
    enum class tab : int { combat = 0, esp, misc, config, settings, count };

    void draw_content(float width, float height);

    void draw_combat();
    void draw_esp();
    void draw_misc();
    void draw_config();
    void draw_settings();

    tab m_tab{ tab::combat };

    float m_x{ 160.0f };
    float m_y{ 120.0f };
    float m_w{ 930.0f };
    float m_h{ 590.0f };

    static constexpr const char* k_weapon_groups[]{ "global", "pistol", "smg", "rifle", "shotgun", "sniper", "heavy pistol" };
};

namespace Menu {
    bool Init(HWND hwnd);
    void Shutdown();
    void Render();
}
