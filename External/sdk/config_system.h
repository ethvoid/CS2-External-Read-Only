#pragma once

#include "config.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>
#include <shlobj.h>
#include <windows.h>

namespace ConfigSystem {
    namespace detail {
        constexpr std::uint32_t k_version = 12u;

        inline std::filesystem::path GetConfigFolder() {
            char path[MAX_PATH]{};
            if (SHGetFolderPathA(nullptr, CSIDL_MYDOCUMENTS, nullptr, 0, path) != S_OK) {
                return {};
            }
            return std::filesystem::path(path) / "noctryl.win";
        }

        inline std::filesystem::path GetAutoloadFilePath() {
            const std::filesystem::path folder = GetConfigFolder();
            if (folder.empty()) {
                return {};
            }
            return folder / "autoload.txt";
        }

        inline int HexToNibble(char c) {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        }

        template <typename T>
        std::string EncodePodHex(const T& value) {
            static_assert(std::is_trivially_copyable_v<T>, "EncodePodHex requires trivially copyable type");
            const auto* bytes = reinterpret_cast<const unsigned char*>(&value);
            static constexpr char k_hex[] = "0123456789ABCDEF";
            std::string out;
            out.resize(sizeof(T) * 2);
            for (size_t i = 0; i < sizeof(T); ++i) {
                out[i * 2] = k_hex[(bytes[i] >> 4) & 0xF];
                out[i * 2 + 1] = k_hex[bytes[i] & 0xF];
            }
            return out;
        }

        template <typename T>
        bool DecodePodHex(std::string_view hex, T& out_value) {
            static_assert(std::is_trivially_copyable_v<T>, "DecodePodHex requires trivially copyable type");
            if (hex.size() != sizeof(T) * 2) {
                return false;
            }

            auto* bytes = reinterpret_cast<unsigned char*>(&out_value);
            for (size_t i = 0; i < sizeof(T); ++i) {
                const int hi = HexToNibble(hex[i * 2]);
                const int lo = HexToNibble(hex[i * 2 + 1]);
                if (hi < 0 || lo < 0) {
                    return false;
                }
                bytes[i] = static_cast<unsigned char>((hi << 4) | lo);
            }
            return true;
        }

        template <typename T>
        bool DecodePodHexLoose(std::string_view hex, T& out_value) {
            static_assert(std::is_trivially_copyable_v<T>, "DecodePodHexLoose requires trivially copyable type");
            if (hex.empty() || (hex.size() % 2) != 0 || hex.size() > sizeof(T) * 2) {
                return false;
            }

            const size_t byte_count = hex.size() / 2;
            auto* bytes = reinterpret_cast<unsigned char*>(&out_value);
            for (size_t i = 0; i < byte_count; ++i) {
                const int hi = HexToNibble(hex[i * 2]);
                const int lo = HexToNibble(hex[i * 2 + 1]);
                if (hi < 0 || lo < 0) {
                    return false;
                }
                bytes[i] = static_cast<unsigned char>((hi << 4) | lo);
            }
            return true;
        }

