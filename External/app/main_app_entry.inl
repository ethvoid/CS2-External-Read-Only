static bool IsCurrentProcessElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }

    TOKEN_ELEVATION elevation{};
    DWORD out_size = 0;
    const BOOL ok = GetTokenInformation(
        token,
        TokenElevation,
        &elevation,
        static_cast<DWORD>(sizeof(elevation)),
        &out_size
    );
    CloseHandle(token);
    return ok != FALSE && elevation.TokenIsElevated != 0;
}

static std::wstring GetProcessCommandLineArgs() {
    const wchar_t* cmd = GetCommandLineW();
    if (!cmd) {
        return {};
    }

    const wchar_t* p = cmd;
    if (*p == L'"') {
        ++p;
        while (*p && *p != L'"') {
            ++p;
        }
        if (*p == L'"') {
            ++p;
        }
    } else {
        while (*p && *p != L' ' && *p != L'\t') {
            ++p;
        }
    }

    while (*p == L' ' || *p == L'\t') {
        ++p;
    }

    return std::wstring(p);
}

static bool EnsureAdminStartup() {
    if (IsCurrentProcessElevated()) {
        return true;
    }

    wchar_t exe_path[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exe_path, static_cast<DWORD>(std::size(exe_path))) == 0 || !exe_path[0]) {
        MessageBoxW(nullptr, L"Failed to resolve executable path for elevation.", L"project69", MB_OK | MB_ICONERROR);
        return false;
    }

    const std::wstring args = GetProcessCommandLineArgs();
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = exe_path;
    sei.lpParameters = args.empty() ? nullptr : args.c_str();
    sei.nShow = SW_SHOWNORMAL;

    if (!ShellExecuteExW(&sei)) {
        MessageBoxW(nullptr, L"Administrator privileges are required. Please allow the UAC prompt.", L"project69", MB_OK | MB_ICONWARNING);
        return false;
    }

    if (sei.hProcess) {
        CloseHandle(sei.hProcess);
    }
    return false;
}

