static std::size_t ParseUnsignedField(std::string_view text, std::string_view key) {
    const std::size_t pos = text.find(key);
    if (pos == std::string_view::npos) {
        return 0;
    }
    std::size_t i = pos + key.size();
    while (i < text.size() && (text[i] == ' ' || text[i] == '=')) {
        ++i;
    }
    std::size_t value = 0;
    bool seen_digit = false;
    while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
        seen_digit = true;
        value = value * 10u + static_cast<std::size_t>(text[i] - '0');
        ++i;
    }
    return seen_digit ? value : 0;
}

static std::string TruncateWithEllipsis(std::string s, std::size_t width) {
    if (s.size() <= width) {
        return s;
    }
    if (width <= 3) {
        return s.substr(0, width);
    }
    return s.substr(0, width - 3) + "...";
}

static std::size_t GetLoaderPanelInnerWidth() {
    constexpr std::size_t k_default_inner = 78;
    constexpr std::size_t k_min_inner = 40;
    constexpr std::size_t k_logger_prefix_len = 19; // "[ noctryl.win ] -> "

    HANDLE hConsole = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hConsole == INVALID_HANDLE_VALUE || hConsole == nullptr) {
        return k_default_inner;
    }

    CONSOLE_SCREEN_BUFFER_INFO csbi{};
    if (!GetConsoleScreenBufferInfo(hConsole, &csbi)) {
        return k_default_inner;
    }

    const short cols_raw = static_cast<short>(csbi.srWindow.Right - csbi.srWindow.Left + 1);
    if (cols_raw <= 0) {
        return k_default_inner;
    }

    const std::size_t cols = static_cast<std::size_t>(cols_raw);
    if (cols <= k_logger_prefix_len + 4) {
        return k_min_inner;
    }

    const std::size_t max_inner = cols - k_logger_prefix_len - 2; // 2 border chars
    return (std::clamp)(max_inner, k_min_inner, k_default_inner);
}

static bool IsVerboseConsoleEnabled() {
    static int s_cached = -1;
    if (s_cached >= 0) {
        return s_cached != 0;
    }

    char value[32]{};
    const DWORD len = GetEnvironmentVariableA("PROJECT69_VERBOSE_CONSOLE", value, static_cast<DWORD>(std::size(value)));
    if (len == 0 || len >= static_cast<DWORD>(std::size(value))) {
        s_cached = 0;
        return false;
    }

    std::string text(value, value + len);
    for (char& ch : text) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    s_cached = (text == "1" || text == "true" || text == "yes" || text == "on") ? 1 : 0;
    return s_cached != 0;
}

static void LogLoaderPanelBorder() {
    const std::size_t inner = GetLoaderPanelInnerWidth();
    logger::info("+" + std::string(inner, '-') + "+");
}

static void LogLoaderPanelTitle(const std::string& title) {
    const std::size_t k_inner = GetLoaderPanelInnerWidth();
    std::string text = " " + title + " ";
    text = TruncateWithEllipsis(text, k_inner);
    const std::size_t left = (k_inner - text.size()) / 2;
    const std::size_t right = k_inner - text.size() - left;
    logger::info("|" + std::string(left, ' ') + text + std::string(right, ' ') + "|");
}

static void LogLoaderPanelRow(const std::string& key, const std::string& value, WORD color = 15) {
    const std::size_t k_inner = GetLoaderPanelInnerWidth();
    const std::size_t k_key_width = (std::clamp)(k_inner / 4, static_cast<std::size_t>(12), static_cast<std::size_t>(20));
    std::string key_part = TruncateWithEllipsis(key, k_key_width);
    if (key_part.size() < k_key_width) {
        key_part += std::string(k_key_width - key_part.size(), ' ');
    }

    std::string line = " " + key_part + " : " + value;
    line = TruncateWithEllipsis(line, k_inner);
    if (line.size() < k_inner) {
        line += std::string(k_inner - line.size(), ' ');
    }
    logger::log("|" + line + "|", color);
}

static void LogLoaderDetailLine(const std::string& key, const std::string& value, WORD color = 8) {
    if (!IsVerboseConsoleEnabled()) {
        return;
    }
    logger::log(key + ": " + value, color);
}

struct StartupTimer {
    perf::StartupStage stage;
    std::chrono::steady_clock::time_point start;

    explicit StartupTimer(perf::StartupStage s) : stage(s), start(std::chrono::steady_clock::now()) {}
    ~StartupTimer() {
        const auto end = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(end - start).count();
        perf::MarkStartup(stage, ms);
    }
};

static std::string HexPtr(std::uintptr_t value) {
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "0x%llX", static_cast<unsigned long long>(value));
    return buf;
}

