#define NOMINMAX
#include "menu.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <shlobj.h>
#include <string>
#include <string_view>
#include <vector>
#include "../sdk/config.h"
#include "../sdk/config_system.h"
#include "../sdk/logger.h"
#include "../sdk/perf_profiler.h"
#include "../features/map_visibility.h"
#include "../features/esp.h"
#include "../ui/imgui_layer.h"
#include "../sdk/offset_manager.h"



namespace {
    draw::font* g_menu_font = nullptr;
    constexpr int k_hitbox_count = 5;
    constexpr int k_hitbox_bitmask_flag = 0x80;

    std::pair<float, float> GetOverlayDisplaySize() {
        auto [screen_w, screen_h] = draw::get_display_size();
        if (screen_w <= 0 || screen_h <= 0) {
            screen_w = (std::max)(1, GetSystemMetrics(SM_CXSCREEN));
            screen_h = (std::max)(1, GetSystemMetrics(SM_CYSCREEN));
        }
        return { static_cast<float>(screen_w), static_cast<float>(screen_h) };
    }

    struct FontScope {
        bool active{ false };
        ~FontScope() {
            if (active) {
                draw::pop_font();
            }
        }
    };

    std::string ToggleStateLabel(const char* feature_name, bool enabled, const char* id) {
        std::string label = feature_name ? feature_name : "feature";
        label += ": ";
        label += enabled ? "Enabled" : "Disabled";
        label += "##";
        label += id ? id : "state";
        return label;
    }

    std::filesystem::path GetConfigFolderPath() {
        char path[MAX_PATH]{};
        if (SHGetFolderPathA(nullptr, CSIDL_MYDOCUMENTS, nullptr, 0, path) != S_OK) {
            return {};
        }
        return std::filesystem::path(path) / "noctryl.win";
    }

    void RefreshConfigList() {
        std::vector<std::string> names;
        const std::filesystem::path folder = GetConfigFolderPath();
        std::error_code ec;

        if (!folder.empty() && std::filesystem::exists(folder, ec) && !ec) {
            for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
                const auto& entry = *it;
                if (!entry.is_regular_file(ec) || ec) {
                    continue;
                }
                if (entry.path().extension() == ".json") {
                    names.push_back(entry.path().stem().string());
                }
            }
        }

        if (names.empty()) {
            names.push_back("default");
        }

