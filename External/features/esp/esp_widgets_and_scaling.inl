static void HandleDraggableWidget(
    bool menu_open,
    float& x_ref,
    float& y_ref,
    float width,
    float height,
    int screen_width,
    int screen_height,
    bool& dragging,
    float& drag_off_x,
    float& drag_off_y
) {
    if (!menu_open) {
        dragging = false;
        return;
    }

    POINT mp{};
    GetCursorPos(&mp);
    const float mx = static_cast<float>(mp.x);
    const float my = static_cast<float>(mp.y);
    const bool lmb = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    const bool hover = (mx >= x_ref && mx <= x_ref + width && my >= y_ref && my <= y_ref + height);

    if (!dragging && lmb && hover) {
        dragging = true;
        drag_off_x = mx - x_ref;
        drag_off_y = my - y_ref;
    }

    if (dragging) {
        if (lmb) {
            x_ref = mx - drag_off_x;
            y_ref = my - drag_off_y;
            const float max_x = (std::max)(0.0f, static_cast<float>(screen_width) - width);
            const float max_y = (std::max)(0.0f, static_cast<float>(screen_height) - height);
            x_ref = (std::clamp)(x_ref, 0.0f, max_x);
            y_ref = (std::clamp)(y_ref, 0.0f, max_y);
        } else {
            dragging = false;
        }
    }
}

namespace {
    struct SpotifyWindowEnumCtx {
        std::string preferred{};
        std::string fallback{};
    };

    struct SpotifyNowPlayingData {
        std::string track_text{ "not playing" };
        bool has_track{ false };
        bool is_playing{ false };
        std::uint64_t progress_ms{ 0 };
        std::uint64_t duration_ms{ 0 };
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> cover_srv{};
        int cover_w{ 0 };
        int cover_h{ 0 };
    };

    enum class SpotifyButtonIcon {
        Prev,
        PlayPause,
        Next
    };