        inline std::size_t SkipJsonWhitespace(std::string_view json, std::size_t pos) {
            while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos])) != 0) {
                ++pos;
            }
            return pos;
        }

        inline bool ParseJsonString(std::string_view json, std::size_t start_quote_pos, std::string& out_value, std::size_t* out_end_pos = nullptr) {
            if (start_quote_pos >= json.size() || json[start_quote_pos] != '"') {
                return false;
            }
            std::string out{};
            out.reserve(64);
            for (std::size_t i = start_quote_pos + 1; i < json.size(); ++i) {
                const char c = json[i];
                if (c == '"') {
                    out_value = std::move(out);
                    if (out_end_pos) {
                        *out_end_pos = i + 1;
                    }
                    return true;
                }
                if (c == '\\') {
                    if (i + 1 >= json.size()) {
                        return false;
                    }
                    const char e = json[++i];
                    switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    default:
                        // We keep parser lightweight: unsupported escapes are considered invalid.
                        return false;
                    }
                    continue;
                }
                out.push_back(c);
            }
            return false;
        }

        inline std::string EscapeJsonString(std::string_view input) {
            std::string out{};
            out.reserve(input.size() + 8);
            for (char c : input) {
                switch (c) {
                case '\\': out += "\\\\"; break;
                case '"':  out += "\\\""; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:   out.push_back(c); break;
                }
            }
            return out;
        }

        inline bool ExtractJsonStringField(std::string_view json, std::string_view key, std::string& out_value) {
            const std::string token = "\"" + std::string(key) + "\"";
            std::size_t pos = json.find(token);
            if (pos == std::string_view::npos) return false;
            pos = json.find(':', pos + token.size());
            if (pos == std::string_view::npos) return false;
            pos = SkipJsonWhitespace(json, pos + 1);
            return ParseJsonString(json, pos, out_value);
        }

        inline bool ExtractJsonUIntField(std::string_view json, std::string_view key, std::uint32_t& out_value) {
            const std::string token = "\"" + std::string(key) + "\"";
            size_t pos = json.find(token);
            if (pos == std::string_view::npos) return false;
            pos = json.find(':', pos + token.size());
            if (pos == std::string_view::npos) return false;
            ++pos;
            while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos])) != 0) {
                ++pos;
            }

            size_t end = pos;
            while (end < json.size() && std::isdigit(static_cast<unsigned char>(json[end])) != 0) {
                ++end;
            }
            if (end == pos) return false;

            std::uint64_t value = 0;
            for (size_t i = pos; i < end; ++i) {
                const unsigned digit = static_cast<unsigned>(json[i] - '0');
                if (value > (std::numeric_limits<std::uint32_t>::max() - digit) / 10ULL) {
                    return false;
                }
                value = value * 10ULL + digit;
            }
            out_value = static_cast<std::uint32_t>(value);
            return true;
        }

        inline bool ExtractJsonBoolField(std::string_view json, std::string_view key, bool& out_value) {
            const std::string token = "\"" + std::string(key) + "\"";
            std::size_t pos = json.find(token);
            if (pos == std::string_view::npos) return false;
            pos = json.find(':', pos + token.size());
            if (pos == std::string_view::npos) return false;
            pos = SkipJsonWhitespace(json, pos + 1);
            if (pos >= json.size()) return false;

            if (json.substr(pos, 4) == "true") {
                out_value = true;
                return true;
            }
            if (json.substr(pos, 5) == "false") {
                out_value = false;
                return true;
            }
            if (json[pos] == '1') {
                out_value = true;
                return true;
            }
            if (json[pos] == '0') {
                out_value = false;
                return true;
            }
            return false;
        }

        inline bool ExtractJsonIntField(std::string_view json, std::string_view key, int& out_value) {
            const std::string token = "\"" + std::string(key) + "\"";
            std::size_t pos = json.find(token);
            if (pos == std::string_view::npos) return false;
            pos = json.find(':', pos + token.size());
            if (pos == std::string_view::npos) return false;
            pos = SkipJsonWhitespace(json, pos + 1);
            if (pos >= json.size()) return false;

            bool neg = false;
            if (json[pos] == '-') {
                neg = true;
                ++pos;
            }
            if (pos >= json.size() || std::isdigit(static_cast<unsigned char>(json[pos])) == 0) {
                return false;
            }

            std::int64_t value = 0;
            while (pos < json.size() && std::isdigit(static_cast<unsigned char>(json[pos])) != 0) {
                const int digit = static_cast<int>(json[pos] - '0');
                value = value * 10 + digit;
                if (value > static_cast<std::int64_t>(std::numeric_limits<int>::max()) + 1LL) {
                    return false;
                }
                ++pos;
            }
            if (neg) {
                value = -value;
            }
            if (value < static_cast<std::int64_t>(std::numeric_limits<int>::min())
                || value > static_cast<std::int64_t>(std::numeric_limits<int>::max())) {
                return false;
            }
            out_value = static_cast<int>(value);
            return true;
        }

        inline std::string SanitizeConfigName(std::string_view raw) {
            std::string out;
            out.reserve(raw.size());

            for (char c : raw) {
                const bool ok =
                    (c >= 'a' && c <= 'z') ||
                    (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') ||
                    c == '_' || c == '-' || c == ' ';
                if (ok) {
                    out.push_back(c);
                } else {
                    out.push_back('_');
                }
            }

            while (!out.empty() && out.front() == ' ') out.erase(out.begin());
            while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
            if (out.empty()) {
                out = "default";
            }
            return out;
        }

        inline bool CopyTextToClipboard(std::string_view text) {
            if (!OpenClipboard(nullptr)) {
                return false;
            }

            if (!EmptyClipboard()) {
                CloseClipboard();
                return false;
            }

            const std::size_t bytes = text.size() + 1;
            HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, bytes);
            if (!hmem) {
                CloseClipboard();
                return false;
            }

            void* dst = GlobalLock(hmem);
            if (!dst) {
                GlobalFree(hmem);
                CloseClipboard();
                return false;
            }
            std::memcpy(dst, text.data(), text.size());
            static_cast<char*>(dst)[text.size()] = '\0';
            GlobalUnlock(hmem);

            if (!SetClipboardData(CF_TEXT, hmem)) {
                GlobalFree(hmem);
                CloseClipboard();
                return false;
            }
            CloseClipboard();
            return true;
        }

        inline bool ReadTextFromClipboard(std::string& out_text) {
            out_text.clear();
            if (!OpenClipboard(nullptr)) {
                return false;
            }

            if (IsClipboardFormatAvailable(CF_TEXT)) {
                HANDLE h = GetClipboardData(CF_TEXT);
                if (!h) {
                    CloseClipboard();
                    return false;
                }
                const char* ptr = static_cast<const char*>(GlobalLock(h));
                if (!ptr) {
                    CloseClipboard();
                    return false;
                }
                out_text = ptr;
                GlobalUnlock(h);
                CloseClipboard();
                return !out_text.empty();
            }

            if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
                HANDLE h = GetClipboardData(CF_UNICODETEXT);
                if (!h) {
                    CloseClipboard();
                    return false;
                }
                const wchar_t* wptr = static_cast<const wchar_t*>(GlobalLock(h));
                if (!wptr) {
                    CloseClipboard();
                    return false;
                }
                const int needed = WideCharToMultiByte(CP_UTF8, 0, wptr, -1, nullptr, 0, nullptr, nullptr);
                if (needed <= 1) {
                    GlobalUnlock(h);
                    CloseClipboard();
                    return false;
                }
                std::string utf8{};
                utf8.resize(static_cast<std::size_t>(needed - 1));
                WideCharToMultiByte(CP_UTF8, 0, wptr, -1, utf8.data(), needed, nullptr, nullptr);
                GlobalUnlock(h);
                out_text = std::move(utf8);
                CloseClipboard();
                return !out_text.empty();
            }

            CloseClipboard();
            return false;
        }

        inline bool ValidateConfigJson(std::string_view json_text) {
            std::uint32_t version = 0;
            if (!ExtractJsonUIntField(json_text, "version", version) || version != k_version) {
                return false;
            }

            Config temp = g_Config;
            std::string encoded{};
            if (!ExtractJsonStringField(json_text, "combat", encoded) || !DecodePodHex(encoded, temp.combat)) return false;
            if (!ExtractJsonStringField(json_text, "esp", encoded) || !DecodePodHex(encoded, temp.esp)) return false;
            if (!ExtractJsonStringField(json_text, "misc", encoded) || !DecodePodHex(encoded, temp.misc)) return false;
            if (!ExtractJsonStringField(json_text, "nade_helper", encoded) || !DecodePodHex(encoded, temp.nade_helper)) return false;
            if (!ExtractJsonStringField(json_text, "settings", encoded) || !DecodePodHexLoose(encoded, temp.settings)) return false;
            if (!ExtractJsonStringField(json_text, "current_weapon_group", encoded) || !DecodePodHex(encoded, temp.current_weapon_group)) return false;
            return true;
        }

        inline bool WriteTextFile(const std::filesystem::path& path, std::string_view text) {
            std::ofstream file(path, std::ios::trunc);
            if (!file.is_open()) {
                return false;
            }
            file << text;
            return static_cast<bool>(file);
        }

        inline bool ReadTextFile(const std::filesystem::path& path, std::string& out) {
            std::ifstream file(path);
            if (!file.is_open()) {
                return false;
            }
            out.assign((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            return !out.empty();
        }
    }

    inline bool Save(std::string name) {
        name = detail::SanitizeConfigName(name);

        const std::filesystem::path folder = detail::GetConfigFolder();
        if (folder.empty()) {
            return false;
        }

        std::error_code ec;
        std::filesystem::create_directories(folder, ec);
        if (ec) {
            return false;
        }

        std::ofstream file(folder / (name + ".json"), std::ios::trunc);
        if (!file.is_open()) {
            return false;
        }

        const int menu_background_style = std::clamp(g_Config.ui.menu_background_style, 0, 2);
        const bool menu_snow_enabled = (menu_background_style == 1);

        file << "{\n";
        file << "  \"format\": \"project69_config\",\n";
        file << "  \"version\": " << detail::k_version << ",\n";
        file << "  \"combat\": \"" << detail::EncodePodHex(g_Config.combat) << "\",\n";
        file << "  \"esp\": \"" << detail::EncodePodHex(g_Config.esp) << "\",\n";
        file << "  \"misc\": \"" << detail::EncodePodHex(g_Config.misc) << "\",\n";
        file << "  \"nade_helper\": \"" << detail::EncodePodHex(g_Config.nade_helper) << "\",\n";
        file << "  \"settings\": \"" << detail::EncodePodHex(g_Config.settings) << "\",\n";
        file << "  \"current_weapon_group\": \"" << detail::EncodePodHex(g_Config.current_weapon_group) << "\",\n";
        file << "  \"ui_menu_snow\": " << (menu_snow_enabled ? "true" : "false") << ",\n";
        file << "  \"ui_menu_background_style\": " << menu_background_style << ",\n";
        file << "  \"ui_tooltips\": " << (g_Config.ui.tooltips ? "true" : "false") << ",\n";
        file << "  \"ui_wm_show_username\": " << (g_Config.ui.watermark_show_username ? "true" : "false") << ",\n";
        file << "  \"ui_wm_show_time\": " << (g_Config.ui.watermark_show_time ? "true" : "false") << ",\n";
        file << "  \"ui_wm_show_fps\": " << (g_Config.ui.watermark_show_fps ? "true" : "false") << ",\n";
        file << "  \"ui_wm_username\": \"" << detail::EscapeJsonString(g_Config.ui.watermark_username) << "\",\n";
        file << "  \"ui_spotify_enabled\": " << (g_Config.ui.spotify_enabled ? "true" : "false") << ",\n";
        file << "  \"ui_spotify_show_progress\": " << (g_Config.ui.spotify_show_progress ? "true" : "false") << ",\n";
        file << "  \"ui_spotify_show_controls\": " << (g_Config.ui.spotify_show_controls ? "true" : "false") << ",\n";
        file << "  \"ui_spotify_refresh_ms\": " << g_Config.ui.spotify_refresh_ms << ",\n";
        file << "  \"ui_spotify_pos_x\": " << static_cast<int>(g_Config.ui.spotify_pos_x) << ",\n";
        file << "  \"ui_spotify_pos_y\": " << static_cast<int>(g_Config.ui.spotify_pos_y) << ",\n";
        file << "  \"ui_spotify_token\": \"" << detail::EscapeJsonString(g_Config.ui.spotify_token) << "\",\n";
        file << "  \"ui_weapon_icon_source\": " << std::clamp(g_Config.ui.weapon_icon_source, 0, 1) << ",\n";
        file << "  \"ui_flash_collision_overlay\": " << (g_Config.ui.flash_collision_overlay ? "true" : "false") << ",\n";
        file << "  \"ui_flash_black_overlay\": " << (g_Config.ui.flash_black_overlay ? "true" : "false") << ",\n";
        file << "  \"ui_flash_black_overlay_max_alpha\": " << std::clamp(g_Config.ui.flash_black_overlay_max_alpha, 0, 255) << ",\n";
        file << "  \"ui_visuals_bomb_color\": \"" << detail::EncodePodHex(g_Config.ui.visuals_bomb_color) << "\",\n";
        file << "  \"ui_visuals_aimbot_fov\": " << (g_Config.ui.visuals_aimbot_fov ? "true" : "false") << ",\n";
        file << "  \"ui_visuals_aimbot_fov_color\": \"" << detail::EncodePodHex(g_Config.ui.visuals_aimbot_fov_color) << "\",\n";
        file << "  \"ui_visuals_sniper_crosshair\": " << (g_Config.ui.visuals_sniper_crosshair ? "true" : "false") << ",\n";
        file << "  \"ui_visuals_sniper_crosshair_color\": \"" << detail::EncodePodHex(g_Config.ui.visuals_sniper_crosshair_color) << "\",\n";
        file << "  \"ui_visuals_sniper_crosshair_color\": \"" << detail::EncodePodHex(g_Config.ui.visuals_sniper_crosshair_color) << "\"\n";
        file << "}\n";
        return static_cast<bool>(file);
    }

    inline bool Load(std::string name) {
        name = detail::SanitizeConfigName(name);

        const std::filesystem::path folder = detail::GetConfigFolder();
        if (folder.empty()) {
            return false;
        }

        std::ifstream file(folder / (name + ".json"));
        if (!file.is_open()) {
            return false;
        }

        const std::string json((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        if (json.empty()) {
            return false;
        }

        std::uint32_t version = 0;
        if (!detail::ExtractJsonUIntField(json, "version", version) || version != detail::k_version) {
            return false;
        }

        Config temp = g_Config;
        std::string encoded{};

        if (!detail::ExtractJsonStringField(json, "combat", encoded) || !detail::DecodePodHex(encoded, temp.combat)) return false;
        if (!detail::ExtractJsonStringField(json, "esp", encoded) || !detail::DecodePodHex(encoded, temp.esp)) return false;
        if (!detail::ExtractJsonStringField(json, "misc", encoded) || !detail::DecodePodHex(encoded, temp.misc)) return false;
        if (!detail::ExtractJsonStringField(json, "nade_helper", encoded) || !detail::DecodePodHex(encoded, temp.nade_helper)) return false;
        if (!detail::ExtractJsonStringField(json, "settings", encoded) || !detail::DecodePodHexLoose(encoded, temp.settings)) return false;
        if (!detail::ExtractJsonStringField(json, "current_weapon_group", encoded) || !detail::DecodePodHex(encoded, temp.current_weapon_group)) return false;

        const bool current_menu = g_Config.menu_open;
        const bool current_unload_requested = g_Config.unload_requested;

        temp.current_weapon_group = std::clamp(
            temp.current_weapon_group,
            0,
            static_cast<int>(settings::combat::k_group_count) - 1
        );

        g_Config.combat = temp.combat;
        g_Config.esp = temp.esp;
        g_Config.misc = temp.misc;
        g_Config.nade_helper = temp.nade_helper;
        g_Config.settings = temp.settings;
        g_Config.settings.gpu_priority_mode = std::clamp(g_Config.settings.gpu_priority_mode, 0, 3);
        g_Config.current_weapon_group = temp.current_weapon_group;
        g_Config.menu_open = current_menu;
        g_Config.unload_requested = current_unload_requested;
        std::strncpy(g_Config.configs.current_config, name.c_str(), sizeof(g_Config.configs.current_config) - 1);
        g_Config.configs.current_config[sizeof(g_Config.configs.current_config) - 1] = '\0';

        bool b = false;
        int iv = 0;
        bool has_menu_background_style = false;
        std::string sv{};
        if (detail::ExtractJsonBoolField(json, "ui_menu_snow", b)) g_Config.ui.menu_snow = b;
        if (detail::ExtractJsonIntField(json, "ui_menu_background_style", iv)) {
            g_Config.ui.menu_background_style = std::clamp(iv, 0, 2);
            has_menu_background_style = true;
        }
        if (!has_menu_background_style) {
            g_Config.ui.menu_background_style = g_Config.ui.menu_snow ? 1 : 0;
        }
        g_Config.ui.menu_snow = (g_Config.ui.menu_background_style == 1);
        if (detail::ExtractJsonBoolField(json, "ui_tooltips", b)) g_Config.ui.tooltips = b;
        if (detail::ExtractJsonBoolField(json, "ui_wm_show_username", b)) g_Config.ui.watermark_show_username = b;
        if (detail::ExtractJsonBoolField(json, "ui_wm_show_time", b)) g_Config.ui.watermark_show_time = b;
        if (detail::ExtractJsonBoolField(json, "ui_wm_show_fps", b)) g_Config.ui.watermark_show_fps = b;
        if (detail::ExtractJsonStringField(json, "ui_wm_username", sv)) {
            std::strncpy(g_Config.ui.watermark_username, sv.c_str(), sizeof(g_Config.ui.watermark_username) - 1);
            g_Config.ui.watermark_username[sizeof(g_Config.ui.watermark_username) - 1] = '\0';
        }
        if (detail::ExtractJsonBoolField(json, "ui_spotify_enabled", b)) g_Config.ui.spotify_enabled = b;
        if (detail::ExtractJsonBoolField(json, "ui_spotify_show_progress", b)) g_Config.ui.spotify_show_progress = b;
        if (detail::ExtractJsonBoolField(json, "ui_spotify_show_controls", b)) g_Config.ui.spotify_show_controls = b;
        if (detail::ExtractJsonIntField(json, "ui_spotify_refresh_ms", iv)) {
            g_Config.ui.spotify_refresh_ms = std::clamp(iv, 500, 10000);
        }
        if (detail::ExtractJsonIntField(json, "ui_spotify_pos_x", iv)) g_Config.ui.spotify_pos_x = static_cast<float>(iv);
        if (detail::ExtractJsonIntField(json, "ui_spotify_pos_y", iv)) g_Config.ui.spotify_pos_y = static_cast<float>(iv);
        if (detail::ExtractJsonStringField(json, "ui_spotify_token", sv)) {
            std::strncpy(g_Config.ui.spotify_token, sv.c_str(), sizeof(g_Config.ui.spotify_token) - 1);
            g_Config.ui.spotify_token[sizeof(g_Config.ui.spotify_token) - 1] = '\0';
        }
        if (detail::ExtractJsonIntField(json, "ui_weapon_icon_source", iv)) {
            g_Config.ui.weapon_icon_source = std::clamp(iv, 0, 1);
        } else {
            g_Config.ui.weapon_icon_source = std::clamp(g_Config.ui.weapon_icon_source, 0, 1);
        }
        if (detail::ExtractJsonBoolField(json, "ui_flash_collision_overlay", b)) {
            g_Config.ui.flash_collision_overlay = b;
        }
        if (detail::ExtractJsonBoolField(json, "ui_flash_black_overlay", b)) {
            g_Config.ui.flash_black_overlay = b;
        }
        if (detail::ExtractJsonIntField(json, "ui_flash_black_overlay_max_alpha", iv)) {
            g_Config.ui.flash_black_overlay_max_alpha = std::clamp(iv, 0, 255);
        }
        if (detail::ExtractJsonStringField(json, "ui_visuals_bomb_color", sv)) {
            draw::rgba loaded_color{};
            if (detail::DecodePodHex(sv, loaded_color)) {
                g_Config.ui.visuals_bomb_color = loaded_color;
            }
        }
        if (detail::ExtractJsonBoolField(json, "ui_visuals_aimbot_fov", b)) {
            g_Config.ui.visuals_aimbot_fov = b;
        }
        if (detail::ExtractJsonStringField(json, "ui_visuals_aimbot_fov_color", sv)) {
            draw::rgba loaded_color{};
            if (detail::DecodePodHex(sv, loaded_color)) {
                g_Config.ui.visuals_aimbot_fov_color = loaded_color;
            }
        }
        if (detail::ExtractJsonBoolField(json, "ui_visuals_sniper_crosshair", b)) {
            g_Config.ui.visuals_sniper_crosshair = b;
        }
        if (detail::ExtractJsonStringField(json, "ui_visuals_sniper_crosshair_color", sv)) {
            draw::rgba loaded_color{};
            if (detail::DecodePodHex(sv, loaded_color)) {
                g_Config.ui.visuals_sniper_crosshair_color = loaded_color;
            }
        }
        return true;
    }

    inline std::vector<std::string> ListConfigs() {
        std::vector<std::string> names{};
        const std::filesystem::path folder = detail::GetConfigFolder();
        if (folder.empty()) {
            return names;
        }

        std::error_code ec{};
        if (!std::filesystem::exists(folder, ec) || ec) {
            return names;
        }

        for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
            const auto& entry = *it;
            if (!entry.is_regular_file(ec) || ec) {
                ec.clear();
                continue;
            }
            if (entry.path().extension() == ".json") {
                names.push_back(entry.path().stem().string());
            }
        }

        std::sort(names.begin(), names.end());
        names.erase(std::unique(names.begin(), names.end()), names.end());
        return names;
    }

    inline bool Delete(std::string name) {
        name = detail::SanitizeConfigName(name);
        const std::filesystem::path folder = detail::GetConfigFolder();
        if (folder.empty()) {
            return false;
        }
        std::error_code ec{};
        return std::filesystem::remove(folder / (name + ".json"), ec) && !ec;
    }

    inline bool ExportToClipboard(std::string name) {
        name = detail::SanitizeConfigName(name);
        const std::filesystem::path folder = detail::GetConfigFolder();
        if (folder.empty()) {
            return false;
        }
        std::string content{};
        if (!detail::ReadTextFile(folder / (name + ".json"), content)) {
            return false;
        }
        return detail::CopyTextToClipboard(content);
    }

    inline bool ImportFromClipboard(std::string name) {
        name = detail::SanitizeConfigName(name);
        std::string json{};
        if (!detail::ReadTextFromClipboard(json)) {
            return false;
        }
        if (!detail::ValidateConfigJson(json)) {
            return false;
        }
        const std::filesystem::path folder = detail::GetConfigFolder();
        if (folder.empty()) {
            return false;
        }
        std::error_code ec{};
        std::filesystem::create_directories(folder, ec);
        if (ec) {
            return false;
        }
        return detail::WriteTextFile(folder / (name + ".json"), json);
    }

    inline bool SetAutoload(std::string name) {
        name = detail::SanitizeConfigName(name);
        const std::filesystem::path folder = detail::GetConfigFolder();
        const std::filesystem::path autoload = detail::GetAutoloadFilePath();
        if (folder.empty() || autoload.empty()) {
            return false;
        }
        std::error_code ec{};
        std::filesystem::create_directories(folder, ec);
        if (ec) {
            return false;
        }
        if (!detail::WriteTextFile(autoload, name)) {
            return false;
        }
        g_Config.configs.autoload_enabled = true;
        std::strncpy(g_Config.configs.autoload_config, name.c_str(), sizeof(g_Config.configs.autoload_config) - 1);
        g_Config.configs.autoload_config[sizeof(g_Config.configs.autoload_config) - 1] = '\0';
        return true;
    }

    inline bool ClearAutoload() {
        const std::filesystem::path autoload = detail::GetAutoloadFilePath();
        if (autoload.empty()) {
            return false;
        }
        std::error_code ec{};
        const bool removed = std::filesystem::remove(autoload, ec);
        (void)removed;
        g_Config.configs.autoload_enabled = false;
        std::strncpy(g_Config.configs.autoload_config, "default", sizeof(g_Config.configs.autoload_config) - 1);
        g_Config.configs.autoload_config[sizeof(g_Config.configs.autoload_config) - 1] = '\0';
        return !ec;
    }

    inline bool RefreshAutoloadState() {
        const std::filesystem::path autoload = detail::GetAutoloadFilePath();
        if (autoload.empty()) {
            g_Config.configs.autoload_enabled = false;
            return false;
        }

        std::ifstream file(autoload);
        if (!file.is_open()) {
            g_Config.configs.autoload_enabled = false;
            return false;
        }
        std::string name{};
        std::getline(file, name);
        name = detail::SanitizeConfigName(name);
        g_Config.configs.autoload_enabled = !name.empty();
        std::strncpy(g_Config.configs.autoload_config, name.c_str(), sizeof(g_Config.configs.autoload_config) - 1);
        g_Config.configs.autoload_config[sizeof(g_Config.configs.autoload_config) - 1] = '\0';
        return g_Config.configs.autoload_enabled;
    }

    inline bool TryApplyAutoload() {
        if (!RefreshAutoloadState() || !g_Config.configs.autoload_enabled) {
            return false;
        }
        return Load(g_Config.configs.autoload_config);
    }
}