        std::sort(names.begin(), names.end());
        names.erase(std::unique(names.begin(), names.end()), names.end());
        g_Config.configs.config_list = std::move(names);
    }

    int DecodeHitboxMask(int raw) {
        if ((raw & k_hitbox_bitmask_flag) != 0) {
            int mask = raw & 0x1F;
            if (mask != 0) {
                return mask;
            }
        }
        const int idx = (std::clamp)(raw, 0, k_hitbox_count - 1);
        return (1 << idx);
    }

    int EncodeHitboxMask(int mask) {
        mask &= 0x1F;
        if (mask == 0) {
            mask = (1 << 2); // chest default
        }
        return k_hitbox_bitmask_flag | mask;
    }

    constexpr float k_layout_group_gap = 10.0f;

    void DrawSectionHeader(const char* title) {
        if (!title || !title[0]) {
            return;
        }
        ImGui::TextUnformatted(title);
        ImGui::Dummy(ImVec2(0.0f, 4.0f));
    }

    bool ThemedToggle(const char* label, bool& value) {
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.10f, 0.10f, 0.10f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.14f, 0.14f, 0.14f, 0.98f));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.18f, 0.18f, 0.18f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_CheckMark, ImVec4(0.10f, 0.86f, 0.42f, 1.0f));
        const bool changed = ui::checkbox(label, value);
        ImGui::PopStyleColor(4);
        return changed;
    }

    bool ThemedSliderInt(const char* label, int& value, int min_value, int max_value) {
        const auto visible_label = [](const char* raw_label) -> std::string {
            if (!raw_label) {
                return {};
            }
            const std::string_view view(raw_label);
            const std::size_t pos = view.find("##");
            return std::string(view.substr(0, pos));
        };

        const auto draw_compact_slider_int = [&](const char* raw_label, int& current, int min_v, int max_v) -> bool {
            const std::string caption = visible_label(raw_label);
            ImGui::PushID(raw_label ? raw_label : "int_slider");

            const float avail_w = (std::max)(100.0f, ImGui::GetContentRegionAvail().x);
            const float label_w = (std::min)(150.0f, avail_w * 0.34f);
            const float gap = 8.0f;
            const float slider_w = (std::max)(100.0f, avail_w - label_w - gap);
            const float slider_h = 14.0f;

            const ImVec2 pos = ImGui::GetCursorScreenPos();
            ImGui::InvisibleButton("##track", ImVec2(slider_w, slider_h));
            const bool hovered = ImGui::IsItemHovered();
            const bool active = ImGui::IsItemActive();

            bool changed = false;
            if (active && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                const float t = (std::clamp)((ImGui::GetIO().MousePos.x - pos.x) / slider_w, 0.0f, 1.0f);
                const int next_value = (std::clamp)(static_cast<int>(std::lround(static_cast<float>(min_v) + t * static_cast<float>(max_v - min_v))), min_v, max_v);
                if (next_value != current) {
                    current = next_value;
                    changed = true;
                }
            }

            const float value_t = (max_v > min_v)
                ? (std::clamp)((static_cast<float>(current - min_v) / static_cast<float>(max_v - min_v)), 0.0f, 1.0f)
                : 0.0f;

            ImDrawList* draw_list = ImGui::GetWindowDrawList();
            const ImVec2 track_max{ pos.x + slider_w, pos.y + slider_h };
            draw_list->AddRectFilled(pos, track_max, IM_COL32(20, 24, 30, 255), 0.0f);
            draw_list->AddRectFilled(pos, ImVec2(pos.x + slider_w * value_t, track_max.y), IM_COL32(0, 220, 105, 255), 0.0f);
            draw_list->AddRect(pos, track_max, hovered || active ? IM_COL32(90, 90, 90, 255) : IM_COL32(58, 58, 58, 255), 0.0f);

            char value_text[32]{};
            std::snprintf(value_text, sizeof(value_text), "%d", current);
            const ImVec2 text_size = ImGui::CalcTextSize(value_text);
            const ImVec2 text_pos{
                pos.x + (slider_w - text_size.x) * 0.5f,
                pos.y + (slider_h - text_size.y) * 0.5f
            };
            draw_list->AddText(text_pos, IM_COL32(235, 235, 235, 255), value_text);

            if (!caption.empty()) {
                ImGui::SameLine(0.0f, gap);
                ImGui::TextUnformatted(caption.c_str());
            }

            ImGui::PopID();
            return changed;
        };

        return draw_compact_slider_int(label, value, min_value, max_value);
    }

    bool ThemedSliderFloat(const char* label, float& value, float min_value, float max_value, const char* format = "%.3f") {
        const auto visible_label = [](const char* raw_label) -> std::string {
            if (!raw_label) {
                return {};
            }
            const std::string_view view(raw_label);
            const std::size_t pos = view.find("##");
            return std::string(view.substr(0, pos));
        };

        const auto draw_compact_slider_float = [&](const char* raw_label, float& current, float min_v, float max_v, const char* value_format) -> bool {
            const std::string caption = visible_label(raw_label);
            ImGui::PushID(raw_label ? raw_label : "float_slider");

            const float avail_w = (std::max)(100.0f, ImGui::GetContentRegionAvail().x);
            const float label_w = (std::min)(150.0f, avail_w * 0.34f);
            const float gap = 8.0f;
            const float slider_w = (std::max)(100.0f, avail_w - label_w - gap);
            const float slider_h = 14.0f;

            const ImVec2 pos = ImGui::GetCursorScreenPos();
            ImGui::InvisibleButton("##track", ImVec2(slider_w, slider_h));
            const bool hovered = ImGui::IsItemHovered();
            const bool active = ImGui::IsItemActive();

            bool changed = false;
            if (active && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                const float t = (std::clamp)((ImGui::GetIO().MousePos.x - pos.x) / slider_w, 0.0f, 1.0f);
                const float next_value = (std::clamp)(min_v + t * (max_v - min_v), min_v, max_v);
                if (std::fabs(next_value - current) > 0.0001f) {
                    current = next_value;
                    changed = true;
                }
            }

            const float value_t = (max_v > min_v)
                ? (std::clamp)((current - min_v) / (max_v - min_v), 0.0f, 1.0f)
                : 0.0f;

            ImDrawList* draw_list = ImGui::GetWindowDrawList();
            const ImVec2 track_max{ pos.x + slider_w, pos.y + slider_h };
            draw_list->AddRectFilled(pos, track_max, IM_COL32(20, 24, 30, 255), 0.0f);
            draw_list->AddRectFilled(pos, ImVec2(pos.x + slider_w * value_t, track_max.y), IM_COL32(0, 220, 105, 255), 0.0f);
            draw_list->AddRect(pos, track_max, hovered || active ? IM_COL32(90, 90, 90, 255) : IM_COL32(58, 58, 58, 255), 0.0f);

            char value_text[48]{};
            std::snprintf(value_text, sizeof(value_text), (value_format && value_format[0]) ? value_format : "%.2f", current);
            const ImVec2 text_size = ImGui::CalcTextSize(value_text);
            const ImVec2 text_pos{
                pos.x + (slider_w - text_size.x) * 0.5f,
                pos.y + (slider_h - text_size.y) * 0.5f
            };
            draw_list->AddText(text_pos, IM_COL32(235, 235, 235, 255), value_text);

            if (!caption.empty()) {
                ImGui::SameLine(0.0f, gap);
                ImGui::TextUnformatted(caption.c_str());
            }

            ImGui::PopID();
            return changed;
        };

        return draw_compact_slider_float(label, value, min_value, max_value, format);
    }

    bool ThemedCombo(const char* label, int& value, const char* const* items, int count) {
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.10f, 0.11f, 0.13f, 0.92f));
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.14f, 0.15f, 0.19f, 0.94f));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.16f, 0.17f, 0.21f, 0.98f));
        ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.08f, 0.08f, 0.10f, 0.97f));
        const bool changed = ui::combo(label, value, items, count);
        ImGui::PopStyleColor(4);
        return changed;
    }

    bool ThemedKeybind(const char* label, int& value) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.13f, 0.16f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.17f, 0.18f, 0.22f, 0.98f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.15f, 0.16f, 0.20f, 1.0f));
        const bool changed = ui::keybind(label, value);
        ImGui::PopStyleColor(3);
        return changed;
    }

    bool ThemedTextInput(const char* label, char* value, std::size_t max_len, const char* hint = nullptr) {
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.10f, 0.11f, 0.13f, 0.92f));
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.13f, 0.14f, 0.18f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.16f, 0.17f, 0.22f, 0.98f));
        const bool changed = ui::text_input(label, value, max_len, hint);
        ImGui::PopStyleColor(3);
        return changed;
    }

    bool ThemedTextInput(const char* label, std::string& value, std::size_t max_len, const char* hint = nullptr) {
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.10f, 0.11f, 0.13f, 0.92f));
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.13f, 0.14f, 0.18f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.16f, 0.17f, 0.22f, 0.98f));
        const bool changed = ui::text_input(label, value, max_len, hint);
        ImGui::PopStyleColor(3);
        return changed;
    }

    float CurrentGroupWidth() {
        const auto [avail_w, _] = ui::get_content_region_avail();
        return (std::max)(140.0f, avail_w);
    }

    void SectionGap(float h = k_layout_group_gap) {
        ImGui::Dummy(ImVec2(0.0f, h));
    }

    bool BeginPanelChild(const char* id, ImVec2 size = ImVec2(0.0f, 0.0f)) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 10.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.05f, 0.05f, 0.05f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.05f, 0.05f, 0.05f, 0.00f));
        const bool open = ImGui::BeginChild(id, size, true, ImGuiWindowFlags_None);
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(3);
        return open;
    }

    void EndPanelChild() {
        ImGui::EndChild();
    }

    void ApplyMenuBackgroundVisualStyle() {
        auto& style = ui::get_style();
        style.window_bg = draw::rgba{ 8, 8, 8, 244 };
        style.nested_bg = draw::rgba{ 12, 12, 12, 240 };
        style.group_box_bg = draw::rgba{ 14, 14, 14, 242 };
    }
    void DrawPerformanceDebugPanel(float width) {
        if (!ui::begin_group_box("performance debug", width)) {
            return;
        }

        const perf::Snapshot snap = perf::GetSnapshot();
        const auto& frame = snap.sections[static_cast<std::size_t>(perf::Section::Frame)];

        char line[160]{};
        std::snprintf(
            line,
            sizeof(line),
            "frame: %.2f ms avg | %.2f ms last | %.1f fps",
            frame.avg_ms,
            frame.last_ms,
            snap.estimated_fps
        );
        ui::text(line);

        std::snprintf(
            line,
            sizeof(line),
            "budget: %.2f ms | over by: %.2f ms",
            snap.frame_budget_ms,
            (snap.frame_budget_ms > 0.0 && frame.last_ms > snap.frame_budget_ms) ? (frame.last_ms - snap.frame_budget_ms) : 0.0
        );
        ui::text(line);

        std::array<std::size_t, static_cast<std::size_t>(perf::Section::Count)> order{};
        for (std::size_t i = 0; i < order.size(); ++i) {
            order[i] = i;
        }

        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            return snap.sections[a].avg_ms > snap.sections[b].avg_ms;
        });

        ui::text("top runtime cost:");
        int shown = 0;
        for (std::size_t idx : order) {
            if (idx == static_cast<std::size_t>(perf::Section::Frame)) {
                continue;
            }

            const auto& stat = snap.sections[idx];
            if (stat.hits == 0) {
                continue;
            }

            std::snprintf(
                line,
                sizeof(line),
                "%s: avg %.2f | last %.2f | max %.2f ms",
                std::string(perf::k_section_names[idx]).c_str(),
                stat.avg_ms,
                stat.last_ms,
                stat.max_ms
            );
            ui::text(line);
            if (++shown >= 8) {
                break;
            }
        }

        ui::text("startup stages:");
        for (std::size_t i = 0; i < static_cast<std::size_t>(perf::StartupStage::Count); ++i) {
            const auto& stat = snap.startup[i];
            if (!stat.recorded) {
                continue;
            }

            std::snprintf(
                line,
                sizeof(line),
                "%s: %.2f ms",
                std::string(perf::k_startup_names[i]).c_str(),
                stat.last_ms
            );
            ui::text(line);
        }

        ui::end_group_box();
    }


    void SyncAutoloadCacheFromConfig() {
        if (g_Config.configs.autoload_config[0] == '\0') {
            std::strncpy(g_Config.configs.autoload_config, "default", sizeof(g_Config.configs.autoload_config) - 1);
            g_Config.configs.autoload_config[sizeof(g_Config.configs.autoload_config) - 1] = '\0';
        }
    }
}