    static std::string WideToUtf8(const std::wstring& wide) {
        if (wide.empty()) {
            return {};
        }
        const int needed = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
        if (needed <= 0) {
            return {};
        }
        std::string utf8{};
        utf8.resize(static_cast<std::size_t>(needed));
        WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), utf8.data(), needed, nullptr, nullptr);
        return utf8;
    }

    static bool IsSpotifyProcessId(DWORD pid) {
        if (pid == 0) {
            return false;
        }
        HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!proc) {
            return false;
        }

        wchar_t path[1024]{};
        DWORD len = static_cast<DWORD>(std::size(path));
        const BOOL ok = QueryFullProcessImageNameW(proc, 0, path, &len);
        CloseHandle(proc);
        if (!ok || len == 0) {
            return false;
        }

        const wchar_t* file = path;
        for (DWORD i = 0; i < len; ++i) {
            if (path[i] == L'\\' || path[i] == L'/') {
                file = path + i + 1;
            }
        }
        return _wcsicmp(file, L"spotify.exe") == 0;
    }

    static BOOL CALLBACK EnumSpotifyWindowsProc(HWND hwnd, LPARAM lp) {
        if (!IsWindowVisible(hwnd)) {
            return TRUE;
        }

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (!IsSpotifyProcessId(pid)) {
            return TRUE;
        }

        const int len = GetWindowTextLengthW(hwnd);
        if (len <= 0 || len > 512) {
            return TRUE;
        }
        std::wstring wtitle{};
        wtitle.resize(static_cast<std::size_t>(len + 1));
        GetWindowTextW(hwnd, wtitle.data(), len + 1);
        wtitle.resize(static_cast<std::size_t>(len));

        std::string title = TrimAscii(WideToUtf8(wtitle));
        if (title.empty()) {
            return TRUE;
        }

        const std::string low = ToLowerAscii(title);
        if (low == "spotify" || low == "spotify premium" || low == "spotify free") {
            return TRUE;
        }

        auto* ctx = reinterpret_cast<SpotifyWindowEnumCtx*>(lp);
        if (!ctx) {
            return TRUE;
        }

        if (ctx->fallback.empty()) {
            ctx->fallback = title;
        }
        if (low.find(" - ") != std::string::npos || low.find(" | ") != std::string::npos || low.find("spotify") == std::string::npos) {
            ctx->preferred = title;
            return FALSE;
        }
        return TRUE;
    }

    static std::string GetSpotifyNowPlayingText() {
        SpotifyWindowEnumCtx ctx{};
        EnumWindows(EnumSpotifyWindowsProc, reinterpret_cast<LPARAM>(&ctx));
        if (!ctx.preferred.empty()) {
            return ctx.preferred;
        } else if (!ctx.fallback.empty()) {
            return ctx.fallback;
        }
        return "not playing";
    }

    static void TapMediaKey(WORD vk) {
        INPUT in[2]{};
        in[0].type = INPUT_KEYBOARD;
        in[0].ki.wVk = vk;
        in[1].type = INPUT_KEYBOARD;
        in[1].ki.wVk = vk;
        in[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, in, sizeof(INPUT));
    }

    static std::string FormatTrackTime(std::uint64_t ms) {
        const std::uint64_t total_seconds = ms / 1000ULL;
        const std::uint64_t minutes = total_seconds / 60ULL;
        const std::uint64_t seconds = total_seconds % 60ULL;
        char out[32]{};
        sprintf_s(out, "%llu:%02llu",
            static_cast<unsigned long long>(minutes),
            static_cast<unsigned long long>(seconds));
        return out;
    }

    static bool TryGetSpotifyFromMediaSession(SpotifyNowPlayingData& out) {
        try {
            static bool winrt_ready = false;
            if (!winrt_ready) {
                try {
                    winrt::init_apartment(winrt::apartment_type::multi_threaded);
                } catch (const winrt::hresult_error& e) {
                    if (e.code() != RPC_E_CHANGED_MODE) {
                        throw;
                    }
                }
                winrt_ready = true;
            }

            using namespace winrt::Windows::Media::Control;
            using namespace winrt::Windows::Storage::Streams;

            const auto manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
            if (!manager) {
                return false;
            }

            auto is_spotify_session = [](const GlobalSystemMediaTransportControlsSession& s) -> bool {
                if (!s) {
                    return false;
                }
                const std::string app_id = ToLowerAscii(winrt::to_string(s.SourceAppUserModelId()));
                return app_id.find("spotify") != std::string::npos;
            };

            GlobalSystemMediaTransportControlsSession session{ nullptr };
            session = manager.GetCurrentSession();
            if (!is_spotify_session(session)) {
                for (const auto& candidate : manager.GetSessions()) {
                    if (is_spotify_session(candidate)) {
                        session = candidate;
                        break;
                    }
                }
            }
            if (!session || !is_spotify_session(session)) {
                return false;
            }

            const auto media = session.TryGetMediaPropertiesAsync().get();
            if (!media) {
                return false;
            }

            const std::string title = TrimAscii(winrt::to_string(media.Title()));
            const std::string artist = TrimAscii(winrt::to_string(media.Artist()));
            if (title.empty() && artist.empty()) {
                return false;
            }

            if (!title.empty() && !artist.empty()) {
                out.track_text = title + " - " + artist;
            } else if (!title.empty()) {
                out.track_text = title;
            } else {
                out.track_text = artist;
            }
            out.has_track = true;

            const auto timeline = session.GetTimelineProperties();
            const std::int64_t end_ticks = timeline.EndTime().count();
            const std::int64_t pos_ticks = timeline.Position().count();
            if (end_ticks > 0) {
                out.duration_ms = static_cast<std::uint64_t>(end_ticks / 10000LL);
                out.progress_ms = static_cast<std::uint64_t>((std::clamp)(pos_ticks, 0LL, end_ticks) / 10000LL);
            }

            const auto playback = session.GetPlaybackInfo();
            out.is_playing = playback &&
                playback.PlaybackStatus() == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;

            const auto thumb_ref = media.Thumbnail();
            if (thumb_ref) {
                const auto stream = thumb_ref.OpenReadAsync().get();
                const std::uint64_t size64 = stream.Size();
                if (size64 > 0 && size64 <= 8ULL * 1024ULL * 1024ULL) {
                    const std::uint32_t size = static_cast<std::uint32_t>(size64);
                    auto reader = DataReader(stream.GetInputStreamAt(0));
                    reader.LoadAsync(size).get();
                    std::vector<std::byte> bytes{};
                    bytes.resize(size);
                    reader.ReadBytes(winrt::array_view<std::uint8_t>(reinterpret_cast<std::uint8_t*>(bytes.data()), size));

                    int iw = 0;
                    int ih = 0;
                    out.cover_srv = draw::load_texture_from_memory(bytes, &iw, &ih);
                    out.cover_w = iw;
                    out.cover_h = ih;
                }
            }

            return true;
        } catch (...) {
            return false;
        }
    }

    static SpotifyNowPlayingData GetSpotifyNowPlayingData() {
        static ULONGLONG last_scan_ms = 0;
        static ULONGLONG last_timeline_base_ms = 0;
        static SpotifyNowPlayingData cached{};

        const ULONGLONG now = GetTickCount64();
        const int refresh_ms = (std::clamp)(g_Config.ui.spotify_refresh_ms, 500, 10000);
        if (last_scan_ms == 0 || (now - last_scan_ms) >= static_cast<ULONGLONG>(refresh_ms)) {
            last_scan_ms = now;

            SpotifyNowPlayingData latest{};
            if (!TryGetSpotifyFromMediaSession(latest)) {
                latest.track_text = GetSpotifyNowPlayingText();
                latest.has_track = latest.track_text != "not playing";
                latest.is_playing = false;
                latest.progress_ms = 0;
                latest.duration_ms = 0;
                latest.cover_srv.Reset();
                latest.cover_w = 0;
                latest.cover_h = 0;
            }

            cached = std::move(latest);
            last_timeline_base_ms = now;
        }

        SpotifyNowPlayingData live = cached;
        if (live.is_playing && live.duration_ms > 0 && last_timeline_base_ms != 0) {
            const ULONGLONG elapsed_ms = now - last_timeline_base_ms;
            const std::uint64_t synced_progress = live.progress_ms + static_cast<std::uint64_t>(elapsed_ms);
            live.progress_ms = (std::min)(synced_progress, live.duration_ms);
        }
        return live;
    }

    static bool DrawSpotifyIconButton(float x, float y, float w, float h, SpotifyButtonIcon icon, bool is_playing) {
        const ui::rect r{ x, y, w, h };
        const bool hovered = g_Config.menu_open && ui::detail::mouse_hovered(r) && !ui::detail::overlay_blocking_input();
        const bool clicked = hovered && ui::detail::mouse_clicked();
        const draw::rgba bg = hovered ? draw::rgba(48, 48, 48, 220) : draw::rgba(24, 24, 24, 220);
        draw::rect_filled(x, y, w, h, bg);
        draw::rect(x, y, w, h, draw::rgba(72, 72, 72, 235), 1.0f);
        const draw::rgba fg = draw::rgba(235, 235, 235, 255);

        const float cx = x + w * 0.5f;
        const float cy = y + h * 0.5f;
        const float s = (std::min)(w, h) * 0.40f;

        if (icon == SpotifyButtonIcon::PlayPause) {
            if (is_playing) {
                const float bar_w = (std::max)(2.0f, s * 0.33f);
                const float bar_h = s * 1.35f;
                const float gap = bar_w * 0.75f;
                draw::rect_filled(cx - gap - bar_w, cy - bar_h * 0.5f, bar_w, bar_h, fg);
                draw::rect_filled(cx + gap, cy - bar_h * 0.5f, bar_w, bar_h, fg);
            } else {
                draw::triangle_filled(
                    cx - s * 0.55f, cy - s * 0.78f,
                    cx - s * 0.55f, cy + s * 0.78f,
                    cx + s * 0.85f, cy,
                    fg
                );
            }
        } else if (icon == SpotifyButtonIcon::Prev) {
            const float bar_w = (std::max)(1.5f, s * 0.23f);
            const float tri_w = s * 0.92f;
            const float tri_h = s * 1.4f;
            const float base_x = cx + tri_w * 0.25f;
            draw::rect_filled(base_x - tri_w - bar_w - 1.0f, cy - tri_h * 0.5f, bar_w, tri_h, fg);
            draw::triangle_filled(
                base_x, cy - tri_h * 0.5f,
                base_x, cy + tri_h * 0.5f,
                base_x - tri_w, cy,
                fg
            );
        } else {
            const float bar_w = (std::max)(1.5f, s * 0.23f);
            const float tri_w = s * 0.92f;
            const float tri_h = s * 1.4f;
            const float base_x = cx - tri_w * 0.25f;
            draw::rect_filled(base_x + tri_w + 1.0f, cy - tri_h * 0.5f, bar_w, tri_h, fg);
            draw::triangle_filled(
                base_x, cy - tri_h * 0.5f,
                base_x, cy + tri_h * 0.5f,
                base_x + tri_w, cy,
                fg
            );
        }

        return clicked;
    }

    static void DrawSpotifyWidget(int screen_width, int screen_height) {
        if (!g_Config.ui.spotify_enabled) {
            return;
        }

        SpotifyNowPlayingData spotify = GetSpotifyNowPlayingData();
        std::string song = spotify.track_text;
        if (song.size() > 72) {
            song.resize(69);
            song += "...";
        }

        float& x = g_Config.ui.spotify_pos_x;
        float& y = g_Config.ui.spotify_pos_y;
        const char* title = "media control";
        const auto title_sz = draw::measure_text(title);
        const auto song_sz = draw::measure_text(song);
        const std::string time_text = (spotify.duration_ms > 0)
            ? (FormatTrackTime(spotify.progress_ms) + " / " + FormatTrackTime(spotify.duration_ms))
            : std::string("live");
        const auto time_sz = draw::measure_text(time_text);

        const float pad = 8.0f;
        const float cover_size = 44.0f;
        const float line_h = title_sz.second + 2.0f;
        const float timeline_h = 6.0f;
        const float btn_h = 22.0f;
        const float btn_w = 30.0f;
        const float btn_gap = 6.0f;
        const float controls_w = btn_w * 3.0f + btn_gap * 2.0f;
        const float text_w = (std::max)(170.0f, (std::max)(song_sz.first, time_sz.first) + 6.0f);
        const float content_w = cover_size + 10.0f + text_w;
        const bool draw_timeline = true;

        float box_w = (std::max)(content_w + pad * 2.0f, controls_w + pad * 2.0f);
        float box_h = pad * 2.0f + line_h * 2.0f;
        if (draw_timeline) {
            box_h += timeline_h + line_h + 6.0f;
        }
        if (g_Config.ui.spotify_show_controls) {
            box_h += btn_h + 8.0f;
        }

        static bool dragging = false;
        static float drag_off_x = 0.0f;
        static float drag_off_y = 0.0f;
        HandleDraggableWidget(
            g_Config.menu_open,
            x,
            y,
            box_w,
            box_h,
            screen_width,
            screen_height,
            dragging,
            drag_off_x,
            drag_off_y
        );

        draw::rect_filled(x, y, box_w, box_h, draw::rgba(12, 12, 12, 208));
        draw::rect(x, y, box_w, box_h, draw::rgba(60, 60, 60, 220), 1.0f);
        const auto accent = ui::get_accent_color();
        draw::rect_filled(x + 1.0f, y + 1.0f, box_w - 2.0f, 1.0f, draw::rgba(accent.r, accent.g, accent.b, 165));

        const float cover_x = x + pad;
        const float cover_y = y + pad;
        if (spotify.cover_srv) {
            draw::rect_textured(cover_x, cover_y, cover_size, cover_size, spotify.cover_srv.Get(), 0.0f, 0.0f, 1.0f, 1.0f, draw::rgba(255, 255, 255, 255));
        } else {
            draw::rect_filled(cover_x, cover_y, cover_size, cover_size, draw::rgba(20, 20, 20, 235));
            draw::rect(cover_x, cover_y, cover_size, cover_size, draw::rgba(70, 70, 70, 220), 1.0f);
            const char* note = "\xE2\x99\xAA";
            const auto note_sz = draw::measure_text(note);
            draw::text<draw::tstyles::outlined>(
                cover_x + (cover_size - note_sz.first) * 0.5f,
                cover_y + (cover_size - note_sz.second) * 0.5f,
                note,
                draw::rgba(210, 210, 210, 255)
            );
        }

        const float text_x = cover_x + cover_size + 10.0f;
        float row_y = y + pad;
        draw::text<draw::tstyles::outlined>(text_x, row_y, title, draw::rgba(232, 232, 232, 255));
        row_y += line_h;
        draw::text<draw::tstyles::outlined>(text_x, row_y, song.c_str(), draw::rgba(220, 220, 220, 255));
        row_y += line_h + 2.0f;

        if (draw_timeline) {
            const float bar_x = text_x;
            const float bar_w = (std::max)(50.0f, x + box_w - pad - bar_x);
            const float bar_y = row_y;
            draw::rect_filled(bar_x, bar_y, bar_w, timeline_h, draw::rgba(30, 30, 30, 230));
            if (spotify.duration_ms > 0) {
                const float progress = (std::clamp)(static_cast<float>(spotify.progress_ms) / static_cast<float>(spotify.duration_ms), 0.0f, 1.0f);
                draw::rect_filled(bar_x, bar_y, bar_w * progress, timeline_h, draw::rgba(accent.r, accent.g, accent.b, 235));
            }
            draw::rect(bar_x, bar_y, bar_w, timeline_h, draw::rgba(65, 65, 65, 230), 1.0f);
            row_y += timeline_h + 3.0f;
            draw::text<draw::tstyles::outlined>(text_x, row_y, time_text.c_str(), draw::rgba(200, 200, 200, 255));
            row_y += line_h + 1.0f;
        }

        if (g_Config.ui.spotify_show_controls) {
            const float controls_x = x + (box_w - controls_w) * 0.5f;
            const float controls_y = y + box_h - btn_h - pad;
            if (DrawSpotifyIconButton(controls_x + 0.0f * (btn_w + btn_gap), controls_y, btn_w, btn_h, SpotifyButtonIcon::Prev, spotify.is_playing)) {
                TapMediaKey(VK_MEDIA_PREV_TRACK);
            }
            if (DrawSpotifyIconButton(controls_x + 1.0f * (btn_w + btn_gap), controls_y, btn_w, btn_h, SpotifyButtonIcon::PlayPause, spotify.is_playing)) {
                TapMediaKey(VK_MEDIA_PLAY_PAUSE);
            }
            if (DrawSpotifyIconButton(controls_x + 2.0f * (btn_w + btn_gap), controls_y, btn_w, btn_h, SpotifyButtonIcon::Next, spotify.is_playing)) {
                TapMediaKey(VK_MEDIA_NEXT_TRACK);
            }
        }
    }

    static void DrawWatermarkWidget(int screen_width, int screen_height) {
        if (!settings::g_misc.watermark) {
            return;
        }

        std::vector<std::string> parts{};
        parts.reserve(4);
        parts.emplace_back("noctryl.win");

        if (g_Config.ui.watermark_show_username) {
            const std::string user = TrimAscii(std::string(g_Config.ui.watermark_username));
            if (!user.empty()) {
                parts.push_back(user);
            }
        }

        if (g_Config.ui.watermark_show_time) {
            std::time_t now = std::time(nullptr);
            std::tm local_tm{};
            localtime_s(&local_tm, &now);
            char time_buf[16]{};
            std::snprintf(time_buf, sizeof(time_buf), "%02d:%02d:%02d", local_tm.tm_hour, local_tm.tm_min, local_tm.tm_sec);
            parts.emplace_back(time_buf);
        }

        if (g_Config.ui.watermark_show_fps) {
            const float dt = draw::get_delta_time();
            const int fps = (dt > 0.0001f) ? static_cast<int>(1.0f / dt) : 0;
            parts.emplace_back(std::to_string((std::max)(0, fps)) + " fps");
        }

        std::string label{};
        for (std::size_t i = 0; i < parts.size(); ++i) {
            if (i != 0) {
                label += " | ";
            }
            label += parts[i];
        }
        if (label.empty()) {
            label = "noctryl.win";
        }

        float& x = settings::g_misc.watermark_pos_x;
        float& y = settings::g_misc.watermark_pos_y;
        const auto text_size = draw::measure_text(label, g_watermark_font);
        const float box_w = text_size.first + 20.0f;
        const float box_h = text_size.second + 12.0f;

        static bool dragging = false;
        static float drag_off_x = 0.0f;
        static float drag_off_y = 0.0f;
        HandleDraggableWidget(
            g_Config.menu_open,
            x,
            y,
            box_w,
            box_h,
            screen_width,
            screen_height,
            dragging,
            drag_off_x,
            drag_off_y
        );

        draw::rect_filled(x, y, box_w, box_h, draw::rgba(12, 12, 12, 215));
        draw::rect(x, y, box_w, box_h, draw::rgba(58, 58, 58, 235), 1.0f);
        const auto accent = ui::get_accent_color();
        draw::rect_filled(x + 1.0f, y + 1.0f, box_w - 2.0f, 1.0f, draw::rgba(accent.r, accent.g, accent.b, 170));
        draw::text<draw::tstyles::outlined>(x + 10.0f, y + 6.0f, label, draw::rgba(230, 230, 230, 255), g_watermark_font);
    }

    static void DrawSpectatorListWidget(const std::vector<std::string>& rows, int screen_width, int screen_height) {
        if (!settings::g_misc.spectator_list) {
            return;
        }

        const std::string title = "spectators";
        float max_text_w = draw::measure_text(title).first;
        for (const std::string& row : rows) {
            max_text_w = (std::max)(max_text_w, draw::measure_text(row).first);
        }

        float& x = settings::g_misc.spectator_pos_x;
        float& y = settings::g_misc.spectator_pos_y;
        const float row_h = 16.0f;
        const float box_w = (std::max)(150.0f, max_text_w + 18.0f);
        const float box_h = 10.0f + row_h + (std::max)(1.0f, static_cast<float>(rows.size())) * row_h + 6.0f;

        static bool dragging = false;
        static float drag_off_x = 0.0f;
        static float drag_off_y = 0.0f;
        HandleDraggableWidget(
            g_Config.menu_open,
            x,
            y,
            box_w,
            box_h,
            screen_width,
            screen_height,
            dragging,
            drag_off_x,
            drag_off_y
        );

        draw::rect_filled(x, y, box_w, box_h, draw::rgba(12, 12, 12, 208));
        draw::rect(x, y, box_w, box_h, draw::rgba(62, 62, 62, 230), 1.0f);
        const auto accent = ui::get_accent_color();
        draw::rect_filled(x + 1.0f, y + 1.0f, box_w - 2.0f, 1.0f, draw::rgba(accent.r, accent.g, accent.b, 165));

        const std::string title_text = title + " (" + std::to_string(static_cast<unsigned long long>(rows.size())) + ")";
        draw::text<draw::tstyles::outlined>(x + 8.0f, y + 6.0f, title_text, draw::rgba(235, 235, 235, 255));

        float row_y = y + 6.0f + row_h;
        if (rows.empty()) {
            draw::text<draw::tstyles::outlined>(x + 8.0f, row_y, "none", draw::rgba(175, 175, 175, 255));
            return;
        }

        for (const std::string& row : rows) {
            draw::text<draw::tstyles::outlined>(x + 8.0f, row_y, row, draw::rgba(225, 225, 225, 255));
            row_y += row_h;
        }
    }

    static void DrawRadarWidget(
        const std::vector<Vector3>& enemy_origins,
        const Vector3& local_origin,
        float local_yaw_deg,
        int screen_width,
        int screen_height
    ) {
        if (!settings::g_misc.radar) {
            return;
        }
        if (!std::isfinite(local_origin.x) || !std::isfinite(local_origin.y)) {
            return;
        }

        settings::g_misc.radar_size = (std::clamp)(settings::g_misc.radar_size, 120.0f, 420.0f);
        settings::g_misc.radar_zoom = (std::clamp)(settings::g_misc.radar_zoom, 4.0f, 40.0f);
        settings::g_misc.radar_opacity = (std::clamp)(settings::g_misc.radar_opacity, 0, 255);

        const float size = settings::g_misc.radar_size;
        float& x = settings::g_misc.radar_pos_x;
        float& y = settings::g_misc.radar_pos_y;
        const float center_x = x + size * 0.5f;
        const float center_y = y + size * 0.5f;
        const float radius = size * 0.5f - 7.0f;

        static bool dragging = false;
        static float drag_off_x = 0.0f;
        static float drag_off_y = 0.0f;
        HandleDraggableWidget(
            g_Config.menu_open,
            x,
            y,
            size,
            size,
            screen_width,
            screen_height,
            dragging,
            drag_off_x,
            drag_off_y
        );

        draw::rect_filled(x, y, size, size, draw::rgba(10, 10, 10, static_cast<std::uint8_t>(settings::g_misc.radar_opacity)));
        draw::rect(x, y, size, size, draw::rgba(60, 60, 60, 230), 1.0f);
        draw::line(x + size * 0.5f, y + 3.0f, x + size * 0.5f, y + size - 3.0f, draw::rgba(42, 42, 42, 220), 1.0f);
        draw::line(x + 3.0f, y + size * 0.5f, x + size - 3.0f, y + size * 0.5f, draw::rgba(42, 42, 42, 220), 1.0f);
        draw::circle(center_x, center_y, radius, draw::rgba(70, 70, 70, 220), 64, 1.0f);
        draw::line(center_x, center_y, center_x, center_y - 14.0f, draw::rgba(225, 225, 225, 210), 2.0f);

        const float yaw_rad = local_yaw_deg * 0.01745329251994329577f;
        const float c = std::cos(yaw_rad);
        const float s = std::sin(yaw_rad);

        for (const Vector3& enemy : enemy_origins) {
            if (!std::isfinite(enemy.x) || !std::isfinite(enemy.y)) {
                continue;
            }

            const float dx = enemy.x - local_origin.x;
            const float dy = enemy.y - local_origin.y;
            const float forward = dx * c + dy * s;
            const float right = -dx * s + dy * c;

            float px = right / settings::g_misc.radar_zoom;
            float py = -forward / settings::g_misc.radar_zoom;
            const float dist = std::sqrt(px * px + py * py);
            if (std::isfinite(dist) && dist > radius) {
                const float k = radius / dist;
                px *= k;
                py *= k;
            }

            draw::circle_filled(center_x + px, center_y + py, 2.6f, draw::rgba(235, 70, 70, 255), 10);
        }
    }
}