static void LogMapVisibilityLoaderDebug(Memory& mem, uintptr_t client) {
    const MapVisibility::DebugInfo dbg = MapVisibility::GetDebugInfo(&mem, client, false);
    const bool verbose = IsVerboseConsoleEnabled();
    const bool parser_mode = g_Config.settings.map_vis_check;
    const bool in_game = IsInGameForVischeck(mem, client);
    const std::string raw_map_name = ResolveCurrentMapName(mem, client, mem.process_id);
    const std::string map_name = (raw_map_name.empty() || raw_map_name == "unknown")
        ? (in_game ? "loading..." : "not in match")
        : raw_map_name;

    LogLoaderPanelBorder();
    LogLoaderPanelTitle("MAP VISIBILITY");
    LogLoaderPanelRow("map", map_name);
    LogLoaderPanelRow("mode", parser_mode ? "parser (default)" : "radar (fallback)", parser_mode ? 10 : 14);
    if (!parser_mode) {
        LogLoaderPanelRow(
            "status",
            in_game ? "radar spotted fallback active" : "waiting for active match/session",
            in_game ? 10 : 14
        );
    } else if (!dbg.enabled) {
        LogLoaderPanelRow("status", "parser vischeck unavailable", 14);
    } else if (!in_game) {
        LogLoaderPanelRow("status", "waiting for active match/session", 14);
    } else if (dbg.loaded) {
        const std::string source = dbg.loaded_from_tri ? "tri cache" : (dbg.loaded_from_runtime ? "runtime" : "unknown");
        LogLoaderPanelRow(
            "status",
            "ready (" + source + ", " + std::to_string(static_cast<unsigned long long>(dbg.triangle_count)) + " tris)",
            10
        );
    } else {
        LogLoaderPanelRow("status", dbg.status_message, 14);
    }

    if (verbose) {
        LogLoaderPanelRow("load attempted", BoolWord(dbg.load_attempted));
        LogLoaderPanelRow("runtime attempted", BoolWord(dbg.runtime_attempted));
        LogLoaderPanelRow("indexed maps", std::to_string(static_cast<unsigned long long>(dbg.indexed_map_count)));
        LogLoaderPanelRow("triangles", std::to_string(static_cast<unsigned long long>(dbg.triangle_count)));
        LogLoaderPanelRow("bvh nodes", std::to_string(static_cast<unsigned long long>(dbg.bvh_node_count)));
    }
    LogLoaderPanelBorder();
}

static void LogMapVisibilityRuntimeDebug(Memory& mem, uintptr_t client) {
    static ULONGLONG last_tick = 0;
    static bool have_prev = false;
    static bool prev_enabled = false;
    static bool prev_loaded = false;
    static bool prev_loaded_from_tri = false;
    static bool prev_runtime_attempted = false;
    static bool prev_parser_mode = true;
    static std::size_t prev_triangles = 0;
    static std::size_t prev_nodes = 0;
    static std::string prev_map{};
    static std::string prev_status{};

    const bool verbose = IsVerboseConsoleEnabled();
    const ULONGLONG now = GetTickCount64();
    if (now - last_tick < (verbose ? 1500ULL : 2500ULL)) {
        return;
    }
    last_tick = now;

    const MapVisibility::DebugInfo dbg = MapVisibility::GetDebugInfo(&mem, client, false);
    const bool parser_mode = g_Config.settings.map_vis_check;
    const std::string map_name = ResolveCurrentMapName(mem, client, mem.process_id);
    const bool changed = !have_prev
        || prev_parser_mode != parser_mode
        || prev_enabled != dbg.enabled
        || prev_loaded != dbg.loaded
        || prev_loaded_from_tri != dbg.loaded_from_tri
        || prev_runtime_attempted != dbg.runtime_attempted
        || prev_triangles != dbg.triangle_count
        || prev_nodes != dbg.bvh_node_count
        || prev_map != map_name
        || prev_status != dbg.status_message;

    if (!changed) {
        return;
    }

    have_prev = true;
    prev_parser_mode = parser_mode;
    prev_enabled = dbg.enabled;
    prev_loaded = dbg.loaded;
    prev_loaded_from_tri = dbg.loaded_from_tri;
    prev_runtime_attempted = dbg.runtime_attempted;
    prev_triangles = dbg.triangle_count;
    prev_nodes = dbg.bvh_node_count;
    prev_map = map_name;
    prev_status = dbg.status_message;

    if (!verbose) {
        if (!parser_mode) {
            logger::info("map vis: radar fallback (spotted-state)");
        } else if (!dbg.enabled) {
            logger::info("map vis: parser unavailable");
        } else if (!dbg.runtime_attempted && (map_name.empty() || map_name == "unknown")) {
            logger::info("map vis: idle (not in match)");
        } else if (dbg.loaded) {
            const std::string source = dbg.loaded_from_tri ? "tri cache" : (dbg.loaded_from_runtime ? "runtime" : "unknown");
            logger::success(
                "map vis: "
                + (map_name.empty() ? std::string("unknown") : map_name)
                + " ready (" + source + ", "
                + std::to_string(static_cast<unsigned long long>(dbg.triangle_count))
                + " tris)"
            );
        } else {
            logger::info("map vis: " + dbg.status_message);
        }
    } else {
        char line[1024]{};
        std::snprintf(
            line,
            sizeof(line),
            "map vis runtime: mode=%s map=\"%s\" enabled=%s attempted=%s loaded=%s source=%s triangles=%llu bvh_nodes=%llu",
            parser_mode ? "parser" : "radar",
            map_name.c_str(),
            dbg.enabled ? "yes" : "no",
            dbg.runtime_attempted ? "yes" : "no",
            dbg.loaded ? "yes" : "no",
            dbg.loaded_from_tri ? "tri" : (dbg.loaded_from_runtime ? "runtime" : "none"),
            static_cast<unsigned long long>(dbg.triangle_count),
            static_cast<unsigned long long>(dbg.bvh_node_count)
        );
        logger::info(line);
        if (!parser_mode) {
            logger::info("map vis runtime status: radar spotted fallback active");
        } else if (dbg.loaded) {
            logger::success(std::string("map vis runtime status: ") + dbg.status_message);
        } else {
            logger::error(std::string("map vis runtime status: ") + dbg.status_message);
        }
    }
}