bool Menu::Init(HWND hwnd) {
    if (!ui::initialize(hwnd)) {
        return false;
    }

    if (!g_menu_font) {
        if (std::filesystem::exists("C:\\Windows\\Fonts\\tahomabd.ttf")) {
            g_menu_font = draw::add_font_from_file("C:\\Windows\\Fonts\\tahomabd.ttf", 13.0f);
        } else if (std::filesystem::exists("C:\\Windows\\Fonts\\tahoma.ttf")) {
            g_menu_font = draw::add_font_from_file("C:\\Windows\\Fonts\\tahoma.ttf", 13.0f);
        }
    }

    auto& style = ui::get_style();
    style.accent = draw::rgba{ 0, 220, 105, 255 };
    style.window_bg = draw::rgba{ 8, 8, 8, 244 };
    style.window_border = draw::rgba{ 56, 56, 56, 210 };
    style.nested_bg = draw::rgba{ 12, 12, 12, 240 };
    style.nested_border = draw::rgba{ 12, 12, 12, 0 };
    style.group_box_bg = draw::rgba{ 14, 14, 14, 242 };
    style.group_box_border = draw::rgba{ 14, 14, 14, 0 };
    style.button_bg = draw::rgba{ 18, 18, 18, 236 };
    style.button_hovered = draw::rgba{ 28, 28, 28, 242 };
    style.button_active = draw::rgba{ 36, 36, 36, 245 };
    style.text = draw::rgba{ 228, 228, 228, 255 };
    style.window_padding_x = 14.0f;
    style.window_padding_y = 14.0f;
    style.item_spacing_y = 7.0f;

    RefreshConfigList();
    ConfigSystem::RefreshAutoloadState();
    SyncAutoloadCacheFromConfig();
    return true;
}

void Menu::Shutdown() {
}

void Menu::Render() {
    // This is now handled by g_MenuObj.draw() in main.cpp
}