namespace {
    struct FontScope {
        bool active{ false };
        ~FontScope() {
            if (active) {
                draw::pop_font();
            }
        }
    };

    struct FixedScreenScale {
        bool enabled{ false };
        Vector2 center{};
        float scale{ 1.0f };
    };

    static Vector2 ApplyFixedScreenScale(const Vector2& p, const FixedScreenScale* fixed_scale) {
        if (!fixed_scale || !fixed_scale->enabled) {
            return p;
        }
        return {
            fixed_scale->center.x + (p.x - fixed_scale->center.x) * fixed_scale->scale,
            fixed_scale->center.y + (p.y - fixed_scale->center.y) * fixed_scale->scale
        };
    }

    static FixedScreenScale BuildFixedPlayerScale(float x, float y, float w, float h) {
        FixedScreenScale out{};
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) || !std::isfinite(h) || w < 1.0f || h < 1.0f) {
            return out;
        }

        // Keep player ESP at a stable on-screen size independent of distance.
        constexpr float k_target_height_px = 170.0f;
        const float raw_scale = k_target_height_px / h;
        const float clamped_scale = (std::clamp)(raw_scale, 0.30f, 4.75f);

        out.enabled = std::isfinite(clamped_scale) && clamped_scale > 0.0f;
        out.center = { x + w * 0.5f, y + h * 0.5f };
        out.scale = out.enabled ? clamped_scale : 1.0f;
        return out;
    }

    static bool ComputeBoneAnchoredScale(
        Memory& mem,
        uintptr_t pawn,
        const view_matrix_t& view_matrix,
        int screen_width,
        int screen_height,
        FixedScreenScale& inout_scale,
        float& out_x,
        float& out_y,
        float& out_w,
        float& out_h
    ) {
        auto read_bone_screen = [&](int bone, Vector2& out) -> bool {
            Vector3 world{};
            return ReadBone(mem, pawn, bone, world) && math::WorldToScreen(world, out, view_matrix, screen_width, screen_height);
        };

        // Use only stable character bones for fixed-size bbox anchor/width.
        // Excluding forearms/hands avoids huge width swings while aiming/spraying.
        static constexpr std::array<int, 15> k_box_bones = {
            0, 1, 2, 3, 4, 5, 6,
            8, 13,
            22, 23, 24, 25, 26, 27
        };

        std::array<Vector2, k_box_bones.size()> points{};
        std::size_t point_count = 0;
        float raw_min_x = 1e9f;
        float raw_min_y = 1e9f;
        float raw_max_x = -1e9f;
        float raw_max_y = -1e9f;
        for (std::size_t i = 0; i < k_box_bones.size(); ++i) {
            Vector2 p{};
            if (!read_bone_screen(k_box_bones[i], p)) {
                continue;
            }
            points[point_count++] = p;
            raw_min_x = (std::min)(raw_min_x, p.x);
            raw_min_y = (std::min)(raw_min_y, p.y);
            raw_max_x = (std::max)(raw_max_x, p.x);
            raw_max_y = (std::max)(raw_max_y, p.y);
        }

        if (point_count < 6) {
            return false;
        }

        Vector2 head{};
        const bool head_ok = read_bone_screen(6, head);
        if (!head_ok) {
            head = { (raw_min_x + raw_max_x) * 0.5f, raw_min_y };
        }

        Vector2 left_foot{};
        Vector2 right_foot{};
        const bool left_ok = read_bone_screen(24, left_foot);
        const bool right_ok = read_bone_screen(27, right_foot);
        Vector2 feet{};
        if (left_ok && right_ok) {
            feet.x = (left_foot.x + right_foot.x) * 0.5f;
            feet.y = (left_foot.y + right_foot.y) * 0.5f;
        } else if (left_ok) {
            feet = left_foot;
        } else if (right_ok) {
            feet = right_foot;
        } else {
            feet = { (raw_min_x + raw_max_x) * 0.5f, raw_max_y };
        }

        const float model_h = std::fabs(feet.y - head.y);
        if (!std::isfinite(model_h) || model_h < 8.0f) {
            return false;
        }

        constexpr float k_target_height_px = 170.0f;
        const float raw_scale = k_target_height_px / model_h;
        const float clamped_scale = (std::clamp)(raw_scale, 0.30f, 4.75f);
        if (!std::isfinite(clamped_scale) || clamped_scale <= 0.0f) {
            return false;
        }

        Vector2 pelvis{};
        const bool pelvis_ok = read_bone_screen(0, pelvis);
        const float anchor_x = pelvis_ok ? pelvis.x : feet.x;
        const float anchor_y = feet.y;
        // Foot-anchor keeps fixed-size overlay glued to the model instead of drifting.
        inout_scale.center = { anchor_x, anchor_y };
        inout_scale.scale = clamped_scale;
        inout_scale.enabled = true;

        float min_x = 1e9f;
        float min_y = 1e9f;
        float max_x = -1e9f;
        float max_y = -1e9f;
        for (std::size_t i = 0; i < point_count; ++i) {
            const Vector2 s = ApplyFixedScreenScale(points[i], &inout_scale);
            min_x = (std::min)(min_x, s.x);
            min_y = (std::min)(min_y, s.y);
            max_x = (std::max)(max_x, s.x);
            max_y = (std::max)(max_y, s.y);
        }

        if (!(max_x > min_x && max_y > min_y)) {
            return false;
        }

        const float h = max_y - min_y;
        const float side_pad = (std::clamp)(h * 0.045f, 1.5f, 12.0f);
        const float top_pad = (std::clamp)(h * 0.02f, 0.5f, 6.0f);
        const float bottom_pad = (std::clamp)(h * 0.04f, 1.0f, 10.0f);
        min_x -= side_pad;
        max_x += side_pad;
        min_y -= top_pad;
        max_y += bottom_pad;

        // Prevent occasional ultra-wide boxes from bone read outliers.
        {
            const float box_h = max_y - min_y;
            const float box_w = max_x - min_x;
            if (std::isfinite(box_h) && std::isfinite(box_w) && box_h > 1.0f) {
                const float min_w = box_h * 0.26f;
                const float max_w = box_h * 0.56f;
                const float clamped_w = (std::clamp)(box_w, min_w, max_w);
                const float cx = (min_x + max_x) * 0.5f;
                min_x = cx - clamped_w * 0.5f;
                max_x = cx + clamped_w * 0.5f;
            }
        }

        out_x = min_x;
        out_y = min_y;
        out_w = max_x - min_x;
        out_h = max_y - min_y;

        if (!std::isfinite(out_w) || !std::isfinite(out_h) || out_w < 1.0f || out_h < 1.0f) {
            return false;
        }
        return true;
    }

    static void ApplyFixedScaleToBounds(float& x, float& y, float& w, float& h, const FixedScreenScale* fixed_scale) {
        if (!fixed_scale || !fixed_scale->enabled) {
            return;
        }

        const Vector2 tl = ApplyFixedScreenScale(Vector2{ x, y }, fixed_scale);
        const Vector2 br = ApplyFixedScreenScale(Vector2{ x + w, y + h }, fixed_scale);
        const float nx = (std::min)(tl.x, br.x);
        const float ny = (std::min)(tl.y, br.y);
        const float nw = std::fabs(br.x - tl.x);
        const float nh = std::fabs(br.y - tl.y);
        if (!std::isfinite(nx) || !std::isfinite(ny) || !std::isfinite(nw) || !std::isfinite(nh) || nw < 1.0f || nh < 1.0f) {
            return;
        }
        x = nx;
        y = ny;
        w = nw;
        h = nh;
    }
}