int main() {
    if (!EnsureAdminStartup()) {
        return 0;
    }

    struct TimerResolutionGuard {
        bool active{ false };
        TimerResolutionGuard() : active(timeBeginPeriod(1) == TIMERR_NOERROR) {}
        ~TimerResolutionGuard() {
            if (active) {
                timeEndPeriod(1);
            }
        }
    } timer_resolution_guard;

    const auto IsEnvEnabled = [](const char* name) -> bool {
        if (!name || !name[0]) {
            return false;
        }
        char value[32]{};
        const DWORD len = GetEnvironmentVariableA(name, value, static_cast<DWORD>(std::size(value)));
        if (len == 0 || len >= static_cast<DWORD>(std::size(value))) {
            return false;
        }
        std::string text(value, value + len);
        for (char& ch : text) {
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
        return text == "1" || text == "true" || text == "yes" || text == "on";
    };

    const bool keep_console_visible = IsEnvEnabled("PROJECT69_SHOW_CONSOLE");
    logger::set_console_output_enabled(keep_console_visible);

    std::srand(static_cast<unsigned int>(GetTickCount()));
    if (keep_console_visible) {
        SetConsoleTitleA("v1.0 [ noctryl.win cs2 ]");
    } else {
        if (HWND console_wnd = GetConsoleWindow(); console_wnd) {
            ShowWindow(console_wnd, SW_HIDE);
        }
    }
    logger::success(keep_console_visible ? "console initialized." : "console hidden (gui mode).");
    LogLoaderPanelBorder();
    LogLoaderPanelTitle("NOCTRYL.WIN CS2 LOADER");
    LogLoaderPanelRow("build", "v1.0");
    LogLoaderPanelRow("profile", "external / read-only");
    LogLoaderPanelRow("status", "initializing...");
    LogLoaderPanelBorder();
    {
        StartupTimer timer(perf::StartupStage::ConfigAutoload);
        (void)ConfigSystem::TryApplyAutoload();
    }
    // Safety default: flash dim overlay can mask the entire scene on stale netvar reads.
    // Keep it disabled by default unless explicitly re-enabled after runtime validation.
    g_Config.ui.flash_black_overlay = false;
    // Offset initialization moved after Memory + client.dll resolution
    logger::info("offsets: deferred until client.dll is resolved.");

    const auto HasMenuDebugArg = [&]() -> bool {
        std::wstring args = GetProcessCommandLineArgs();
        if (args.empty()) {
            return false;
        }
        for (wchar_t& ch : args) {
            if (ch >= L'A' && ch <= L'Z') {
                ch = static_cast<wchar_t>(ch - L'A' + L'a');
            }
        }
        return args.find(L"--menu-debug") != std::wstring::npos
            || args.find(L"/menu_debug") != std::wstring::npos
            || args.find(L"-menu_debug") != std::wstring::npos;
    };

    bool menu_debug_mode = IsEnvEnabled("PROJECT69_MENU_DEBUG") || HasMenuDebugArg();
    if (menu_debug_mode) {
        logger::info("startup: menu debug mode enabled (cs2 not required)");
        logger::info("startup: debug capture mode enabled (snipping tool compatible)");
        g_Config.menu_open = true;
        g_Config.settings.streamproof = false;
    } else {
        logger::info("startup: normal mode (set PROJECT69_MENU_DEBUG=1 or --menu-debug for menu-only startup)");
    }

    Memory mem("cs2.exe");
    if (!menu_debug_mode) {
        {
            StartupTimer timer(perf::StartupStage::ProcessAttach);
            if (!mem.IsValid()) {
                logger::error("Waiting for CS2... (press F6 for menu debug mode)");
                while (!mem.IsValid()) {
                    if (IsVirtualKeyDown(VK_F6)) {
                        menu_debug_mode = true;
                        logger::info("startup: switched to menu debug mode via F6");
                        logger::info("startup: debug capture mode enabled (snipping tool compatible)");
                        g_Config.menu_open = true;
                        g_Config.settings.streamproof = false;
                        break;
                    }
                    mem.UpdateProcess("cs2.exe");
                    Sleep(120);
                }
            }
        }
    }
    logger::success("memory initialized.");

    uintptr_t client = 0;
    if (!menu_debug_mode) {
        {
            StartupTimer timer(perf::StartupStage::ClientResolve);
            client = mem.GetModuleAddress("client.dll");
        }
        if (!client) {
            logger::error("Could not find client.dll");
            return 1;
        }

        // === OFFSET DUMPER: Initialize after Memory + client.dll resolved ===
        {
            StartupTimer timer(perf::StartupStage::ConfigAutoload); // reuse timer slot
            auto dump_result = OffsetManager::Initialize(mem, client, 500);
            logger::success("offsets initialized (" + dump_result.source + ")");
        }

        {
            StartupTimer timer(perf::StartupStage::MapPreload);
            const bool in_game_for_vis = IsInGameForVischeck(mem, client);
            const bool parser_mode = g_Config.settings.map_vis_check;
            if (parser_mode) {
                const char* parser_status = ESP::EnsureMapCollisionParserCache(mem.process_id);
                const std::string parser_status_text = parser_status ? parser_status : "unknown";
                const bool parser_ok = parser_status_text.find("ready") != std::string::npos;
                logger::log(parser_ok ? "collector deployed." : "collector failed.", parser_ok ? 10 : 12);
                logger::info(std::string("map parser: ") + (parser_status ? parser_status : "unknown"));
                if (in_game_for_vis) {
                    MapVisibility::PreloadAllMapsOnStartup(&mem, client);
                    logger::info("map vis mode: parser (default)");
                } else {
                    logger::info("map vis mode: parser (default, waiting for ingame session)");
                }
            } else {
                logger::info("map vis mode: radar (fallback)");
                logger::info(in_game_for_vis
                    ? "radar vischeck: using spotted-state fallback"
                    : "radar vischeck: waiting for active match/session");
            }
        }
        {
            const std::string map_name = ResolveCurrentMapName(mem, client, mem.process_id);
            const auto map_dbg = MapVisibility::GetDebugInfo(&mem, client, false);
            const bool in_game_for_vis = IsInGameForVischeck(mem, client);
            const bool parser_mode = g_Config.settings.map_vis_check;
            if (!map_name.empty()) {
                logger::info("detected: " + map_name);
            }
            if (!parser_mode) {
                if (in_game_for_vis) {
                    logger::info(
                        "radar vischeck active: "
                        + std::string(map_name.empty() ? "unknown" : map_name)
                    );
                } else {
                    logger::info("radar vischeck: waiting for live match before processing entities");
                }
            } else if (map_dbg.loaded) {
                const std::string source = map_dbg.loaded_from_runtime ? "memory" : (map_dbg.loaded_from_tri ? "tri cache" : "unknown source");
                logger::info("bvh: parsed " + std::to_string(static_cast<unsigned long long>(map_dbg.triangle_count)) + " triangles from " + source + ".");
                logger::success(
                    "successfully parsed physics: "
                    + std::string(map_name.empty() ? "unknown" : map_name)
                    + " (" + std::to_string(static_cast<unsigned long long>(map_dbg.triangle_count)) + " tris)"
                );
            } else if (!in_game_for_vis) {
                logger::info("physics parser: waiting for live match before loading vischeck collisions");
            } else {
                logger::error("failed to parse physics: " + std::string(map_name.empty() ? "unknown" : map_name));
            }
        }
        LogMapVisibilityLoaderDebug(mem, client);
    } else {
        logger::info("map preload skipped in menu debug mode");
    }

    // Register Overlay Window
    static const wchar_t* kOverlayClassName = L"NoctrylOverlay";
    WNDCLASSEX wc_overlay = { sizeof(WNDCLASSEX), CS_CLASSDC, WndProc, 0L, 0L, GetModuleHandle(nullptr), nullptr, LoadCursor(nullptr, IDC_ARROW), nullptr, nullptr, kOverlayClassName, nullptr };
    bool class_registered = false;
    auto cleanup_overlay = [&]() {
        CleanupDeviceD3D();
        if (g_hwndOverlay) {
            DestroyWindow(g_hwndOverlay);
            g_hwndOverlay = nullptr;
        }
        if (class_registered) {
            UnregisterClass(kOverlayClassName, wc_overlay.hInstance);
            class_registered = false;
        }
    };
    class_registered = RegisterClassEx(&wc_overlay) != 0;
    if (!class_registered) {
        logger::error("Failed to register overlay class.");
        cleanup_overlay();
        return 1;
    }
    {
        StartupTimer timer(perf::StartupStage::OverlayWindow);
        g_hwndOverlay = CreateWindowEx(WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc_overlay.lpszClassName, L"NoctrylOverlay", WS_POPUP, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), nullptr, nullptr, wc_overlay.hInstance, nullptr);
    }
    if (!g_hwndOverlay) {
        logger::error("Failed to create overlay window.");
        cleanup_overlay();
        return 1;
    }
    // Use alpha-only layered transparency (no color key) to avoid black keying artifacts.
    SetLayeredWindowAttributes(g_hwndOverlay, 0, 255, LWA_ALPHA);
    MARGINS margins = { -1 };
    DwmExtendFrameIntoClientArea(g_hwndOverlay, &margins);

    {
        StartupTimer timer(perf::StartupStage::D3DInit);
        if (!CreateDeviceD3D(g_hwndOverlay)) {
            cleanup_overlay();
            return 1;
        }
    }

    ShowWindow(g_hwndOverlay, SW_SHOW);
    UpdateWindow(g_hwndOverlay);

    {
        StartupTimer timer(perf::StartupStage::UiInit);
        if (!draw::initialize(g_hwndOverlay, g_pd3dDevice, g_pd3dDeviceContext) || !Menu::Init(g_hwndOverlay)) {
            logger::error("Failed to initialize Dear ImGui UI layer");
            cleanup_overlay();
            return 1;
        }
    }
    logger::success("render initialized.");

    // Load overlay fonts (best-effort, fallbacks)
    {
        StartupTimer timer(perf::StartupStage::FontLoad);
        if (std::filesystem::exists("C:\\Windows\\Fonts\\tahomabd.ttf")) {
            (void)draw::add_font_from_file("C:\\Windows\\Fonts\\tahomabd.ttf", 16.0f);
        } else if (std::filesystem::exists("C:\\Windows\\Fonts\\tahoma.ttf")) {
            (void)draw::add_font_from_file("C:\\Windows\\Fonts\\tahoma.ttf", 16.0f);
        }
        // Pre-load ESP fonts on the main thread (ImGui is not thread-safe).
        ESP::WarmupAssets();
    }

    {
        StartupTimer timer(perf::StartupStage::IconPreload);
        logger::info("chams: initializing pipeline...");
        if (ESP::IsEncryptedChamsMeshLoaded()) {
            logger::success("chams: pipeline initialized successfully!");
        } else {
            logger::info("chams: pipeline skipped (disabled).");
        }
        ESP::PreloadStartupAssets(mem.process_id);

        const std::size_t loaded = ESP::ParsedWeaponIconCount();
        const std::string dbg_std = ESP::WeaponIconDebugInfoForMode(0);
        const std::string dbg_buy = ESP::WeaponIconDebugInfoForMode(1);
        const bool vpk_opened = dbg_std.find("pak=\"") != std::string::npos || dbg_buy.find("pak=\"") != std::string::npos;
        logger::log(vpk_opened ? "weapon_icons: VPK opened" : "weapon_icons: VPK not opened", vpk_opened ? 10 : 14);
        std::size_t expected = (std::max)(ParseUnsignedField(dbg_std, "alias_selected="), ParseUnsignedField(dbg_buy, "alias_selected="));
        if (expected == 0) {
            expected = loaded;
        }
        if (loaded > expected) {
            expected = loaded;
        }
        logger::info("weapon_icons: loaded " + std::to_string(static_cast<unsigned long long>(loaded)) + "/" + std::to_string(static_cast<unsigned long long>(expected)) + " icons");
        logger::info(
            std::string("weapon_icons: render_config player=") + (settings::g_esp.m_player.enabled ? "on" : "off")
            + " weapon=" + (settings::g_esp.m_player.m_weapon.enabled ? "on" : "off")
            + " show_icon=" + (settings::g_esp.m_player.m_weapon.show_icon ? "on" : "off")
        );
    }

    if (!menu_debug_mode) {
        runtime::threading::RuntimeCallbacks callbacks{};
        callbacks.collect_entities = [&](runtime::threading::EntitySnapshot& out, bool collect_player_bones, bool map_vis_check_enabled) {
            ESP::CollectEntitySnapshot(mem, client, out, collect_player_bones, map_vis_check_enabled);
        };
        callbacks.build_esp = [&](const runtime::threading::EntitySnapshot& in, runtime::threading::EspFrameCache& out) {
            ESP::BuildThreadedEspFrame(in, out);
        };
        g_threaded_runtime = std::make_unique<runtime::threading::ThreadedRuntime>(
            std::move(callbacks),
            runtime::threading::WorkerIntervals{
                std::chrono::milliseconds(4),
                std::chrono::milliseconds(4),
                std::chrono::milliseconds(10),
                std::chrono::milliseconds(1200)
            });
        g_threaded_runtime->start(false);
        g_threaded_runtime->set_esp_enabled(true);
        g_threaded_runtime->set_nade_enabled(false);
        logger::success("threaded runtime: entity snapshot worker online");
    }

    g_Config.unload_requested = false;
    UpdateOverlayInputMode(g_Config.menu_open, mem.process_id);
    ApplyMenuBackgroundBlur(g_Config.menu_open);
    ApplyCaptureProtection(menu_debug_mode ? false : g_Config.settings.streamproof);

    {
        StartupTimer timer(perf::StartupStage::StartupSummary);
        LogStartupSummaryPanel(mem, client);
    }
    LogPerformanceStartupPanel();
    logger::success("loader initialization complete.");
    logger::info("console debug output is persistent (auto-close disabled).");

    bool last_streamproof = g_Config.settings.streamproof;
    bool overlay_visible = true;
    bool last_game_active = true;
    bool menu_key_was_down = false;
    int last_menu_key = g_Config.settings.menu_key;
    auto next_frame_time = std::chrono::steady_clock::now();
    bool offset_reload_key_was_down = false;
    ULONGLONG last_offset_health_check_tick = 0;
    int last_fps_cap = -1;
    bool last_vsync = g_Config.settings.vsync;
    int last_gpu_priority_mode = ClampGpuPriorityMode(g_Config.settings.gpu_priority_mode);
    ULONGLONG last_map_debug_tick = 0;
    int cached_screen_w = GetSystemMetrics(SM_CXSCREEN);
    int cached_screen_h = GetSystemMetrics(SM_CYSCREEN);
    ULONGLONG next_screen_probe_tick = 0;
    bool last_overlay_input_mode_menu_open = g_Config.menu_open;
    DWORD last_overlay_input_mode_pid = mem.process_id;
    bool last_blur_state = g_Config.menu_open;
    int last_viewport_w = -1;
    int last_viewport_h = -1;
    while (!g_Config.unload_requested) {
        const auto frame_begin_tp = std::chrono::steady_clock::now();
        const ULONGLONG now_ms = GetTickCount64();
        if (now_ms >= next_screen_probe_tick) {
            next_screen_probe_tick = now_ms + 250ULL;
            const int probed_w = GetSystemMetrics(SM_CXSCREEN);
            const int probed_h = GetSystemMetrics(SM_CYSCREEN);
            if (probed_w > 0 && probed_h > 0) {
                cached_screen_w = probed_w;
                cached_screen_h = probed_h;
            }
        }
        const int screen_w = cached_screen_w;
        const int screen_h = cached_screen_h;
        draw::set_display_size(screen_w, screen_h);

        MSG msg;
        {
            perf::ScopeTimer timer(perf::Section::Messages);
            while (PeekMessage(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessage(&msg);
                if (msg.message == WM_QUIT) {
                    g_Config.unload_requested = true;
                }
            }
        }

        if (!menu_debug_mode) {
            if (!client) {
                client = mem.GetModuleAddress("client.dll");
            }
            const ULONGLONG vis_now_ms = GetTickCount64();
            const bool verbose_console = IsVerboseConsoleEnabled();
            const ULONGLONG debug_interval_ms = verbose_console ? 250ULL : 500ULL;
            if ((vis_now_ms - last_map_debug_tick) >= debug_interval_ms) {
                last_map_debug_tick = vis_now_ms;
                perf::ScopeTimer timer(perf::Section::MapDebug);
                static bool last_in_game_for_vis = false;
                static ULONGLONG last_ingame_preload_attempt_ms = 0;
                static bool parser_attempted_this_session = false;
                static bool last_parser_mode = g_Config.settings.map_vis_check;
                const bool in_game_for_vis = IsInGameForVischeck(mem, client);
                const bool parser_mode = g_Config.settings.map_vis_check;

                if (parser_mode != last_parser_mode) {
                    parser_attempted_this_session = false;
                    last_ingame_preload_attempt_ms = 0;
                    logger::info(parser_mode
                        ? "map vis mode switched: parser (default)"
                        : "map vis mode switched: radar (fallback)");
                    last_parser_mode = parser_mode;
                }

                if (parser_mode && !parser_attempted_this_session) {
                    const char* parser_status = ESP::EnsureMapCollisionParserCache(mem.process_id);
                    const std::string parser_status_text = parser_status ? parser_status : "unknown";
                    const bool parser_ok = parser_status_text.find("ready") != std::string::npos;
                    logger::log(parser_ok ? "collector deployed." : "collector failed.", parser_ok ? 10 : 12);
                    logger::info(std::string("map parser: ") + (parser_status ? parser_status : "unknown"));
                    parser_attempted_this_session = true;
                }

                if (in_game_for_vis) {
                    if (!last_in_game_for_vis) {
                        logger::success(parser_mode
                            ? "map vis: in-game session detected, parser preload enabled"
                            : "map vis: in-game session detected, radar fallback enabled");
                    }

                    if (g_Config.settings.map_vis_check && (vis_now_ms - last_ingame_preload_attempt_ms) >= 900ULL) {
                        last_ingame_preload_attempt_ms = vis_now_ms;
                        const auto map_dbg_before = MapVisibility::GetDebugInfo(&mem, client, false);
                        if (!map_dbg_before.loaded) {
                            MapVisibility::PreloadAllMapsOnStartup(&mem, client);
                        }
                    }
                } else if (last_in_game_for_vis) {
                    logger::info(parser_mode
                        ? "map vis: out of match, parser preload paused"
                        : "map vis: out of match, radar fallback paused");
                }
                last_in_game_for_vis = in_game_for_vis;

                LogMapVisibilityRuntimeDebug(mem, client);
                if (in_game_for_vis) {
                    LogEspVisCheckRuntimeDebug();
                }
            }
        }

        const bool game_active = menu_debug_mode ? true : IsGameOrOverlayForeground(mem.process_id, g_hwndOverlay, g_Config.menu_open);
        const bool just_reactivated = game_active && !last_game_active;
        const bool just_deactivated = !game_active && last_game_active;
        last_game_active = game_active;
        if (just_reactivated || just_deactivated) {
            next_frame_time = std::chrono::steady_clock::now();
        }
        const bool overlay_should_be_visible = game_active || g_Config.menu_open;
        if (overlay_should_be_visible) {
            bool became_visible = false;
            if (!overlay_visible && g_hwndOverlay) {
                ShowWindow(g_hwndOverlay, SW_SHOWNA);
                overlay_visible = true;
                became_visible = true;
            }
            {
                perf::ScopeTimer timer(perf::Section::OverlaySync);
                SyncOverlayWindowBounds(screen_w, screen_h, became_visible);
            }
        } else {
            if (overlay_visible && g_hwndOverlay) {
                ShowWindow(g_hwndOverlay, SW_HIDE);
                overlay_visible = false;
            }
        }

        const int menu_key = g_Config.settings.menu_key;
        const bool menu_key_down = IsVirtualKeyDown(menu_key);

        if (menu_key != last_menu_key) {
            menu_key_was_down = menu_key_down;
            last_menu_key = menu_key;
        }

        const bool menu_key_pressed = menu_key_down && !menu_key_was_down;
        menu_key_was_down = menu_key_down;

        if (menu_key_pressed && !IsMenuToggleBlockedByUiInteraction(menu_key, g_Config.menu_open)) {
            g_Config.menu_open = !g_Config.menu_open;
            if (!g_Config.menu_open) {
                menu_key_was_down = IsVirtualKeyDown(menu_key);
            }
        }

        // === F6 hotkey: manual offset reload ===
        if (!menu_debug_mode) {
            const bool f6_down = (GetAsyncKeyState(VK_F6) & 0x8000) != 0;
            if (f6_down && !offset_reload_key_was_down && client) {
                OffsetManager::Refresh(mem, client);
                logger::success("offsets reloaded via F6 hotkey");
            }
            offset_reload_key_was_down = f6_down;

            // Periodic offset health check (every 30 seconds)
            if ((now_ms - last_offset_health_check_tick) >= 30000ULL && client) {
                last_offset_health_check_tick = now_ms;
                if (!OffsetManager::HealthCheck(mem, client)) {
                    logger::warning("offset health check failed, attempting refresh...");
                    OffsetManager::Refresh(mem, client);
                }
            }
        }

        if (last_overlay_input_mode_menu_open != g_Config.menu_open || last_overlay_input_mode_pid != mem.process_id) {
            perf::ScopeTimer timer(perf::Section::InputMode);
            UpdateOverlayInputMode(g_Config.menu_open, mem.process_id);
            last_overlay_input_mode_menu_open = g_Config.menu_open;
            last_overlay_input_mode_pid = mem.process_id;
        }
        if (last_blur_state != g_Config.menu_open) {
            ApplyMenuBackgroundBlur(g_Config.menu_open);
            last_blur_state = g_Config.menu_open;
        }

        if (menu_debug_mode) {
            if (g_Config.settings.streamproof) {
                g_Config.settings.streamproof = false;
            }
            if (last_streamproof) {
                ApplyCaptureProtection(false);
                last_streamproof = false;
            }
        } else if (last_streamproof != g_Config.settings.streamproof) {
            ApplyCaptureProtection(g_Config.settings.streamproof);
            last_streamproof = g_Config.settings.streamproof;
        }
        const int gpu_priority_mode = ClampGpuPriorityMode(g_Config.settings.gpu_priority_mode);
        if (gpu_priority_mode != last_gpu_priority_mode) {
            ApplyGpuPriorityMode(gpu_priority_mode);
            last_gpu_priority_mode = gpu_priority_mode;
            g_Config.settings.gpu_priority_mode = gpu_priority_mode;
        }

        if (!g_mainRenderTargetViewOverlay && g_pSwapChainOverlay && g_pd3dDevice) {
            (void)CreateRenderTarget();
        }

        if (!g_pd3dDeviceContext || !g_mainRenderTargetViewOverlay || !g_pSwapChainOverlay) {
            Sleep(10);
            continue;
        }

        if (g_threaded_runtime && g_threaded_runtime->running()) {
            constexpr int k_player_name_flag = (1 << 8);
            const bool player_overlay_features_enabled =
                settings::g_esp.m_player.enabled
                || settings::g_esp.m_player.m_weapon.enabled
                || settings::g_esp.m_player.m_weapon.show_icon
                || settings::g_esp.m_player.distance
                || (settings::g_esp.m_player.m_info_flags.enabled
                    && (settings::g_esp.m_player.m_info_flags.flags & 0xFF) != 0)
                || ((settings::g_esp.m_player.m_info_flags.flags & k_player_name_flag) != 0)
                || settings::g_esp.smoke_radius;
            const bool collect_player_bones =
                settings::g_esp.m_player.enabled
                && (settings::g_esp.m_player.m_box.enabled
                    || settings::g_esp.m_player.m_skeleton.enabled
                    || settings::g_esp.m_player.m_health_bar.enabled
                    || settings::g_esp.m_player.m_weapon.enabled
                    || settings::g_esp.m_player.distance
                    || settings::g_esp.m_player.m_info_flags.enabled);
            const bool esp_enabled =
                player_overlay_features_enabled
                || settings::g_misc.spectator_list
                || settings::g_misc.radar
                || settings::g_misc.bomb
                || settings::g_misc.watermark
                || g_Config.ui.visuals_sniper_crosshair
                || g_Config.ui.spotify_enabled;
            g_threaded_runtime->set_menu_open(g_Config.menu_open);
            g_threaded_runtime->set_active_tab(g_MenuObj.active_tab_index());
            g_threaded_runtime->set_esp_enabled(esp_enabled);
            g_threaded_runtime->set_nade_enabled(false);
            g_threaded_runtime->set_collect_player_bones(collect_player_bones);
            g_threaded_runtime->set_map_vis_check_enabled(g_Config.settings.map_vis_check);
            g_threaded_runtime->set_projection_size(screen_w, screen_h);
        }

        if (!game_active && !g_Config.menu_open) {
            {
                perf::ScopeTimer timer(perf::Section::IdleSleep);
                std::this_thread::sleep_for(std::chrono::milliseconds(8));
            }
            next_frame_time = std::chrono::steady_clock::now();
            const double frame_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - frame_begin_tp).count();
            perf::AddSample(perf::Section::Frame, frame_ms);
            perf::EndFrame(1000.0 / (std::max)(30, (std::min)(999, g_Config.settings.refresh_rate)));
            continue;
        }

        if (!menu_debug_mode && game_active) {
            {
                perf::ScopeTimer timer2(perf::Section::Triggerbot);
                Triggerbot::Run(mem, client);
            }
            {
                perf::ScopeTimer timer2(perf::Section::Aimbot);
                Aimbot::Run(mem, client);
            }
            {
                perf::ScopeTimer timer2(perf::Section::Misc);
                Misc::Run(mem, client);
            }
        }

        const runtime::threading::EntitySnapshot* thread_entity_snapshot = nullptr;
        const runtime::threading::EspFrameCache* thread_esp_frame = nullptr;
        std::uint32_t thread_entity_token = 0;
        std::uint32_t thread_esp_token = 0;
        if (!menu_debug_mode && g_threaded_runtime && g_threaded_runtime->running()) {
            std::uint64_t publish_count = 0;
            thread_entity_snapshot = g_threaded_runtime->acquire_entity_snapshot(publish_count, thread_entity_token);
            thread_esp_frame = g_threaded_runtime->acquire_esp_frame(publish_count, thread_esp_token);
        }
        const auto release_thread_borrows = [&]() {
            if (!g_threaded_runtime) {
                return;
            }
            if (thread_esp_frame) {
                g_threaded_runtime->release_esp_frame(thread_esp_token);
                thread_esp_frame = nullptr;
            }
            if (thread_entity_snapshot) {
                g_threaded_runtime->release_entity_snapshot(thread_entity_token);
                thread_entity_snapshot = nullptr;
            }
        };

        {
            perf::ScopeTimer timer(perf::Section::BeginFrame);
            draw::begin_frame();
            ui::begin();
            draw::set_draw_layer(draw::draw_layer::background);

            if (!menu_debug_mode) {
                ESP::SetThreadedEntitySnapshot(thread_entity_snapshot);
                ESP::SetThreadedEspFrame(thread_esp_frame);
                {
                    perf::ScopeTimer timer2(perf::Section::EspRender);
                    ESP::Render(mem, client, screen_w, screen_h);
                }
                ESP::SetThreadedEspFrame(nullptr);
                ESP::SetThreadedEntitySnapshot(nullptr);
                {
                    perf::ScopeTimer timer2(perf::Section::Aimbot);
                    Aimbot::Render(mem, client);
                }
            }
            draw::set_draw_layer(draw::draw_layer::foreground);
            if (g_Config.menu_open) {
                g_MenuObj.draw();
            }

            const float clear_color_overlay[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            D3D11_VIEWPORT overlay_viewport{};
            overlay_viewport.TopLeftX = 0.0f;
            overlay_viewport.TopLeftY = 0.0f;
            overlay_viewport.Width = static_cast<float>(screen_w);
            overlay_viewport.Height = static_cast<float>(screen_h);
            overlay_viewport.MinDepth = 0.0f;
            overlay_viewport.MaxDepth = 1.0f;

            g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetViewOverlay, nullptr);
            if (screen_w != last_viewport_w || screen_h != last_viewport_h) {
                g_pd3dDeviceContext->RSSetViewports(1, &overlay_viewport);
                last_viewport_w = screen_w;
                last_viewport_h = screen_h;
            }
            g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetViewOverlay, clear_color_overlay);
            ui::end();
            draw::end_frame();
            const bool non_blocking_present = !g_Config.settings.vsync;
            UINT present_flags = non_blocking_present ? DXGI_PRESENT_DO_NOT_WAIT : 0u;
            if (!g_Config.settings.vsync && OverlaySupportsTearing()) {
                present_flags |= DXGI_PRESENT_ALLOW_TEARING;
            }
            const HRESULT present_hr = g_pSwapChainOverlay->Present(g_Config.settings.vsync ? 1u : 0u, present_flags);
            if (present_hr == DXGI_ERROR_WAS_STILL_DRAWING) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            } else if (present_hr == DXGI_ERROR_DEVICE_REMOVED || present_hr == DXGI_ERROR_DEVICE_RESET) {
                logger::error("overlay present failed: device removed/reset, shutting down safely.");
                g_Config.unload_requested = true;
                release_thread_borrows();
                continue;
            } else if (FAILED(present_hr)) {
                logger::error("overlay present failed: unexpected DXGI error.");
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        }
        release_thread_borrows();

        const int fps_cap = (std::clamp)(g_Config.settings.refresh_rate, 30, 999);
        const bool frame_pacing_enabled =
            !g_Config.settings.vsync
            && fps_cap < 999;

        if (fps_cap != last_fps_cap || last_vsync != g_Config.settings.vsync) {
            next_frame_time = std::chrono::steady_clock::now();
            last_fps_cap = fps_cap;
            last_vsync = g_Config.settings.vsync;
        }

        double frame_budget_ms = 0.0;
        if (frame_pacing_enabled) {
            const auto frame_duration = std::chrono::microseconds(1000000 / fps_cap);
            frame_budget_ms = static_cast<double>(1000.0 / fps_cap);
            const auto now_tp = std::chrono::steady_clock::now();
            next_frame_time = (std::max)(next_frame_time + frame_duration, now_tp + std::chrono::microseconds(50));

            if (next_frame_time > now_tp) {
                perf::ScopeTimer timer2(perf::Section::FramePacing);
                SleepUntilFrameDeadline(next_frame_time);
            }
        } else {
            next_frame_time = std::chrono::steady_clock::now();
        }

        const double frame_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - frame_begin_tp).count();
        perf::AddSample(perf::Section::Frame, frame_ms);
        perf::EndFrame(frame_budget_ms);
    }

    if (g_threaded_runtime) {
        g_threaded_runtime->request_stop();
        g_threaded_runtime->join();
        g_threaded_runtime.reset();
    }

    Menu::Shutdown();
    cleanup_overlay();
    logger::info("Unload complete.");
    return 0;
}

LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ui::process_wndproc_message(msg, wParam, lParam))
        return TRUE;

    switch (msg) {
    case WM_SETCURSOR:
        if (g_Config.menu_open) {
            SetCursor(LoadCursor(nullptr, IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_SIZE:
        if (g_pd3dDevice != nullptr && g_pSwapChainOverlay != nullptr && wParam != SIZE_MINIMIZED) {
            const UINT width = static_cast<UINT>(LOWORD(lParam));
            const UINT height = static_cast<UINT>(HIWORD(lParam));
            if (width > 0 && height > 0) {
                draw::set_display_size(static_cast<int>(width), static_cast<int>(height));
                CleanupRenderTarget();
                (void)g_pSwapChainOverlay->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
                (void)CreateRenderTarget();
            }
        }
        return 0;
    case WM_SYSCOMMAND:
        if ((wParam & 0xFFF0) == SC_KEYMENU) return 0;
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}