void menu::draw() {
    if (!g_Config.menu_open) return;

    ApplyMenuBackgroundVisualStyle();

    FontScope font_scope{};
    if (g_menu_font) {
        draw::push_font(g_menu_font);
        font_scope.active = true;
    }

    {
        perf::ScopeTimer timer(perf::Section::MenuBackground);
        (void)timer;
    }

    {
        perf::ScopeTimer timer(perf::Section::MenuWidgets);
        if (ui::begin_window("project69##main", this->m_x, this->m_y, this->m_w, this->m_h, true, 580.0f, 440.0f, false)) {
            const auto [screen_w, screen_h] = GetOverlayDisplaySize();
            const float draw_w = (std::max)(760.0f, (std::min)(screen_w * 0.86f, 980.0f));
            const float draw_h = (std::max)(500.0f, (std::min)(screen_h * 0.86f, 760.0f));
            this->m_w = draw_w;
            this->m_h = draw_h;
            this->m_x = (screen_w - draw_w) * 0.5f;
            this->m_y = (std::max)(12.0f, (screen_h - draw_h) * 0.5f);

            const auto [avail_w, avail_h] = ui::get_content_region_avail();
            if (ui::begin_nested_window("##clean_root", avail_w, avail_h)) {
                constexpr float k_outer_pad = 10.0f;
                constexpr float k_tab_h = 28.0f;
                constexpr float k_gap = 8.0f;

                ui::set_cursor_pos(k_outer_pad, k_outer_pad);
                struct TabItem {
                    const char* label;
                    tab mapped;
                };
                constexpr TabItem tabs[] = {
                    { "Aimbot", tab::combat },
                    { "Visuals", tab::esp },
                    { "Misc", tab::misc },
                    { "Config", tab::config },
                    { "Debug", tab::settings }
                };

                constexpr float btn_gap = 6.0f;
                constexpr float btn_h = 24.0f;
                const float row_start_x = ImGui::GetCursorPosX();
                const float row_start_y = ImGui::GetCursorPosY();
                const float tab_row_w = (std::max)(1.0f, ImGui::GetContentRegionAvail().x);
                const float btn_w = (std::max)(1.0f, (tab_row_w - btn_gap * (static_cast<float>(std::size(tabs)) - 1.0f)) / static_cast<float>(std::size(tabs)));
                for (std::size_t i = 0; i < std::size(tabs); ++i) {
                    ImGui::SetCursorPos(ImVec2(row_start_x + static_cast<float>(i) * (btn_w + btn_gap), row_start_y));
                    const bool active = (this->m_tab == tabs[i].mapped);
                    if (active) {
                        ui::push_style_color(ui::style_color::button_bg, draw::rgba{ 46, 46, 46, 255 });
                        ui::push_style_color(ui::style_color::button_hovered, draw::rgba{ 54, 54, 54, 255 });
                        ui::push_style_color(ui::style_color::button_active, draw::rgba{ 62, 62, 62, 255 });
                        ui::push_style_color(ui::style_color::text, draw::rgba{ 235, 235, 235, 255 });
                    } else {
                        ui::push_style_color(ui::style_color::button_bg, draw::rgba{ 18, 18, 18, 255 });
                        ui::push_style_color(ui::style_color::button_hovered, draw::rgba{ 25, 25, 25, 255 });
                        ui::push_style_color(ui::style_color::button_active, draw::rgba{ 33, 33, 33, 255 });
                        ui::push_style_color(ui::style_color::text, draw::rgba{ 198, 198, 198, 255 });
                    }
                    if (ImGui::Button(tabs[i].label, ImVec2(btn_w, btn_h))) {
                        this->m_tab = tabs[i].mapped;
                    }
                    ui::pop_style_color(4);
                }
                ImGui::SetCursorPos(ImVec2(k_outer_pad, row_start_y + btn_h));

                ui::set_cursor_pos(k_outer_pad, k_outer_pad + k_tab_h + k_gap);
                const float content_h = (std::max)(120.0f, avail_h - (k_outer_pad * 2.0f + k_tab_h + k_gap));
                this->draw_content(avail_w - k_outer_pad * 2.0f, content_h);
                ui::end_nested_window();
            }
            ui::end_window();
        }
    }
}