static void LogEspVisCheckRuntimeDebug() {
    if (!IsVerboseConsoleEnabled()) {
        return;
    }
    static ULONGLONG last_tick = 0;
    const ULONGLONG now = GetTickCount64();
    if (now - last_tick < 1200) {
        return;
    }
    last_tick = now;

    logger::info(std::string("vischeck runtime: ") + ESP::VisCheckDebugInfo());
}

static void LogStartupSummaryPanel(Memory& mem, uintptr_t client) {
    const bool verbose = IsVerboseConsoleEnabled();
    const bool in_game = IsInGameForVischeck(mem, client);
    const auto map_dbg = MapVisibility::GetDebugInfo(&mem, client, false);
    const std::string raw_map_name = ResolveCurrentMapName(mem, client, mem.process_id);
    const std::string map_name = (raw_map_name.empty() || raw_map_name == "unknown")
        ? (in_game ? "loading..." : "not in match")
        : raw_map_name;
    const std::size_t icon_std = ESP::ParsedWeaponIconCountForMode(0);
    const std::size_t icon_buy = ESP::ParsedWeaponIconCountForMode(1);
    const std::size_t icon_active = ESP::ParsedWeaponIconCount();
    const int active_mode = (std::clamp)(g_Config.ui.weapon_icon_source, 0, 1);
    const char* active_mode_label = (active_mode == 1) ? "buy" : "std";
    const std::string map_vis_status = !g_Config.settings.map_vis_check
        ? "radar fallback"
        : (!in_game ? "waiting for match" : (map_dbg.loaded ? "ready" : "initializing"));
    const WORD map_vis_color = !g_Config.settings.map_vis_check
        ? 10
        : (map_dbg.loaded ? 10 : 14);
    const std::string frame_sync = g_Config.settings.vsync
        ? "vsync"
        : (std::to_string(g_Config.settings.refresh_rate) + " fps cap");

    LogLoaderPanelBorder();
    LogLoaderPanelTitle("READY");
    LogLoaderPanelRow("process", "cs2.exe (pid " + std::to_string(static_cast<unsigned long>(mem.process_id)) + ")");
    LogLoaderPanelRow("client.dll base", HexPtr(client));
    LogLoaderPanelRow("map", map_name);
    LogLoaderPanelRow("map vis", map_vis_status, map_vis_color);
    LogLoaderPanelRow(
        "icons",
        std::to_string(static_cast<unsigned long long>(icon_active))
        + " loaded (" + std::string(active_mode_label)
        + ", " + std::string(ESP::WeaponIconSourceTag()) + ")",
        icon_active > 0 ? 10 : 14
    );
    LogLoaderPanelRow("render sync", frame_sync);
    LogLoaderPanelRow("gpu priority", GpuPriorityModeLabel(g_Config.settings.gpu_priority_mode));
    LogLoaderPanelRow("menu key", std::to_string(g_Config.settings.menu_key));
    LogLoaderPanelRow("streamproof", BoolWord(g_Config.settings.streamproof));

    if (verbose) {
        LogLoaderPanelRow("icons std", std::to_string(static_cast<unsigned long long>(icon_std)) + " (" + std::string(ESP::WeaponIconSourceTagForMode(0)) + ")", icon_std > 0 ? 10 : 14);
        LogLoaderPanelRow("icons buy", std::to_string(static_cast<unsigned long long>(icon_buy)) + " (" + std::string(ESP::WeaponIconSourceTagForMode(1)) + ")", icon_buy > 0 ? 10 : 14);
        LogLoaderPanelRow("icons dbg active", ESP::WeaponIconDebugInfo());
        LogLoaderPanelRow("icons dbg std", ESP::WeaponIconDebugInfoForMode(0));
        LogLoaderPanelRow("icons dbg buy", ESP::WeaponIconDebugInfoForMode(1));
    }
    LogLoaderPanelBorder();

    if (verbose) {
        LogLoaderDetailLine("icons dbg active full", ESP::WeaponIconDebugInfo());
        LogLoaderDetailLine("icons dbg std full", ESP::WeaponIconDebugInfoForMode(0));
        LogLoaderDetailLine("icons dbg buy full", ESP::WeaponIconDebugInfoForMode(1));
    }
}