void menu::draw_combat() {
    const auto [avail_w, avail_h] = ui::get_content_region_avail();
    (void)avail_w;

    const int max_idx = static_cast<int>(settings::g_combat.groups.size()) - 1;
    g_Config.current_weapon_group = (std::clamp)(g_Config.current_weapon_group, 0, max_idx);
    auto& cfg = settings::g_combat.groups[g_Config.current_weapon_group];
    static const char* k_weapon_group_display[] = {
        "Global", "Pistol", "SMG", "Rifle", "Shotgun", "Sniper", "Heavy Pistol"
    };

    const auto draw_left = [&]() {
        const float group_w = CurrentGroupWidth();
        if (ui::begin_group_box("weapon group", group_w)) {
            DrawSectionHeader("Editor");
            ThemedCombo("##weapon_group_select", g_Config.current_weapon_group, k_weapon_group_display, static_cast<int>(std::size(k_weapon_group_display)));
            ui::end_group_box();
        }
        SectionGap();

        const std::string aimbot_title = std::string(k_weapon_group_display[g_Config.current_weapon_group]) + " aimbot";
        const float aimbot_w = CurrentGroupWidth();
        if (ui::begin_group_box(aimbot_title.c_str(), aimbot_w)) {
            static const char* k_aim_hitbox_items[] = { "head", "neck", "chest", "pelvis", "legs" };
            static const char* k_target_selection_items[] = { "closest to crosshair", "closest to player" };
            static const char* k_movement_items[] = { "exponential", "linear", "curve" };

            DrawSectionHeader("Runtime");
            ThemedToggle(ToggleStateLabel("Aimbot", cfg.aimbot.enabled, "ab").c_str(), cfg.aimbot.enabled);
            ThemedKeybind("key##ab", cfg.aimbot.key);
            ThemedToggle("teammates##ab", cfg.aimbot.teammates);
            ThemedToggle("visible##ab", cfg.aimbot.visible_only);
            ThemedToggle("sticky##ab", cfg.aimbot.sticky);
            ThemedToggle("dynamic fov##ab", cfg.aimbot.dynamic_fov);
            if (cfg.aimbot.dynamic_fov) {
                ThemedSliderInt("dynamic bonus##ab", cfg.aimbot.dynamic_fov_bonus, 1, 20);
            }

            ThemedSliderInt("fov##ab", cfg.aimbot.fov, 1, 30);
            ThemedSliderInt("deadzone##ab", cfg.aimbot.deadzone, 0, 15);
            ThemedSliderInt("speed##ab", cfg.aimbot.speed, 1, 100);
            ThemedSliderInt("smoothing##ab", cfg.aimbot.smoothing, 5, 100);
            ThemedSliderInt("reaction##ab", cfg.aimbot.reaction_delay_ms, 0, 500);
            ThemedSliderInt("max lock time##ab", cfg.aimbot.max_lock_time_ms, 50, 2000);
            ThemedSliderFloat("max distance (m)##ab", cfg.aimbot.max_distance_m, 5.0f, 300.0f, "%.0f");
            ThemedCombo("target selection##ab", cfg.aimbot.target_selection, k_target_selection_items, static_cast<int>(std::size(k_target_selection_items)));
            ThemedCombo("movement##ab", cfg.aimbot.type, k_movement_items, static_cast<int>(std::size(k_movement_items)));

            int aim_mask = DecodeHitboxMask(cfg.aimbot.hitbox_mask);
            if (cfg.aimbot.head_only) aim_mask |= (1 << 0);
            bool aim_hitboxes[k_hitbox_count]{};
            for (int i = 0; i < k_hitbox_count; ++i) {
                aim_hitboxes[i] = (aim_mask & (1 << i)) != 0;
            }
            if (ui::multicombo("hitboxes##ab", aim_hitboxes, k_aim_hitbox_items, k_hitbox_count)) {
                int rebuilt_mask = 0;
                for (int i = 0; i < k_hitbox_count; ++i) {
                    if (aim_hitboxes[i]) {
                        rebuilt_mask |= (1 << i);
                    }
                }
                aim_mask = rebuilt_mask;
            }
            cfg.aimbot.hitbox_mask = EncodeHitboxMask(aim_mask);
            cfg.aimbot.head_only = (aim_mask == (1 << 0));

            ThemedToggle("show fov##ab", cfg.aimbot.draw_fov);
            if (cfg.aimbot.draw_fov) {
                ui::color_picker("fov color##ab", cfg.aimbot.fov_color);
            }
            ThemedToggle("flash check##ab", cfg.aimbot.flash_check);
            ui::end_group_box();
        }
        SectionGap();

        const std::string recoil_title = std::string(k_weapon_group_display[g_Config.current_weapon_group]) + " recoil control";
        const float recoil_w = CurrentGroupWidth();
        if (ui::begin_group_box(recoil_title.c_str(), recoil_w)) {
            DrawSectionHeader("Recoil");
            ThemedToggle(ToggleStateLabel("Recoil Control", cfg.aimbot.rcs, "ab_rcs").c_str(), cfg.aimbot.rcs);
            if (cfg.aimbot.rcs) {
                ThemedSliderInt("horizontal##ab_rcs", cfg.aimbot.rcs_strength, 0, 200);
                ThemedToggle("standalone##ab_rcs", cfg.aimbot.rcs_standalone);
            }
            ui::end_group_box();
        }
    };

    const auto draw_right = [&]() {
        const std::string trigger_title = std::string(k_weapon_group_display[g_Config.current_weapon_group]) + " triggerbot";
        const float trigger_w = CurrentGroupWidth();
        if (ui::begin_group_box(trigger_title.c_str(), trigger_w)) {
            static const char* k_trigger_hitbox_items[] = { "head", "neck", "chest", "pelvis", "legs" };
            DrawSectionHeader("Trigger");
            ThemedToggle(ToggleStateLabel("Triggerbot", cfg.triggerbot.enabled, "tb").c_str(), cfg.triggerbot.enabled);
            ThemedKeybind("key##tb", cfg.triggerbot.key);
            ThemedSliderInt("delay##tb", cfg.triggerbot.delay, 0, 500);
            ThemedSliderInt("max bullets##tb", cfg.triggerbot.max_bullets, 0, 30);
            ui::text("0 = unlimited");

            int trigger_mask = DecodeHitboxMask(cfg.triggerbot.hitbox_mask);
            bool trigger_hitboxes[k_hitbox_count]{};
            for (int i = 0; i < k_hitbox_count; ++i) {
                trigger_hitboxes[i] = (trigger_mask & (1 << i)) != 0;
            }
            if (ui::multicombo("hitboxes##tb", trigger_hitboxes, k_trigger_hitbox_items, k_hitbox_count)) {
                int rebuilt_mask = 0;
                for (int i = 0; i < k_hitbox_count; ++i) {
                    if (trigger_hitboxes[i]) {
                        rebuilt_mask |= (1 << i);
                    }
                }
                trigger_mask = rebuilt_mask;
            }
            cfg.triggerbot.hitbox_mask = EncodeHitboxMask(trigger_mask);

            ThemedToggle("flash check##tb", cfg.triggerbot.flash_check);
            ui::end_group_box();
        }
    };

    const float col_gap = 8.0f;
    const float col_w = (std::max)(150.0f, (avail_w - col_gap) * 0.5f);
    const float col_h = (std::max)(120.0f, avail_h);
    if (BeginPanelChild("##combat_col_left", ImVec2(col_w, col_h))) {
        draw_left();
    }
    EndPanelChild();
    ImGui::SameLine(0.0f, col_gap);
    if (BeginPanelChild("##combat_col_right", ImVec2(0.0f, col_h))) {
        draw_right();
    }
    EndPanelChild();
}

void menu::draw_esp() {
    const auto [avail_w, avail_h] = ui::get_content_region_avail();
    (void)avail_w;

    auto& p = settings::g_esp.m_player;
    static const char* k_player_flag_items[] = {
        "scoped", "defusing", "flashed", "armor", "ping", "kit", "helmet", "money"
    };
    const auto draw_left = [&]() {
        const float group_w = CurrentGroupWidth();
        if (ui::begin_group_box("player", group_w)) {
            DrawSectionHeader("Visuals");
            ThemedToggle(ToggleStateLabel("Player ESP", p.enabled, "pl").c_str(), p.enabled);
            ThemedToggle("bounding box##pl", p.m_box.enabled);
            if (p.m_box.enabled) {
                ThemedToggle("box fill##pl", p.m_box.fill);
                ui::color_picker("visible##box_clr", p.m_box.visible_color);
                ui::color_picker("occluded##box_clr", p.m_box.occluded_color);
            }
            ThemedToggle("skeleton##pl", p.m_skeleton.enabled);
            if (p.m_skeleton.enabled) {
                ui::color_picker("visible##skel_clr", p.m_skeleton.visible_color);
                ui::color_picker("occluded##skel_clr", p.m_skeleton.occluded_color);
            }
            ThemedToggle("health bar##pl", p.m_health_bar.enabled);
            ThemedToggle("weapon##pl", p.m_weapon.enabled);
            ThemedToggle("weapon icons##pl", p.m_weapon.show_icon);
            bool show_teammates = !settings::g_esp.team_check;
            if (ThemedToggle("teammates##pl", show_teammates)) {
                settings::g_esp.team_check = !show_teammates;
            }
            constexpr int k_player_name_flag = (1 << 8);
            bool show_name = (p.m_info_flags.flags & k_player_name_flag) != 0;
            if (ThemedToggle("name##pl", show_name)) {
                if (show_name) {
                    p.m_info_flags.flags |= k_player_name_flag;
                } else {
                    p.m_info_flags.flags &= ~k_player_name_flag;
                }
            }
            bool flag_values[8]{};
            constexpr int k_base_player_flags_mask = (1 << 8) - 1;
            const int preserved_extra_flags = p.m_info_flags.flags & ~k_base_player_flags_mask;
            const int current_flags = (std::clamp)(p.m_info_flags.flags & k_base_player_flags_mask, 0, k_base_player_flags_mask);
            for (int i = 0; i < 8; ++i) {
                flag_values[i] = (current_flags & (1 << i)) != 0;
            }
            if (ui::multicombo("flags##pl", flag_values, k_player_flag_items, 8)) {
                int new_flags = preserved_extra_flags;
                for (int i = 0; i < 8; ++i) {
                    if (flag_values[i]) {
                        new_flags |= (1 << i);
                    }
                }
                p.m_info_flags.flags = new_flags;
            }
            p.m_info_flags.enabled = p.m_info_flags.flags != 0;
            ThemedToggle("visible only##pl", p.visible_only);
            ThemedToggle("distance##pl", p.distance);
            ui::end_group_box();
        }
    };

    const auto draw_right = [&]() {
        const float local_fx_w = CurrentGroupWidth();
        if (ui::begin_group_box("flash overlays", local_fx_w)) {
            g_Config.ui.flash_black_overlay_max_alpha = (std::clamp)(g_Config.ui.flash_black_overlay_max_alpha, 0, 255);
            DrawSectionHeader("Background");
            ThemedToggle(ToggleStateLabel("Collision While Flashed", g_Config.ui.flash_collision_overlay, "esp_local_flash_coll").c_str(), g_Config.ui.flash_collision_overlay);
            ThemedToggle(ToggleStateLabel("Dim Flash Overlay", g_Config.ui.flash_black_overlay, "esp_local_black_flash").c_str(), g_Config.ui.flash_black_overlay);
            if (g_Config.ui.flash_black_overlay) {
                ThemedSliderInt("dim max alpha##esp_local", g_Config.ui.flash_black_overlay_max_alpha, 0, 255);
            }
            ui::end_group_box();
        }

        SectionGap();

        const float other_w = CurrentGroupWidth();
        if (ui::begin_group_box("other", other_w)) {
            const auto draw_right_color_picker = [&](const char* id, draw::rgba& color) {
                constexpr float picker_w = 24.0f;
                const float row_x = ImGui::GetCursorPosX();
                const float avail_x = ImGui::GetContentRegionAvail().x;
                const float right_x = row_x + (std::max)(0.0f, avail_x - picker_w);
                ImGui::SameLine(right_x);
                ui::color_picker(id, color, picker_w, true);
            };

            ThemedToggle("bomb##other", settings::g_misc.bomb);
            draw_right_color_picker("##other_bomb_color", g_Config.ui.visuals_bomb_color);

            ThemedToggle("smoke radius##other", settings::g_esp.smoke_radius);

            ThemedToggle("sniper crosshair##other", g_Config.ui.visuals_sniper_crosshair);
            draw_right_color_picker("##other_sniper_crosshair_color", g_Config.ui.visuals_sniper_crosshair_color);

            ui::end_group_box();
        }
    };

    const float col_gap = 8.0f;
    const float col_w = (std::max)(150.0f, (avail_w - col_gap) * 0.5f);
    const float col_h = (std::max)(120.0f, avail_h);
    if (BeginPanelChild("##esp_col_left", ImVec2(col_w, col_h))) {
        draw_left();
    }
    EndPanelChild();
    ImGui::SameLine(0.0f, col_gap);
    if (BeginPanelChild("##esp_col_right", ImVec2(0.0f, col_h))) {
        draw_right();
    }
    EndPanelChild();
}