static void LogPerformanceStartupPanel() {
    const perf::Snapshot snap = perf::GetSnapshot();
    const bool verbose = IsVerboseConsoleEnabled();
    if (!verbose) {
        double total_startup_ms = 0.0;
        std::size_t slowest_idx = static_cast<std::size_t>(perf::StartupStage::ConfigAutoload);
        double slowest_ms = 0.0;
        for (std::size_t i = 0; i < static_cast<std::size_t>(perf::StartupStage::Count); ++i) {
            const auto& stat = snap.startup[i];
            if (!stat.recorded) {
                continue;
            }
            total_startup_ms += stat.last_ms;
            if (stat.last_ms > slowest_ms) {
                slowest_ms = stat.last_ms;
                slowest_idx = i;
            }
        }

        LogLoaderPanelBorder();
        LogLoaderPanelTitle("PERFORMANCE");
        char total_value[64]{};
        std::snprintf(total_value, sizeof(total_value), "%.2f ms", total_startup_ms);
        LogLoaderPanelRow("startup total", total_value, total_startup_ms >= 500.0 ? 12 : (total_startup_ms >= 250.0 ? 14 : 10));

        if (slowest_ms > 0.0) {
            char slowest_value[96]{};
            std::snprintf(
                slowest_value,
                sizeof(slowest_value),
                "%s (%.2f ms)",
                std::string(perf::k_startup_names[slowest_idx]).c_str(),
                slowest_ms
            );
            LogLoaderPanelRow("slowest stage", slowest_value, slowest_ms >= 120.0 ? 12 : (slowest_ms >= 50.0 ? 14 : 10));
        }

        const auto& frame = snap.sections[static_cast<std::size_t>(perf::Section::Frame)];
        if (frame.hits > 0) {
            char frame_value[96]{};
            std::snprintf(frame_value, sizeof(frame_value), "avg %.2f ms | %.1f fps", frame.avg_ms, snap.estimated_fps);
            LogLoaderPanelRow("runtime frame", frame_value, frame.avg_ms >= 16.0 ? 12 : 10);
        } else {
            LogLoaderPanelRow("runtime frame", "collecting...", 14);
        }
        LogLoaderPanelBorder();
        return;
    }

    LogLoaderPanelBorder();
    LogLoaderPanelTitle("PERFORMANCE DEBUG");

    for (std::size_t i = 0; i < static_cast<std::size_t>(perf::StartupStage::Count); ++i) {
        const auto& stat = snap.startup[i];
        if (!stat.recorded) {
            continue;
        }

        char value[64]{};
        std::snprintf(value, sizeof(value), "%.2f ms", stat.last_ms);
        WORD color = stat.last_ms >= 50.0 ? 12 : (stat.last_ms >= 16.0 ? 14 : 10);
        LogLoaderPanelRow(std::string(perf::k_startup_names[i]), value, color);
    }

    const auto& frame = snap.sections[static_cast<std::size_t>(perf::Section::Frame)];
    if (frame.hits > 0) {
        char frame_value[96]{};
        std::snprintf(frame_value, sizeof(frame_value), "last %.2f ms | avg %.2f ms | fps %.1f", frame.last_ms, frame.avg_ms, snap.estimated_fps);
        LogLoaderPanelRow("runtime frame", frame_value, frame.avg_ms >= 16.0 ? 12 : 10);
    } else {
        LogLoaderPanelRow("runtime frame", "collecting after startup...", 14);
    }

    LogLoaderPanelBorder();
}