void menu::draw_misc() {
    const auto [avail_w, avail_h] = ui::get_content_region_avail();
    (void)avail_w;

    auto& misc = settings::g_misc;

    const auto draw_left = [&]() {
        float group_w = CurrentGroupWidth();
        if (ui::begin_group_box("general", group_w)) {
            DrawSectionHeader("General");
            ThemedToggle("team check##misc", misc.team_check);
            ThemedKeybind("menu key##misc", g_Config.settings.menu_key);
            ThemedToggle("streamproof##misc", g_Config.settings.streamproof);
            ThemedToggle("vsync##misc", g_Config.settings.vsync);
            ui::end_group_box();
        }

        SectionGap();

        group_w = CurrentGroupWidth();
        if (ui::begin_group_box("widgets", group_w)) {
            DrawSectionHeader("Widgets");
            ThemedToggle("spectator list##misc", misc.spectator_list);
            ThemedToggle("radar##misc", misc.radar);
            ThemedToggle("watermark##misc", misc.watermark);
            ThemedToggle("bomb widget##misc", misc.bomb);
            ThemedToggle("spotify##misc", g_Config.ui.spotify_enabled);
            ui::end_group_box();
        }
    };

    const auto draw_right = [&]() {
        float group_w = CurrentGroupWidth();
        if (ui::begin_group_box("radar", group_w)) {
            DrawSectionHeader("Radar");
            ThemedSliderFloat("zoom##misc_radar", misc.radar_zoom, 4.0f, 64.0f, "%.1f");
            ThemedSliderInt("opacity##misc_radar", misc.radar_opacity, 40, 255);
            ThemedSliderFloat("size##misc_radar", misc.radar_size, 120.0f, 420.0f, "%.0f");
            ui::end_group_box();
        }

        SectionGap();

        group_w = CurrentGroupWidth();
        if (ui::begin_group_box("widget options", group_w)) {
            DrawSectionHeader("Editor");
            ThemedToggle("watermark username##misc", g_Config.ui.watermark_show_username);
            ThemedToggle("watermark time##misc", g_Config.ui.watermark_show_time);
            ThemedToggle("watermark fps##misc", g_Config.ui.watermark_show_fps);
            ThemedTextInput("username##misc", g_Config.ui.watermark_username, 63);

            ThemedToggle("spotify progress##misc", g_Config.ui.spotify_show_progress);
            ThemedToggle("spotify controls##misc", g_Config.ui.spotify_show_controls);
            ThemedSliderInt("spotify refresh ms##misc", g_Config.ui.spotify_refresh_ms, 250, 5000);
            ui::end_group_box();
        }
    };

    const float col_gap = 8.0f;
    const float col_w = (std::max)(150.0f, (avail_w - col_gap) * 0.5f);
    const float col_h = (std::max)(120.0f, avail_h);
    if (BeginPanelChild("##misc_col_left", ImVec2(col_w, col_h))) {
        draw_left();
    }
    EndPanelChild();
    ImGui::SameLine(0.0f, col_gap);
    if (BeginPanelChild("##misc_col_right", ImVec2(0.0f, col_h))) {
        draw_right();
    }
    EndPanelChild();
}

void menu::draw_config() {
    const auto [avail_w, avail_h] = ui::get_content_region_avail();
    (void)avail_w;

    static std::string s_config_name = g_Config.configs.current_config;

    const auto draw_left = [&]() {
        const float group_w = CurrentGroupWidth();
        if (ui::begin_group_box("configurations", group_w)) {
            const std::string active_name(g_Config.configs.current_config);
            for (const auto& cfg_name : g_Config.configs.config_list) {
                const bool is_active = (cfg_name == active_name);
                const bool is_selected = (cfg_name == s_config_name);

                if (is_active) {
                    ui::push_style_color(ui::style_color::button_bg, draw::rgba{ 50, 50, 50, 255 });
                    ui::push_style_color(ui::style_color::button_hovered, draw::rgba{ 58, 58, 58, 255 });
                    ui::push_style_color(ui::style_color::button_active, draw::rgba{ 66, 66, 66, 255 });
                    ui::push_style_color(ui::style_color::text, draw::rgba{ 236, 236, 236, 255 });
                } else if (is_selected) {
                    ui::push_style_color(ui::style_color::button_bg, draw::rgba{ 34, 34, 40, 255 });
                    ui::push_style_color(ui::style_color::button_hovered, draw::rgba{ 40, 40, 48, 255 });
                    ui::push_style_color(ui::style_color::button_active, draw::rgba{ 36, 36, 44, 255 });
                    ui::push_style_color(ui::style_color::text, draw::rgba{ 200, 202, 210, 255 });
                }

                const std::string label = cfg_name + (is_active ? "  (active)" : "") + "##cfglist";
                if (ui::button(label.c_str(), group_w - 20.0f, 26.0f)) {
                    s_config_name = cfg_name;
                }

                if (is_active || is_selected) {
                    ui::pop_style_color(4);
                }
            }
            ui::end_group_box();
        }
    };

    const auto draw_right = [&]() {
        const float group_w = CurrentGroupWidth();
        if (ui::begin_group_box("actions", group_w)) {
            DrawSectionHeader("Editor");
            ui::text((std::string("active: ") + g_Config.configs.current_config).c_str());
            ui::text((std::string("selected: ") + s_config_name).c_str());
            ThemedTextInput("name##cfg", s_config_name, 64);

            const float full_w = group_w - 20.0f;
            const float half_w = full_w * 0.5f - 4.0f;
            const bool stack_actions = half_w < 95.0f;

            if (stack_actions) {
                if (ui::button("save##cfg", full_w, 28.0f)) {
                    ConfigSystem::Save(s_config_name);
                    RefreshConfigList();
                }
                if (ui::button("load##cfg", full_w, 28.0f)) {
                    ConfigSystem::Load(s_config_name);
                }
                if (ui::button("create new##cfg", full_w, 28.0f)) {
                    ConfigSystem::Save(s_config_name);
                    RefreshConfigList();
                }
                ui::push_style_color(ui::style_color::button_bg, draw::rgba{ 120, 35, 35, 180 });
                ui::push_style_color(ui::style_color::button_hovered, draw::rgba{ 145, 42, 42, 200 });
                ui::push_style_color(ui::style_color::button_active, draw::rgba{ 100, 28, 28, 220 });
                if (ui::button("delete##cfg", full_w, 28.0f)) {
                    ConfigSystem::Delete(s_config_name);
                    RefreshConfigList();
                }
                ui::pop_style_color(3);

                ui::push_style_color(ui::style_color::button_bg, draw::rgba{ 92, 28, 28, 190 });
                ui::push_style_color(ui::style_color::button_hovered, draw::rgba{ 118, 35, 35, 210 });
                ui::push_style_color(ui::style_color::button_active, draw::rgba{ 76, 22, 22, 225 });
                if (ui::button("unload##cfg", full_w, 28.0f)) {
                    g_Config.unload_requested = true;
                }
                ui::pop_style_color(3);
            } else {
                if (ui::button("save##cfg", half_w, 28.0f)) {
                    ConfigSystem::Save(s_config_name);
                    RefreshConfigList();
                }
                ui::same_line();
                if (ui::button("load##cfg", half_w, 28.0f)) {
                    ConfigSystem::Load(s_config_name);
                }

                if (ui::button("create new##cfg", half_w, 28.0f)) {
                    ConfigSystem::Save(s_config_name);
                    RefreshConfigList();
                }
                ui::same_line();
                ui::push_style_color(ui::style_color::button_bg, draw::rgba{ 120, 35, 35, 180 });
                ui::push_style_color(ui::style_color::button_hovered, draw::rgba{ 145, 42, 42, 200 });
                ui::push_style_color(ui::style_color::button_active, draw::rgba{ 100, 28, 28, 220 });
                if (ui::button("delete##cfg", half_w, 28.0f)) {
                    ConfigSystem::Delete(s_config_name);
                    RefreshConfigList();
                }
                ui::pop_style_color(3);

                ui::push_style_color(ui::style_color::button_bg, draw::rgba{ 92, 28, 28, 190 });
                ui::push_style_color(ui::style_color::button_hovered, draw::rgba{ 118, 35, 35, 210 });
                ui::push_style_color(ui::style_color::button_active, draw::rgba{ 76, 22, 22, 225 });
                if (ui::button("unload##cfg", full_w, 28.0f)) {
                    g_Config.unload_requested = true;
                }
                ui::pop_style_color(3);
            }
            ui::end_group_box();
        }
    };

    const float col_gap = 8.0f;
    const float col_w = (std::max)(150.0f, (avail_w - col_gap) * 0.5f);
    const float col_h = (std::max)(120.0f, avail_h);
    if (BeginPanelChild("##config_col_left", ImVec2(col_w, col_h))) {
        draw_left();
    }
    EndPanelChild();
    ImGui::SameLine(0.0f, col_gap);
    if (BeginPanelChild("##config_col_right", ImVec2(0.0f, col_h))) {
        draw_right();
    }
    EndPanelChild();
}

void menu::draw_settings() {
    const auto [avail_w, avail_h] = ui::get_content_region_avail();
    (void)avail_w;

    const auto draw_left = [&]() {
        float group_w = CurrentGroupWidth();
        if (ui::begin_group_box("runtime debug", group_w)) {
            int vischeck_mode = g_Config.settings.map_vis_check ? 0 : 1;
            static const char* k_vischeck_modes[] = {
                "parser (default)",
                "radar (fallback)"
            };
            DrawSectionHeader("Runtime");
            if (ThemedCombo("vischeck mode##dbg", vischeck_mode, k_vischeck_modes, static_cast<int>(std::size(k_vischeck_modes)))) {
                g_Config.settings.map_vis_check = (vischeck_mode == 0);
            }
            if (g_Config.settings.map_vis_check) {
                ui::text("parser: precise and quick external vischeck");
                ui::text("uses parsed map files (official valve maps only)");
                ui::text(MapVisibility::IsMapTraceActive() ? "map trace: loaded" : "map trace: waiting");
            } else {
                ui::text("radar: uses spotted state from radar visibility");
                ui::text("works on all maps, but can be slow/inaccurate");
                ui::text("map trace: bypassed (radar mode)");
            }
            ui::end_group_box();
        }
    };

    const auto draw_right = [&]() {
        DrawPerformanceDebugPanel(CurrentGroupWidth());
    };

    const float col_gap = 8.0f;
    const float col_w = (std::max)(150.0f, (avail_w - col_gap) * 0.5f);
    const float col_h = (std::max)(120.0f, avail_h);
    if (BeginPanelChild("##debug_col_left", ImVec2(col_w, col_h))) {
        draw_left();
    }
    EndPanelChild();
    ImGui::SameLine(0.0f, col_gap);
    if (BeginPanelChild("##debug_col_right", ImVec2(0.0f, col_h))) {
        draw_right();
    }
    EndPanelChild();
}

void menu::draw_content(float width, float height) {
    if (!BeginPanelChild("##simple_content", ImVec2(width, height))) {
        EndPanelChild();
        return;
    }

    switch (this->m_tab) {
    case tab::combat: this->draw_combat(); break;
    case tab::esp: this->draw_esp(); break;
    case tab::misc: this->draw_misc(); break;
    case tab::config: this->draw_config(); break;
    case tab::settings: this->draw_settings(); break;
    }

    EndPanelChild();
}
