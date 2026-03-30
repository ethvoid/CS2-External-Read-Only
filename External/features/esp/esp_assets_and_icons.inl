namespace {
    static bool PathExistsNoThrow(const std::filesystem::path& p) {
        std::error_code ec{};
        return !p.empty() && std::filesystem::exists(p, ec) && !ec;
    }

    static std::filesystem::path GetExecutableDirectory() {
        char module_path[MAX_PATH]{};
        const DWORD len = GetModuleFileNameA(nullptr, module_path, static_cast<DWORD>(std::size(module_path)));
        if (len == 0 || len >= static_cast<DWORD>(std::size(module_path))) {
            return {};
        }
        return std::filesystem::path(module_path).parent_path();
    }

    static std::string ToLowerAscii(std::string value) {
        for (char& c : value) {
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
        }
        return value;
    }

    static std::string TrimAscii(const std::string& text) {
        std::size_t start = 0;
        while (start < text.size() && (text[start] == ' ' || text[start] == '\t' || text[start] == '\r' || text[start] == '\n')) {
            ++start;
        }
        std::size_t end = text.size();
        while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r' || text[end - 1] == '\n')) {
            --end;
        }
        return text.substr(start, end - start);
    }
}

namespace {
    struct WeaponIconTexture {
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv{};
        int width{ 0 };
        int height{ 0 };
        std::string source_path{};
    };

    struct VpkFileEntry {
        std::string full_path{};
        std::uint16_t archive_index{ 0 };
        std::uint32_t entry_offset{ 0 };
        std::uint32_t entry_length{ 0 };
        std::vector<std::uint8_t> preload{};
    };

static std::array<std::unordered_map<std::uint16_t, WeaponIconTexture>, 2> g_weapon_icon_textures_by_mode{};
static std::size_t g_weapon_icon_count{ 0 };
static std::string g_weapon_icon_source_tag{ "not_attempted" };
static std::array<bool, 2> g_weapon_icon_load_attempted_by_mode{ false, false };
static std::array<std::size_t, 2> g_weapon_icon_count_by_mode{ 0, 0 };
static std::array<std::string, 2> g_weapon_icon_source_tag_by_mode{ "not_attempted", "not_attempted" };
static std::string g_weapon_icon_debug_info{ "not_attempted" };
static std::array<std::string, 2> g_weapon_icon_debug_info_by_mode{ "not_attempted", "not_attempted" };

struct VisCheckDebugState {
    std::uint64_t total_checks{ 0 };
    std::uint64_t cache_hits{ 0 };
    std::uint64_t cache_misses{ 0 };
    std::uint64_t map_trace_true{ 0 };
    std::uint64_t map_trace_false{ 0 };
    std::uint64_t smoke_blocked{ 0 };
    std::uint64_t fallback_spotted_true{ 0 };
    std::uint64_t fallback_spotted_false{ 0 };
    std::uint64_t mapvis_disabled_fallback{ 0 };
    std::uint64_t invalid_eye_fallback{ 0 };
    std::uint64_t close_failopen_true{ 0 };
    std::uint64_t trace_calls{ 0 };
    std::uint64_t trace_hits{ 0 };

    std::uint64_t eval_total_us{ 0 };
    std::uint64_t eval_last_us{ 0 };
    std::uint64_t los_total_us{ 0 };
    std::uint64_t los_last_us{ 0 };
    std::uint64_t trace_query_calls{ 0 };
    std::uint64_t trace_query_total_us{ 0 };
    std::uint64_t trace_query_last_us{ 0 };

    std::uint64_t smoke_cache_refreshes{ 0 };
    std::uint64_t smoke_cache_total_us{ 0 };
    std::uint64_t smoke_cache_last_us{ 0 };
    std::uint64_t smoke_cache_entities_scanned{ 0 };
    std::uint64_t smoke_cache_smokes_found{ 0 };
    std::uint64_t smoke_voxel_loaded{ 0 };
    std::uint64_t smoke_voxel_fallback{ 0 };

    std::uint64_t smoke_line_checks{ 0 };
    std::uint64_t smoke_line_hits{ 0 };
    std::uint64_t smoke_line_total_us{ 0 };
    std::uint64_t smoke_line_last_us{ 0 };
    std::uint64_t smoke_line_smokes_tested{ 0 };
    std::uint64_t smoke_voxel_line_tests{ 0 };
    std::uint64_t smoke_voxel_line_hits{ 0 };

    std::uint64_t dist_near_checks{ 0 };
    std::uint64_t dist_mid_checks{ 0 };
    std::uint64_t dist_far_checks{ 0 };

    bool last_result{ false };
    bool last_cache_hit{ false };
    uintptr_t last_pawn{ 0 };
    float last_dist_m{ 0.0f };
    int last_trace_calls{ 0 };
    int last_trace_hits{ 0 };
    std::string last_reason{ "n/a" };
};

static VisCheckDebugState g_vischeck_debug{};
static std::string g_vischeck_debug_line{ "vischeck not started" };

static void RecordVisCheckDistanceBucket(float dist_m) {
    if (!std::isfinite(dist_m)) {
        return;
    }
    if (dist_m >= 45.0f) {
        g_vischeck_debug.dist_far_checks++;
    } else if (dist_m >= 20.0f) {
        g_vischeck_debug.dist_mid_checks++;
    } else {
        g_vischeck_debug.dist_near_checks++;
    }
}

static void RecordVisCheckEvalTiming(std::uint64_t elapsed_us) {
    g_vischeck_debug.eval_total_us += elapsed_us;
    g_vischeck_debug.eval_last_us = elapsed_us;
}

static void RecordVisCheckLosTiming(std::uint64_t elapsed_us) {
    g_vischeck_debug.los_total_us += elapsed_us;
    g_vischeck_debug.los_last_us = elapsed_us;
}

static void RecordVisCheckTraceQueryTiming(std::uint64_t elapsed_us) {
    g_vischeck_debug.trace_query_calls++;
    g_vischeck_debug.trace_query_total_us += elapsed_us;
    g_vischeck_debug.trace_query_last_us = elapsed_us;
}

static void RecordSmokeCacheRefreshTiming(
    std::uint64_t elapsed_us,
    std::uint64_t entities_scanned,
    std::uint64_t smokes_found,
    std::uint64_t voxel_loaded,
    std::uint64_t voxel_fallback
) {
    g_vischeck_debug.smoke_cache_refreshes++;
    g_vischeck_debug.smoke_cache_total_us += elapsed_us;
    g_vischeck_debug.smoke_cache_last_us = elapsed_us;
    g_vischeck_debug.smoke_cache_entities_scanned += entities_scanned;
    g_vischeck_debug.smoke_cache_smokes_found += smokes_found;
    g_vischeck_debug.smoke_voxel_loaded += voxel_loaded;
    g_vischeck_debug.smoke_voxel_fallback += voxel_fallback;
}

static void RecordSmokeLineCheckTiming(
    std::uint64_t elapsed_us,
    bool blocked,
    std::uint64_t smokes_tested,
    std::uint64_t voxel_tests,
    std::uint64_t voxel_hits
) {
    g_vischeck_debug.smoke_line_checks++;
    if (blocked) {
        g_vischeck_debug.smoke_line_hits++;
    }
    g_vischeck_debug.smoke_line_total_us += elapsed_us;
    g_vischeck_debug.smoke_line_last_us = elapsed_us;
    g_vischeck_debug.smoke_line_smokes_tested += smokes_tested;
    g_vischeck_debug.smoke_voxel_line_tests += voxel_tests;
    g_vischeck_debug.smoke_voxel_line_hits += voxel_hits;
}

static void RecordVisCheckDecision(
    bool result,
    bool cache_hit,
    uintptr_t pawn,
    float dist_m,
    int trace_calls,
    int trace_hits,
    const char* reason
) {
    g_vischeck_debug.total_checks++;
    if (cache_hit) {
        g_vischeck_debug.cache_hits++;
    } else {
        g_vischeck_debug.cache_misses++;
    }

    if (result) {
        g_vischeck_debug.map_trace_true++;
    } else {
        g_vischeck_debug.map_trace_false++;
    }

    if (reason) {
        if (std::strstr(reason, "fallback_spotted_true")) {
            g_vischeck_debug.fallback_spotted_true++;
        } else if (std::strstr(reason, "fallback_spotted_false")) {
            g_vischeck_debug.fallback_spotted_false++;
        } else if (std::strstr(reason, "blocked_by_smoke")) {
            g_vischeck_debug.smoke_blocked++;
        } else if (std::strstr(reason, "mapvis_disabled")) {
            g_vischeck_debug.mapvis_disabled_fallback++;
        } else if (std::strstr(reason, "invalid_local_eye")) {
            g_vischeck_debug.invalid_eye_fallback++;
        } else if (std::strstr(reason, "close_failopen_true")) {
            g_vischeck_debug.close_failopen_true++;
        }
    }

    if (trace_calls > 0) {
        g_vischeck_debug.trace_calls += static_cast<std::uint64_t>(trace_calls);
    }
    if (trace_hits > 0) {
        g_vischeck_debug.trace_hits += static_cast<std::uint64_t>(trace_hits);
    }

    g_vischeck_debug.last_result = result;
    g_vischeck_debug.last_cache_hit = cache_hit;
    g_vischeck_debug.last_pawn = pawn;
    g_vischeck_debug.last_dist_m = dist_m;
    g_vischeck_debug.last_trace_calls = trace_calls;
    g_vischeck_debug.last_trace_hits = trace_hits;
    g_vischeck_debug.last_reason = reason ? reason : "n/a";
}

static void RefreshVisCheckDebugLine() {
    const auto avg_u64 = [](std::uint64_t total, std::uint64_t count) -> std::uint64_t {
        if (count == 0) {
            return 0;
        }
        return (total + (count / 2)) / count;
    };
    const auto pct_1d = [](std::uint64_t part, std::uint64_t total) -> double {
        if (total == 0) {
            return 0.0;
        }
        const double raw = (100.0 * static_cast<double>(part)) / static_cast<double>(total);
        return std::round(raw * 10.0) / 10.0;
    };

    const std::uint64_t checks = g_vischeck_debug.total_checks;
    const std::uint64_t los_checks = g_vischeck_debug.cache_misses;
    const std::uint64_t avg_eval_us = avg_u64(g_vischeck_debug.eval_total_us, checks);
    const std::uint64_t avg_los_us = avg_u64(g_vischeck_debug.los_total_us, los_checks);
    const std::uint64_t avg_trace_us = avg_u64(g_vischeck_debug.trace_query_total_us, g_vischeck_debug.trace_query_calls);
    const std::uint64_t avg_smoke_line_us = avg_u64(g_vischeck_debug.smoke_line_total_us, g_vischeck_debug.smoke_line_checks);
    const std::uint64_t avg_smoke_refresh_us = avg_u64(g_vischeck_debug.smoke_cache_total_us, g_vischeck_debug.smoke_cache_refreshes);
    const std::uint64_t avg_smokes_per_refresh = avg_u64(g_vischeck_debug.smoke_cache_smokes_found, g_vischeck_debug.smoke_cache_refreshes);

    const double trace_share_los = pct_1d(g_vischeck_debug.trace_query_total_us, g_vischeck_debug.los_total_us);
    const double smoke_line_share_los = pct_1d(g_vischeck_debug.smoke_line_total_us, g_vischeck_debug.los_total_us);
    const double smoke_refresh_share_eval = pct_1d(g_vischeck_debug.smoke_cache_total_us, g_vischeck_debug.eval_total_us);
    const double smoke_block_rate = pct_1d(g_vischeck_debug.smoke_line_hits, g_vischeck_debug.smoke_line_checks);

    const char* hottest_component = "none";
    std::uint64_t hottest_total_us = 0;
    if (g_vischeck_debug.trace_query_total_us > hottest_total_us) {
        hottest_total_us = g_vischeck_debug.trace_query_total_us;
        hottest_component = "trace_query";
    }
    if (g_vischeck_debug.smoke_line_total_us > hottest_total_us) {
        hottest_total_us = g_vischeck_debug.smoke_line_total_us;
        hottest_component = "smoke_line";
    }
    if (g_vischeck_debug.smoke_cache_total_us > hottest_total_us) {
        hottest_total_us = g_vischeck_debug.smoke_cache_total_us;
        hottest_component = "smoke_cache";
    }

    std::ostringstream oss;
    oss << "checks=" << g_vischeck_debug.total_checks
        << " cache_hit=" << g_vischeck_debug.cache_hits
        << " cache_miss=" << g_vischeck_debug.cache_misses
        << " visible=" << g_vischeck_debug.map_trace_true
        << " blocked=" << g_vischeck_debug.map_trace_false
        << " smoke_blocked=" << g_vischeck_debug.smoke_blocked
        << " trace_calls=" << g_vischeck_debug.trace_calls
        << " trace_hits=" << g_vischeck_debug.trace_hits
        << " fallback_spotted_true=" << g_vischeck_debug.fallback_spotted_true
        << " fallback_spotted_false=" << g_vischeck_debug.fallback_spotted_false
        << " invalid_eye_fallback=" << g_vischeck_debug.invalid_eye_fallback
        << " close_failopen_true=" << g_vischeck_debug.close_failopen_true
        << " perf={eval_us_avg=" << avg_eval_us
        << " eval_us_last=" << g_vischeck_debug.eval_last_us
        << " los_us_avg=" << avg_los_us
        << " los_us_last=" << g_vischeck_debug.los_last_us
        << " trace_us_avg=" << avg_trace_us
        << " trace_us_last=" << g_vischeck_debug.trace_query_last_us
        << " trace_share_los=" << trace_share_los << "%"
        << " smoke_line_us_avg=" << avg_smoke_line_us
        << " smoke_line_us_last=" << g_vischeck_debug.smoke_line_last_us
        << " smoke_line_share_los=" << smoke_line_share_los << "%"
        << " smoke_refresh_us_avg=" << avg_smoke_refresh_us
        << " smoke_refresh_us_last=" << g_vischeck_debug.smoke_cache_last_us
        << " smoke_refresh_share_eval=" << smoke_refresh_share_eval << "%"
        << " hot=" << hottest_component
        << "}"
        << " dist={near=" << g_vischeck_debug.dist_near_checks
        << " mid=" << g_vischeck_debug.dist_mid_checks
        << " far=" << g_vischeck_debug.dist_far_checks
        << "}"
        << " smoke={line_checks=" << g_vischeck_debug.smoke_line_checks
        << " line_hits=" << g_vischeck_debug.smoke_line_hits
        << " line_block_rate=" << smoke_block_rate << "%"
        << " smokes_tested=" << g_vischeck_debug.smoke_line_smokes_tested
        << " cache_refreshes=" << g_vischeck_debug.smoke_cache_refreshes
        << " cache_entities=" << g_vischeck_debug.smoke_cache_entities_scanned
        << " cache_smokes=" << g_vischeck_debug.smoke_cache_smokes_found
        << " cache_smokes_avg=" << avg_smokes_per_refresh
        << " voxel_loaded=" << g_vischeck_debug.smoke_voxel_loaded
        << " voxel_fallback=" << g_vischeck_debug.smoke_voxel_fallback
        << " voxel_line_tests=" << g_vischeck_debug.smoke_voxel_line_tests
        << " voxel_line_hits=" << g_vischeck_debug.smoke_voxel_line_hits
        << "}"
        << " last={pawn=0x" << std::hex << static_cast<unsigned long long>(g_vischeck_debug.last_pawn) << std::dec
        << " dist_m=" << g_vischeck_debug.last_dist_m
        << " cache=" << (g_vischeck_debug.last_cache_hit ? "hit" : "miss")
        << " result=" << (g_vischeck_debug.last_result ? "visible" : "blocked")
        << " trace=" << g_vischeck_debug.last_trace_hits << "/" << g_vischeck_debug.last_trace_calls
        << " reason=" << g_vischeck_debug.last_reason
        << "}";
    g_vischeck_debug_line = oss.str();
}
    static bool ReadWholeFile(const std::filesystem::path& path, std::vector<std::uint8_t>& out) {
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            return false;
        }
        file.seekg(0, std::ios::end);
        const std::streamoff size = file.tellg();
        if (size <= 0) {
            return false;
        }
        file.seekg(0, std::ios::beg);
        out.resize(static_cast<std::size_t>(size));
        file.read(reinterpret_cast<char*>(out.data()), size);
        return file.good();
    }

    static std::string NormalizePathLower(std::string path) {
        for (char& c : path) {
            if (c == '\\') {
                c = '/';
            } else if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
        }
        return path;
    }

    static bool StartsWith(std::string_view text, std::string_view prefix) {
        return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
    }

    static bool EndsWith(std::string_view text, std::string_view suffix) {
        return text.size() >= suffix.size()
            && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
    }

    static bool IsBuyMenuEquipmentIconPath(const std::string& lower_path) {
        return StartsWith(lower_path, "panorama/images/icons/equipment/");
    }

    static bool IsRasterIconExtension(const std::string& lower_path) {
        return EndsWith(lower_path, ".png")
            || EndsWith(lower_path, ".jpg")
            || EndsWith(lower_path, ".jpeg")
            || EndsWith(lower_path, ".bmp")
            || EndsWith(lower_path, ".gif")
            || EndsWith(lower_path, ".tif")
            || EndsWith(lower_path, ".tiff")
            || EndsWith(lower_path, ".tga");
    }

    static bool IsCompiledIconExtension(const std::string& lower_path) {
        return EndsWith(lower_path, ".vsvg_c")
            || EndsWith(lower_path, ".vtex_c");
    }

    static std::wstring Utf8ToWide(const std::string& utf8) {
        if (utf8.empty()) {
            return {};
        }
        const int required = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
        if (required <= 0) {
            return {};
        }
        std::wstring out(static_cast<std::size_t>(required), L'\0');
        if (MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), out.data(), required) != required) {
            return {};
        }
        return out;
    }

    static std::wstring AsWidePath(const std::filesystem::path& p) {
        return p.wstring();
    }

    static bool RunProcessHidden(const std::wstring& command_line, const std::filesystem::path& working_dir, std::uint32_t timeout_ms, DWORD& out_exit_code) {
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};

        std::wstring cmd = command_line;
        const std::wstring work = AsWidePath(working_dir);
        BOOL ok = CreateProcessW(
            nullptr,
            cmd.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NO_WINDOW,
            nullptr,
            work.empty() ? nullptr : work.c_str(),
            &si,
            &pi
        );
        if (!ok) {
            out_exit_code = static_cast<DWORD>(-1);
            return false;
        }

        const DWORD wait = WaitForSingleObject(pi.hProcess, timeout_ms > 0 ? timeout_ms : INFINITE);
        if (wait == WAIT_TIMEOUT) {
            TerminateProcess(pi.hProcess, 0xDEAD);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            out_exit_code = static_cast<DWORD>(-2);
            return false;
        }

        DWORD exit_code = 1;
        GetExitCodeProcess(pi.hProcess, &exit_code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        out_exit_code = exit_code;
        return wait == WAIT_OBJECT_0;
    }

    static std::filesystem::path ResolveSource2ViewerCliPath(const std::filesystem::path& pak_dir) {
        const char* env_vars[] = {
            "PROJECT69_S2V_CLI",
            "PROJECT69_S2V_CLI_PATH",
            "SOURCE2VIEWER_CLI"
        };
        for (const char* env_name : env_vars) {
            if (const char* env = std::getenv(env_name); env && env[0] != '\0') {
                std::filesystem::path p = env;
                if (PathExistsNoThrow(p)) {
                    return p;
                }
            }
        }

        const std::filesystem::path exe_dir = GetExecutableDirectory();
        const std::vector<std::filesystem::path> candidates = {
            exe_dir / "Source2Viewer-CLI.exe",
            exe_dir / "tools" / "Source2Viewer-CLI.exe",
            exe_dir / "cli" / "Source2Viewer-CLI.exe",
            exe_dir.parent_path() / "cli" / "Source2Viewer-CLI.exe",
            std::filesystem::path("C:\\Users\\Public\\Source2Viewer-CLI.exe")
        };
        for (const auto& p : candidates) {
            if (PathExistsNoThrow(p)) {
                return p;
            }
        }

        if (const char* profile = std::getenv("USERPROFILE"); profile && profile[0] != '\0') {
            const std::filesystem::path p = std::filesystem::path(profile) / "Downloads" / "cli" / "Source2Viewer-CLI.exe";
            if (PathExistsNoThrow(p)) {
                return p;
            }
        }

        if (!pak_dir.empty()) {
            const auto root = pak_dir.parent_path().parent_path().parent_path().parent_path();
            if (!root.empty()) {
                const std::filesystem::path p = root / "tools" / "Source2Viewer-CLI.exe";
                if (PathExistsNoThrow(p)) {
                    return p;
                }
            }
        }
        return {};
    }

    static bool TryExtractEmbeddedSvgDocument(std::span<const std::uint8_t> payload, std::vector<std::uint8_t>& out_svg) {
        out_svg.clear();
        if (payload.empty()) {
            return false;
        }

        const std::string_view text(reinterpret_cast<const char*>(payload.data()), payload.size());
        const std::size_t svg_start = text.find("<svg");
        if (svg_start == std::string_view::npos) {
            return false;
        }
        const std::size_t svg_end = text.find("</svg>", svg_start);
        if (svg_end == std::string_view::npos) {
            return false;
        }

        const std::size_t end_exclusive = svg_end + 6;
        if (end_exclusive <= svg_start || end_exclusive > payload.size()) {
            return false;
        }

        const auto* begin_ptr = payload.data() + svg_start;
        const auto* end_ptr = payload.data() + end_exclusive;
        out_svg.assign(begin_ptr, end_ptr);
        return !out_svg.empty();
    }

    static Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> LoadTextureFromSvgBytes(
        std::span<const std::uint8_t> bytes,
        int* out_w,
        int* out_h
    );

    static bool TryLoadTextureFromPayload(
        const std::string& source_path,
        std::span<const std::uint8_t> payload,
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& out_srv,
        int& out_w,
        int& out_h,
        std::string& out_decode_reason
    ) {
        out_srv.Reset();
        out_w = 0;
        out_h = 0;
        out_decode_reason = "decode_failed";
        if (payload.empty()) {
            out_decode_reason = "empty_payload";
            return false;
        }

        auto try_decode_span = [&](std::span<const std::uint8_t> bytes, const char* stage) -> bool {
            const auto byte_ptr = reinterpret_cast<const std::byte*>(bytes.data());
            const std::span<const std::byte> span(byte_ptr, bytes.size());
            auto srv = draw::load_texture_from_memory(span, &out_w, &out_h);
            if (!srv || out_w <= 0 || out_h <= 0) {
                return false;
            }
            out_srv = std::move(srv);
            out_decode_reason = stage;
            return true;
        };

        const std::string lower_path = ToLowerAscii(source_path);
        if (!IsCompiledIconExtension(lower_path)) {
            if (try_decode_span(payload, "direct")) {
                return true;
            }
            out_decode_reason = "direct_decode_failed";
            return false;
        }

        // Directly handle vsvg_c payloads that embed raw SVG XML.
        std::vector<std::uint8_t> embedded_svg{};
        if (TryExtractEmbeddedSvgDocument(payload, embedded_svg)) {
            auto srv = LoadTextureFromSvgBytes(std::span<const std::uint8_t>(embedded_svg.data(), embedded_svg.size()), &out_w, &out_h);
            if (srv && out_w > 0 && out_h > 0) {
                out_srv = std::move(srv);
                out_decode_reason = "compiled_embedded_svg";
                return true;
            }
        }

        out_decode_reason = "compiled_payload_needs_decompile";
        return false;
    }

    static bool IsLikelySvgXml(std::span<const std::uint8_t> bytes) {
        if (bytes.size() < 8) {
            return false;
        }
        std::size_t i = 0;
        while (i < bytes.size() && (bytes[i] == ' ' || bytes[i] == '\t' || bytes[i] == '\r' || bytes[i] == '\n')) {
            ++i;
        }
        if (i + 4 <= bytes.size() && bytes[i] == '<' && bytes[i + 1] == '?' && bytes[i + 2] == 'x' && bytes[i + 3] == 'm') {
            return true;
        }
        if (i + 4 <= bytes.size() && bytes[i] == '<' && bytes[i + 1] == 's' && bytes[i + 2] == 'v' && bytes[i + 3] == 'g') {
            return true;
        }
        return false;
    }

    static Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> LoadTextureFromSvgBytes(std::span<const std::uint8_t> bytes, int* out_w, int* out_h) {
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv{};
        if (!IsLikelySvgXml(bytes)) {
            return srv;
        }

        std::string svg_text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        NSVGimage* image = nsvgParse(svg_text.data(), "px", 96.0f);
        if (!image) {
            return srv;
        }

        const int width = (std::max)(1, static_cast<int>(std::ceil(image->width)));
        const int height = (std::max)(1, static_cast<int>(std::ceil(image->height)));
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u, 0u);

        NSVGrasterizer* rast = nsvgCreateRasterizer();
        if (!rast) {
            nsvgDelete(image);
            return srv;
        }

        nsvgRasterize(rast, image, 0.0f, 0.0f, 1.0f, rgba.data(), width, height, width * 4);
        nsvgDeleteRasterizer(rast);
        nsvgDelete(image);

        srv = draw::load_texture_from_rgba(std::span<const std::uint8_t>(rgba.data(), rgba.size()), width, height);
        if (srv) {
            if (out_w) *out_w = width;
            if (out_h) *out_h = height;
        }
        return srv;
    }

    static bool IsCandidateIconPath(const std::string& lower_path, int icon_source_mode) {
        (void)icon_source_mode;
        if (!StartsWith(lower_path, "panorama/images/icons/equipment/")) {
            return false;
        }

        return IsRasterIconExtension(lower_path) || IsCompiledIconExtension(lower_path);
    }

    static bool IsEconBaseWeaponIconPath(const std::string& lower_path) {
        if (!StartsWith(lower_path, "panorama/images/econ/weapons/base_weapons/")) {
            return false;
        }
        return IsRasterIconExtension(lower_path) || IsCompiledIconExtension(lower_path);
    }

    static int IconPathScore(const std::string& lower_path, int icon_source_mode) {
        int score = 0;
        if (StartsWith(lower_path, "panorama/images/icons/equipment/")) {
            score += 300;
        }
        if (EndsWith(lower_path, ".png")) {
            score += 20;
        } else if (EndsWith(lower_path, ".tga")) {
            score += 24;
        } else if (EndsWith(lower_path, ".vtex_c")) {
            score += 30;
        } else if (EndsWith(lower_path, ".vsvg_c")) {
            score += 5;
        }

        if (icon_source_mode == 1 && IsBuyMenuEquipmentIconPath(lower_path)) {
            // Hard prefer buy-menu equipment silhouettes when explicitly selected.
            score += 6000;
            if (IsRasterIconExtension(lower_path)) {
                score += 350;
                if (EndsWith(lower_path, ".tga")) {
                    score += 50;
                }
            } else if (EndsWith(lower_path, ".vtex_c")) {
                score += 1200;
            } else if (EndsWith(lower_path, ".vsvg_c")) {
                score += 150;
            }
        }

        return score;
    }

    static std::string RemoveUnderscores(std::string s) {
        s.erase(std::remove(s.begin(), s.end(), '_'), s.end());
        return s;
    }

    static bool TokenMatchesAlias(std::string_view token, std::string_view alias) {
        if (alias.empty() || token.empty()) {
            return false;
        }

        if (alias.size() <= 2) {
            return token == alias;
        }

        if (token == alias) {
            return true;
        }

        const std::string token_flat = RemoveUnderscores(std::string(token));
        const std::string alias_flat = RemoveUnderscores(std::string(alias));
        if (token_flat == alias_flat) {
            return true;
        }

        return token.find(alias) != std::string_view::npos
            || alias.find(token) != std::string_view::npos
            || token_flat.find(alias_flat) != std::string::npos
            || alias_flat.find(token_flat) != std::string::npos;
    }

    static bool ReadCStringFromBuffer(const std::vector<std::uint8_t>& bytes, std::size_t& off, std::string& out) {
        out.clear();
        if (off >= bytes.size()) {
            return false;
        }

        const std::size_t start = off;
        while (off < bytes.size() && bytes[off] != 0) {
            ++off;
        }
        if (off >= bytes.size()) {
            return false;
        }

        out.assign(reinterpret_cast<const char*>(bytes.data() + start), off - start);
        ++off; // null terminator
        return true;
    }

    static bool ReadU16FromBuffer(const std::vector<std::uint8_t>& bytes, std::size_t& off, std::uint16_t& out) {
        if (off + sizeof(std::uint16_t) > bytes.size()) {
            return false;
        }
        std::memcpy(&out, bytes.data() + off, sizeof(std::uint16_t));
        off += sizeof(std::uint16_t);
        return true;
    }

    static bool ReadU32FromBuffer(const std::vector<std::uint8_t>& bytes, std::size_t& off, std::uint32_t& out) {
        if (off + sizeof(std::uint32_t) > bytes.size()) {
            return false;
        }
        std::memcpy(&out, bytes.data() + off, sizeof(std::uint32_t));
        off += sizeof(std::uint32_t);
        return true;
    }

    static bool ParseVpkDirectoryEntries(
        const std::vector<std::uint8_t>& dir_bytes,
        std::size_t& out_data_section_offset,
        std::vector<VpkFileEntry>& out_entries
    ) {
        out_entries.clear();
        out_data_section_offset = 0;

        if (dir_bytes.size() < 12) {
            return false;
        }

        std::size_t header_off = 0;
        std::uint32_t signature = 0;
        std::uint32_t version = 0;
        std::uint32_t tree_size = 0;
        if (!ReadU32FromBuffer(dir_bytes, header_off, signature)
            || !ReadU32FromBuffer(dir_bytes, header_off, version)
            || !ReadU32FromBuffer(dir_bytes, header_off, tree_size)) {
            return false;
        }

        constexpr std::uint32_t k_vpk_signature = 0x55AA1234u;
        if (signature != k_vpk_signature) {
            return false;
        }

        std::size_t header_size = 12;
        if (version == 2) {
            if (dir_bytes.size() < 28) {
                return false;
            }
            header_size = 28;
        } else if (version != 1) {
            return false;
        }

        if (header_size + static_cast<std::size_t>(tree_size) > dir_bytes.size()) {
            return false;
        }
        out_data_section_offset = header_size + static_cast<std::size_t>(tree_size);

        std::vector<std::uint8_t> tree{};
        tree.resize(static_cast<std::size_t>(tree_size));
        std::memcpy(tree.data(), dir_bytes.data() + header_size, static_cast<std::size_t>(tree_size));

        std::size_t off = 0;
        std::string extension{};
        std::string directory{};
        std::string filename{};
        while (ReadCStringFromBuffer(tree, off, extension)) {
            if (extension.empty()) {
                break;
            }

            while (ReadCStringFromBuffer(tree, off, directory)) {
                if (directory.empty()) {
                    break;
                }

                while (ReadCStringFromBuffer(tree, off, filename)) {
                    if (filename.empty()) {
                        break;
                    }

                    std::uint32_t crc = 0;
                    std::uint16_t preload_bytes = 0;
                    std::uint16_t archive_index = 0;
                    std::uint32_t entry_offset = 0;
                    std::uint32_t entry_length = 0;
                    std::uint16_t terminator = 0;
                    if (!ReadU32FromBuffer(tree, off, crc)
                        || !ReadU16FromBuffer(tree, off, preload_bytes)
                        || !ReadU16FromBuffer(tree, off, archive_index)
                        || !ReadU32FromBuffer(tree, off, entry_offset)
                        || !ReadU32FromBuffer(tree, off, entry_length)
                        || !ReadU16FromBuffer(tree, off, terminator)) {
                        return false;
                    }
                    (void)crc;

                    if (terminator != 0xFFFFu) {
                        return false;
                    }

                    if (off + static_cast<std::size_t>(preload_bytes) > tree.size()) {
                        return false;
                    }

                    std::string full_path{};
                    if (directory != " " && !directory.empty()) {
                        full_path = directory;
                        full_path.push_back('/');
                    }
                    full_path += filename;
                    full_path.push_back('.');
                    full_path += extension;
                    full_path = NormalizePathLower(full_path);

                    VpkFileEntry entry{};
                    entry.full_path = std::move(full_path);
                    entry.archive_index = archive_index;
                    entry.entry_offset = entry_offset;
                    entry.entry_length = entry_length;
                    if (preload_bytes > 0) {
                        entry.preload.resize(preload_bytes);
                        std::memcpy(entry.preload.data(), tree.data() + off, preload_bytes);
                    }
                    off += static_cast<std::size_t>(preload_bytes);
                    out_entries.push_back(std::move(entry));
                }
            }
        }
        return true;
    }

    static std::filesystem::path BuildVpkArchivePath(const std::filesystem::path& dir_vpk, std::uint16_t archive_index) {
        std::string stem = dir_vpk.stem().string();
        if (EndsWith(stem, "_dir")) {
            stem.resize(stem.size() - 4);
        }

        char suffix[16]{};
        std::snprintf(suffix, sizeof(suffix), "_%03u.vpk", static_cast<unsigned>(archive_index));
        return dir_vpk.parent_path() / (stem + suffix);
    }

    static bool ReadBytesAt(const std::filesystem::path& path, std::uint32_t offset, std::uint32_t length, std::vector<std::uint8_t>& out) {
        if (length == 0) {
            return true;
        }

        std::ifstream file(path, std::ios::binary);
        if (!file) {
            return false;
        }
        file.seekg(0, std::ios::end);
        const std::streamoff size = file.tellg();
        if (size <= 0) {
            return false;
        }
        if (static_cast<std::uint64_t>(offset) + static_cast<std::uint64_t>(length) > static_cast<std::uint64_t>(size)) {
            return false;
        }
        file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        const std::size_t old_size = out.size();
        out.resize(old_size + static_cast<std::size_t>(length));
        file.read(reinterpret_cast<char*>(out.data() + old_size), static_cast<std::streamsize>(length));
        if (!file.good()) {
            out.resize(old_size);
            return false;
        }
        return true;
    }

    static bool ReadVpkEntryPayload(
        const std::filesystem::path& dir_vpk,
        const std::vector<std::uint8_t>& dir_bytes,
        std::size_t data_section_offset,
        const VpkFileEntry& entry,
        std::vector<std::uint8_t>& out_payload
    ) {
        out_payload = entry.preload;
        if (entry.entry_length == 0) {
            return !out_payload.empty();
        }

        if (entry.archive_index == 0x7FFFu) {
            const std::size_t rel_off = data_section_offset + static_cast<std::size_t>(entry.entry_offset);
            if (rel_off + static_cast<std::size_t>(entry.entry_length) <= dir_bytes.size()) {
                const std::size_t old = out_payload.size();
                out_payload.resize(old + static_cast<std::size_t>(entry.entry_length));
                std::memcpy(out_payload.data() + old, dir_bytes.data() + rel_off, entry.entry_length);
                return true;
            }

            const std::size_t abs_off = static_cast<std::size_t>(entry.entry_offset);
            if (abs_off + static_cast<std::size_t>(entry.entry_length) <= dir_bytes.size()) {
                const std::size_t old = out_payload.size();
                out_payload.resize(old + static_cast<std::size_t>(entry.entry_length));
                std::memcpy(out_payload.data() + old, dir_bytes.data() + abs_off, entry.entry_length);
                return true;
            }
            return false;
        }

        const std::filesystem::path archive_path = BuildVpkArchivePath(dir_vpk, entry.archive_index);
        return ReadBytesAt(archive_path, entry.entry_offset, entry.entry_length, out_payload);
    }

    static std::string NormalizeIconToken(std::string token) {
        token = ToLowerAscii(token);
        for (char& c : token) {
            if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9')) {
                c = '_';
            }
        }
        std::string compact{};
        compact.reserve(token.size());
        bool prev_us = false;
        for (char c : token) {
            if (c == '_') {
                if (!prev_us) {
                    compact.push_back(c);
                    prev_us = true;
                }
            } else {
                compact.push_back(c);
                prev_us = false;
            }
        }
        while (!compact.empty() && compact.front() == '_') compact.erase(compact.begin());
        while (!compact.empty() && compact.back() == '_') compact.pop_back();

        for (const char* prefix : { "weapon_", "icon_", "hud_", "equipment_", "panorama_", "inv_" }) {
            if (StartsWith(compact, prefix)) {
                compact = compact.substr(std::strlen(prefix));
            }
        }
        for (const char* suffix : { "_png", "_tga", "_jpg", "_jpeg", "_gif", "_bmp", "_svg", "_vtex", "_vsvg", "_c" }) {
            if (EndsWith(compact, suffix) && compact.size() > std::strlen(suffix)) {
                compact.resize(compact.size() - std::strlen(suffix));
            }
        }
        return compact;
    }

    static std::string TokenFromIconPath(const std::string& lower_path) {
        const std::size_t slash = lower_path.find_last_of('/');
        const std::string filename = (slash == std::string::npos) ? lower_path : lower_path.substr(slash + 1);
        const std::size_t dot = filename.find_last_of('.');
        const std::string stem = (dot == std::string::npos) ? filename : filename.substr(0, dot);
        return NormalizeIconToken(stem);
    }

    static const std::unordered_map<std::uint16_t, std::vector<std::string>>& WeaponIconAliases() {
        static const std::unordered_map<std::uint16_t, std::vector<std::string>> k_aliases = {
            { 1,  { "deagle", "deserteagle" } },
            { 2,  { "elite", "dualberettas", "dual_berettas" } },
            { 3,  { "fiveseven", "five_seven", "fn", "fn57" } },
            { 4,  { "glock", "glock18", "glock_18" } },
            { 7,  { "ak47", "ak_47" } },
            { 8,  { "aug" } },
            { 9,  { "awp" } },
            { 10, { "famas" } },
            { 11, { "g3sg1" } },
            { 13, { "galil", "galilar", "galil_ar" } },
            { 14, { "m249" } },
            { 16, { "m4a4" } },
            { 17, { "mac10", "mac_10" } },
            { 19, { "p90" } },
            { 23, { "mp5", "mp5sd", "mp5_sd" } },
            { 24, { "ump45", "ump_45" } },
            { 25, { "xm1014" } },
            { 26, { "bizon", "pp_bizon" } },
            { 27, { "mag7", "mag_7" } },
            { 28, { "negev" } },
            { 29, { "sawedoff", "sawed_off" } },
            { 30, { "tec9", "tec_9" } },
            { 31, { "zeus", "taser", "x27" } },
            { 32, { "p2000", "hkp2000" } },
            { 33, { "mp7" } },
            { 34, { "mp9" } },
            { 35, { "nova" } },
            { 36, { "p250" } },
            { 38, { "scar20", "scar_20" } },
            { 39, { "sg553", "sg556", "krieg", "sg_553", "sg_556" } },
            { 40, { "ssg08", "ssg_08", "scout" } },
            { 42, { "knife", "knife_t", "knife_ct" } },
            { 43, { "flash", "flashbang", "flash_grenade", "fb" } },
            { 44, { "he", "hegrenade", "he_grenade" } },
            { 45, { "smoke", "smokegrenade", "smoke_grenade" } },
            { 46, { "molotov" } },
            { 47, { "decoy" } },
            { 48, { "incendiary", "incgrenade", "inc_grenade" } },
            { 49, { "c4", "bomb" } },
            { 60, { "m4a1s", "m4a1_silencer", "m4a1suppressor", "m4a1_s" } },
            { 61, { "usp", "usp_silencer", "usp_s" } },
            { 63, { "cz75", "cz75a", "cz_75" } },
            { 64, { "revolver", "r8" } }
        };
        return k_aliases;
    }

    static std::filesystem::path ResolvePakDirFromProcessId(std::uint32_t cs2_pid) {
        if (cs2_pid == 0) {
            return {};
        }

        HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(cs2_pid));
        if (!proc) {
            return {};
        }

        wchar_t image_path[1024]{};
        DWORD path_len = static_cast<DWORD>(std::size(image_path));
        const BOOL ok = QueryFullProcessImageNameW(proc, 0, image_path, &path_len);
        CloseHandle(proc);
        if (!ok || path_len == 0) {
            return {};
        }

        std::filesystem::path cur = std::filesystem::path(image_path).parent_path();
        for (int i = 0; i < 8 && !cur.empty(); ++i) {
            const std::filesystem::path candidate = cur / "game" / "csgo" / "pak01_dir.vpk";
            if (PathExistsNoThrow(candidate)) {
                return candidate;
            }
            const std::filesystem::path parent = cur.parent_path();
            if (parent == cur) {
                break;
            }
            cur = parent;
        }
        return {};
    }

    static std::filesystem::path ResolvePakDirPath(std::uint32_t cs2_pid) {
        if (const char* env_path = std::getenv("PROJECT69_CS2_PAK_PATH"); env_path && env_path[0] != '\0') {
            const std::filesystem::path p = env_path;
            if (PathExistsNoThrow(p)) {
                return p;
            }
        }

        if (std::filesystem::path from_proc = ResolvePakDirFromProcessId(cs2_pid); !from_proc.empty()) {
            return from_proc;
        }

        const std::filesystem::path defaults[] = {
            "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Counter-Strike Global Offensive\\game\\csgo\\pak01_dir.vpk",
            "C:\\Program Files\\Steam\\steamapps\\common\\Counter-Strike Global Offensive\\game\\csgo\\pak01_dir.vpk",
            "D:\\Steam\\steamapps\\common\\Counter-Strike Global Offensive\\game\\csgo\\pak01_dir.vpk",
            "D:\\SteamLibrary\\steamapps\\common\\Counter-Strike Global Offensive\\game\\csgo\\pak01_dir.vpk"
        };
        for (const auto& p : defaults) {
            if (PathExistsNoThrow(p)) {
                return p;
            }
        }

        const std::array<std::filesystem::path, 4> suffixes = {
            std::filesystem::path("SteamLibrary") / "steamapps" / "common" / "Counter-Strike Global Offensive" / "game" / "csgo" / "pak01_dir.vpk",
            std::filesystem::path("Steam") / "steamapps" / "common" / "Counter-Strike Global Offensive" / "game" / "csgo" / "pak01_dir.vpk",
            std::filesystem::path("Program Files (x86)") / "Steam" / "steamapps" / "common" / "Counter-Strike Global Offensive" / "game" / "csgo" / "pak01_dir.vpk",
            std::filesystem::path("Program Files") / "Steam" / "steamapps" / "common" / "Counter-Strike Global Offensive" / "game" / "csgo" / "pak01_dir.vpk"
        };
        for (char drive = 'C'; drive <= 'Z'; ++drive) {
            const std::string root = std::string(1, drive) + ":\\";
            const UINT dtype = GetDriveTypeA(root.c_str());
            if (dtype != DRIVE_FIXED && dtype != DRIVE_REMOTE) {
                continue;
            }
            const std::filesystem::path base = std::filesystem::path(root);
            for (const auto& suffix : suffixes) {
                const std::filesystem::path candidate = base / suffix;
                if (PathExistsNoThrow(candidate)) {
                    return candidate;
                }
            }
        }

        return {};
    }

    static bool ReadWholeTextFile(const std::filesystem::path& path, std::string& out_text) {
        out_text.clear();
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            return false;
        }
        file.seekg(0, std::ios::end);
        const std::streamoff size = file.tellg();
        if (size <= 0) {
            return false;
        }
        file.seekg(0, std::ios::beg);
        out_text.resize(static_cast<std::size_t>(size));
        file.read(out_text.data(), size);
        return file.good();
    }

    struct Float3 {
        float x{};
        float y{};
        float z{};
    };

    struct TriangleIndex3 {
        std::int32_t a{};
        std::int32_t b{};
        std::int32_t c{};
    };

    static bool g_map_collision_parser_attempted = false;
    static std::string g_map_collision_parser_status{ "not_attempted" };

    static std::filesystem::path ResolveEmbeddedMapParserOutputDir() {
        auto try_ensure_dir = [](const std::filesystem::path& candidate) -> std::filesystem::path {
            if (candidate.empty()) {
                return {};
            }
            std::error_code ec{};
            std::filesystem::path p = candidate;
            p.make_preferred();
            if (!std::filesystem::exists(p, ec)) {
                ec.clear();
                std::filesystem::create_directories(p, ec);
                if (ec) {
                    return {};
                }
            }
            ec.clear();
            if (std::filesystem::is_directory(p, ec) && !ec) {
                return p;
            }
            return {};
        };

        const std::string cfg_hint = TrimAscii(std::string(g_Config.settings.map_vis_reserved));
        if (!cfg_hint.empty()) {
            if (std::filesystem::path configured = try_ensure_dir(std::filesystem::path(cfg_hint)); !configured.empty()) {
                return configured;
            }
        }

        if (const char* env = std::getenv("PROJECT69_TRI_DIR"); env && env[0] != '\0') {
            if (std::filesystem::path env_dir = try_ensure_dir(std::filesystem::path(env)); !env_dir.empty()) {
                return env_dir;
            }
        }

        std::error_code ec{};
        const std::filesystem::path cwd = std::filesystem::current_path(ec);
        const std::filesystem::path exe_dir = GetExecutableDirectory();
        const std::string leaf_lower = ToLowerAscii(cwd.filename().string());

        const std::array<std::filesystem::path, 6> candidates = {
            (leaf_lower == "testing") ? (cwd / "tri") : (cwd / "testing" / "tri"),
            cwd / "tri",
            exe_dir / "testing" / "tri",
            exe_dir / "tri",
            exe_dir.parent_path() / "testing" / "tri",
            exe_dir.parent_path() / "tri"
        };

        for (const auto& candidate : candidates) {
            if (std::filesystem::path out = try_ensure_dir(candidate); !out.empty()) {
                return out;
            }
        }

        if (leaf_lower == "testing") {
            return cwd / "tri";
        }
        return cwd / "testing" / "tri";
    }

    static bool IsHexChar(char c) {
        return (c >= '0' && c <= '9')
            || (c >= 'a' && c <= 'f')
            || (c >= 'A' && c <= 'F');
    }

    static std::string ExtractPrintableText(std::span<const std::uint8_t> payload) {
        std::string out{};
        out.reserve(payload.size());
        bool last_space = false;
        for (const std::uint8_t b : payload) {
            if (b == '\r' || b == '\n' || b == '\t') {
                out.push_back(static_cast<char>(b));
                last_space = false;
                continue;
            }
            if (b >= 0x20 && b <= 0x7E) {
                out.push_back(static_cast<char>(b));
                last_space = false;
                continue;
            }
            if (!last_space) {
                out.push_back(' ');
                last_space = true;
            }
        }
        return out;
    }

    static std::vector<std::uint8_t> HexStringToBytes(std::string_view hex_text) {
        std::string clean{};
        clean.reserve(hex_text.size());
        for (char c : hex_text) {
            if (IsHexChar(c)) {
                clean.push_back(c);
            }
        }
        if ((clean.size() & 1u) != 0u) {
            clean.pop_back();
        }

        std::vector<std::uint8_t> out{};
        out.reserve(clean.size() / 2u);
        for (std::size_t i = 0; i + 1 < clean.size(); i += 2) {
            const char byte_chars[3] = { clean[i], clean[i + 1], '\0' };
            out.push_back(static_cast<std::uint8_t>(std::strtoul(byte_chars, nullptr, 16)));
        }
        return out;
    }

    static std::vector<std::string> ExtractHexBlocksForSection(std::string_view text, std::string_view section_name) {
        std::vector<std::string> blocks{};
        std::size_t pos = 0;
        while (true) {
            pos = text.find(section_name, pos);
            if (pos == std::string_view::npos) {
                break;
            }

            const std::size_t hex_begin = text.find("#[", pos);
            if (hex_begin == std::string_view::npos) {
                pos += section_name.size();
                continue;
            }
            const std::size_t data_begin = hex_begin + 2;
            const std::size_t data_end = text.find(']', data_begin);
            if (data_end == std::string_view::npos || data_end <= data_begin) {
                pos += section_name.size();
                continue;
            }

            blocks.emplace_back(text.substr(data_begin, data_end - data_begin));
            pos = data_end + 1;
        }
        return blocks;
    }

    static std::vector<Float3> ParseVerticesFromHexBlock(std::string_view hex_block) {
        std::vector<Float3> out{};
        const std::vector<std::uint8_t> bytes = HexStringToBytes(hex_block);
        if (bytes.size() < sizeof(Float3) || (bytes.size() % sizeof(Float3)) != 0u) {
            return out;
        }
        out.resize(bytes.size() / sizeof(Float3));
        std::memcpy(out.data(), bytes.data(), bytes.size());
        return out;
    }

    static std::vector<TriangleIndex3> ParseTrianglesFromHexBlock(std::string_view hex_block) {
        std::vector<TriangleIndex3> out{};
        const std::vector<std::uint8_t> bytes = HexStringToBytes(hex_block);
        if (bytes.size() < 12u) {
            return out;
        }

        auto parse_stride = [&](std::size_t stride) -> std::vector<TriangleIndex3> {
            std::vector<TriangleIndex3> tris{};
            if (stride < 12u || (bytes.size() % stride) != 0u) {
                return tris;
            }
            const std::size_t n = bytes.size() / stride;
            tris.reserve(n);
            for (std::size_t i = 0; i < n; ++i) {
                const std::uint8_t* p = bytes.data() + i * stride;
                TriangleIndex3 t{};
                std::memcpy(&t.a, p + 0, 4);
                std::memcpy(&t.b, p + 4, 4);
                std::memcpy(&t.c, p + 8, 4);
                tris.push_back(t);
            }
            return tris;
        };

        out = parse_stride(12u);
        if (!out.empty()) {
            return out;
        }
        return parse_stride(16u);
    }

    static bool IsFinite3(const Float3& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    }

    static std::size_t ParseCollisionTrianglesFromPayload(
        std::span<const std::uint8_t> payload,
        std::vector<float>& out_tri9
    ) {
        const std::string text = ExtractPrintableText(payload);
        if (text.find("m_Vertices") == std::string::npos || text.find("m_Triangles") == std::string::npos) {
            return 0;
        }

        const auto vertex_blocks = ExtractHexBlocksForSection(text, "m_Vertices");
        const auto tri_blocks = ExtractHexBlocksForSection(text, "m_Triangles");
        if (vertex_blocks.empty() || tri_blocks.empty()) {
            return 0;
        }

        const std::size_t pair_count = (std::min)(vertex_blocks.size(), tri_blocks.size());
        std::size_t generated = 0;
        for (std::size_t i = 0; i < pair_count; ++i) {
            const auto vertices = ParseVerticesFromHexBlock(vertex_blocks[i]);
            const auto triangles = ParseTrianglesFromHexBlock(tri_blocks[i]);
            if (vertices.empty() || triangles.empty()) {
                continue;
            }

            for (const auto& t : triangles) {
                if (t.a < 0 || t.b < 0 || t.c < 0) {
                    continue;
                }
                const std::size_t a = static_cast<std::size_t>(t.a);
                const std::size_t b = static_cast<std::size_t>(t.b);
                const std::size_t c = static_cast<std::size_t>(t.c);
                if (a >= vertices.size() || b >= vertices.size() || c >= vertices.size()) {
                    continue;
                }
                const Float3& v0 = vertices[a];
                const Float3& v1 = vertices[b];
                const Float3& v2 = vertices[c];
                if (!IsFinite3(v0) || !IsFinite3(v1) || !IsFinite3(v2)) {
                    continue;
                }
                out_tri9.push_back(v0.x); out_tri9.push_back(v0.y); out_tri9.push_back(v0.z);
                out_tri9.push_back(v1.x); out_tri9.push_back(v1.y); out_tri9.push_back(v1.z);
                out_tri9.push_back(v2.x); out_tri9.push_back(v2.y); out_tri9.push_back(v2.z);
                ++generated;
            }
        }
        return generated;
    }

    static std::string MapTokenFromAssetPath(const std::string& lower_path) {
        std::string p = lower_path;
        const std::size_t maps_pos = p.find("/maps/");
        if (maps_pos != std::string::npos) {
            p = p.substr(maps_pos + 6);
        }
        if (StartsWith(p, "maps/")) {
            p = p.substr(5);
        }
        const std::size_t slash = p.find('/');
        if (slash != std::string::npos) {
            p = p.substr(0, slash);
        }
        const std::size_t dot = p.find('.');
        if (dot != std::string::npos) {
            p = p.substr(0, dot);
        }
        return ToLowerAscii(TrimAscii(p));
    }

    static void AppendCollisionTextSection(
        std::unordered_map<std::string, std::string>& map_vphys_text,
        std::unordered_map<std::string, std::size_t>& map_vphys_sections,
        const std::string& token,
        const std::string& source_label,
        std::string_view text
    ) {
        if (token.empty() || text.empty()) {
            return;
        }
        std::string& out = map_vphys_text[token];
        if (!out.empty()) {
            out.append("\n\n");
        }
        out.append("////////////////////////////////////////////////////////////\n");
        out.append("source: ");
        out.append(source_label);
        out.append("\n");
        out.append("////////////////////////////////////////////////////////////\n");
        out.append(text.data(), text.size());
        map_vphys_sections[token]++;
    }

    static bool HasExistingEmbeddedMapParserCache(const std::filesystem::path& out_root) {
        if (!PathExistsNoThrow(out_root)) {
            return false;
        }
        std::size_t tri_count = 0;
        std::size_t vphys_count = 0;
        std::error_code ec{};
        for (const auto& it : std::filesystem::directory_iterator(out_root, std::filesystem::directory_options::skip_permission_denied, ec)) {
            if (ec || !it.is_regular_file(ec)) {
                continue;
            }
            const std::string lower = NormalizePathLower(it.path().filename().string());
            if (EndsWith(lower, ".tri")) {
                ++tri_count;
            } else if (EndsWith(lower, ".vphys")) {
                ++vphys_count;
            }
        }
        return tri_count > 0 && vphys_count > 0;
    }

    static std::string BuildEmbeddedMapCollisionParserCache(std::uint32_t cs2_pid) {
        const std::filesystem::path pak_dir = ResolvePakDirPath(cs2_pid);
        if (pak_dir.empty()) {
            return "embedded parser skipped: pak01_dir.vpk not found";
        }

        const std::filesystem::path out_root = ResolveEmbeddedMapParserOutputDir();
        std::error_code ec{};
        std::filesystem::create_directories(out_root, ec);
        if (ec) {
            return "embedded parser failed: cannot create output directory";
        }

        if (HasExistingEmbeddedMapParserCache(out_root)) {
            return "embedded parser cache ready at " + out_root.string();
        }

        std::vector<std::filesystem::path> vpk_sources{};
        vpk_sources.push_back(pak_dir);

        const std::filesystem::path maps_dir = pak_dir.parent_path() / "maps";
        if (PathExistsNoThrow(maps_dir)) {
            std::error_code maps_ec{};
            for (const auto& it : std::filesystem::directory_iterator(maps_dir, std::filesystem::directory_options::skip_permission_denied, maps_ec)) {
                if (maps_ec || !it.is_regular_file(maps_ec)) {
                    continue;
                }
                const std::string lower = NormalizePathLower(it.path().filename().string());
                if (EndsWith(lower, ".vpk")) {
                    vpk_sources.push_back(it.path());
                }
            }
        }

        std::unordered_map<std::string, std::vector<float>> map_triangles{};
        std::unordered_map<std::string, std::size_t> map_tri_sources{};
        std::unordered_map<std::string, std::string> map_vphys_text{};
        std::unordered_map<std::string, std::size_t> map_vphys_sections{};

        std::size_t parsed_vpk_sources = 0;
        std::size_t map_collision_assets = 0;
        std::size_t parsed_assets = 0;
        std::size_t failed_assets = 0;

        for (const auto& vpk_path : vpk_sources) {
            std::vector<std::uint8_t> dir_bytes{};
            if (!ReadWholeFile(vpk_path, dir_bytes)) {
                continue;
            }

            std::size_t data_section_offset = 0;
            std::vector<VpkFileEntry> entries{};
            if (!ParseVpkDirectoryEntries(dir_bytes, data_section_offset, entries)) {
                continue;
            }
            ++parsed_vpk_sources;

            for (const auto& e : entries) {
                const bool maybe_map_path = StartsWith(e.full_path, "maps/")
                    || EndsWith(e.full_path, ".vphys_c")
                    || EndsWith(e.full_path, ".vmap_c");
                if (!maybe_map_path) {
                    continue;
                }
                if (!EndsWith(e.full_path, ".vphys_c") && !EndsWith(e.full_path, ".vmap_c")) {
                    continue;
                }
                ++map_collision_assets;

                const std::string token = MapTokenFromAssetPath(e.full_path);
                if (token.empty()) {
                    ++failed_assets;
                    continue;
                }

                std::vector<std::uint8_t> payload{};
                if (!ReadVpkEntryPayload(vpk_path, dir_bytes, data_section_offset, e, payload) || payload.empty()) {
                    ++failed_assets;
                    continue;
                }

                const std::string printable = ExtractPrintableText(std::span<const std::uint8_t>(payload.data(), payload.size()));
                if (!printable.empty()) {
                    AppendCollisionTextSection(map_vphys_text, map_vphys_sections, token, e.full_path, printable);
                }

                std::vector<float>& tri = map_triangles[token];
                const std::size_t before = tri.size() / 9u;
                const std::size_t added = ParseCollisionTrianglesFromPayload(std::span<const std::uint8_t>(payload.data(), payload.size()), tri);
                if (added > 0) {
                    ++parsed_assets;
                    ++map_tri_sources[token];
                } else if (before == 0 && tri.empty()) {
                    map_triangles.erase(token);
                }
            }
        }

        std::size_t decompiled_vphys_files = 0;
        std::size_t decompiled_triangles_added = 0;
        const std::filesystem::path s2v_cli = ResolveSource2ViewerCliPath(pak_dir);
        if (!s2v_cli.empty()) {
            const std::filesystem::path decomp_root = out_root / "_decompiled_vphys";
            std::error_code dec_ec{};
            std::filesystem::create_directories(decomp_root, dec_ec);
            if (!dec_ec) {
                for (const auto& vpk_path : vpk_sources) {
                    const std::string map_token = ToLowerAscii(vpk_path.stem().string());
                    if (map_token == "pak01_dir") {
                        continue;
                    }

                    const std::filesystem::path out_dir = decomp_root / map_token;
                    std::filesystem::create_directories(out_dir, dec_ec);
                    if (dec_ec) {
                        continue;
                    }

                    const std::wstring cmd = L"\"" + AsWidePath(s2v_cli) + L"\" "
                        L"-i \"" + AsWidePath(vpk_path) + L"\" "
                        L"-d -e \"vphys_c\" -f \"maps/\" "
                        L"-o \"" + AsWidePath(out_dir) + L"\" "
                        L"--threads 4";
                    DWORD exit_code = 1;
                    if (!RunProcessHidden(cmd, out_dir, 240000, exit_code) || exit_code != 0) {
                        continue;
                    }
                }

                std::error_code scan_ec{};
                for (const auto& it : std::filesystem::recursive_directory_iterator(decomp_root, std::filesystem::directory_options::skip_permission_denied, scan_ec)) {
                    if (scan_ec || !it.is_regular_file(scan_ec)) {
                        continue;
                    }

                    const std::string lower = NormalizePathLower(it.path().generic_string());
                    if (!EndsWith(lower, ".vphys")) {
                        continue;
                    }
                    ++decompiled_vphys_files;

                    std::string text{};
                    if (!ReadWholeTextFile(it.path(), text) || text.empty()) {
                        continue;
                    }

                    std::string token = MapTokenFromAssetPath(lower);
                    if (token.empty()) {
                        token = ToLowerAscii(it.path().parent_path().filename().string());
                    }
                    if (token.empty()) {
                        continue;
                    }

                    AppendCollisionTextSection(map_vphys_text, map_vphys_sections, token, it.path().generic_string(), text);

                    std::vector<float>& tri = map_triangles[token];
                    if (tri.empty()) {
                        const std::vector<std::uint8_t> bytes(text.begin(), text.end());
                        const std::size_t added = ParseCollisionTrianglesFromPayload(std::span<const std::uint8_t>(bytes.data(), bytes.size()), tri);
                        if (added > 0) {
                            decompiled_triangles_added += added;
                            ++map_tri_sources[token];
                        } else if (tri.empty()) {
                            map_triangles.erase(token);
                        }
                    }
                }
            }
        }

        std::size_t exported_tri_maps = 0;
        std::size_t exported_triangles = 0;
        for (const auto& [token, tri_data] : map_triangles) {
            if (token.empty() || tri_data.empty() || (tri_data.size() % 9u) != 0u) {
                continue;
            }
            const std::filesystem::path out_file = out_root / (token + ".tri");
            std::ofstream out(out_file, std::ios::binary | std::ios::trunc);
            if (!out) {
                continue;
            }
            out.write(reinterpret_cast<const char*>(tri_data.data()), static_cast<std::streamsize>(tri_data.size() * sizeof(float)));
            if (!out.good()) {
                continue;
            }
            ++exported_tri_maps;
            exported_triangles += (tri_data.size() / 9u);
        }

        std::size_t exported_vphys_maps = 0;
        for (const auto& [token, vphys_text] : map_vphys_text) {
            if (token.empty() || vphys_text.empty()) {
                continue;
            }
            const std::filesystem::path out_file = out_root / (token + ".vphys");
            std::ofstream out(out_file, std::ios::binary | std::ios::trunc);
            if (!out) {
                continue;
            }
            out.write(vphys_text.data(), static_cast<std::streamsize>(vphys_text.size()));
            if (!out.good()) {
                continue;
            }
            ++exported_vphys_maps;
        }

        const std::filesystem::path summary_file = out_root / "_collision_summary.txt";
        std::ofstream summary(summary_file, std::ios::trunc);
        if (summary) {
            summary << "seed_vpk=" << pak_dir.string() << "\n";
            summary << "parsed_vpk_sources=" << parsed_vpk_sources << "\n";
            summary << "map_collision_assets=" << map_collision_assets << "\n";
            summary << "parsed_assets=" << parsed_assets << "\n";
            summary << "failed_assets=" << failed_assets << "\n";
            summary << "decompiled_vphys_files=" << decompiled_vphys_files << "\n";
            summary << "decompiled_triangles_added=" << decompiled_triangles_added << "\n";
            summary << "exported_maps=" << exported_tri_maps << "\n";
            summary << "exported_triangles=" << exported_triangles << "\n";
            summary << "exported_vphys_maps=" << exported_vphys_maps << "\n";
            for (const auto& [token, tri_data] : map_triangles) {
                summary << token
                    << " triangles=" << (tri_data.size() / 9u)
                    << " tri_sources=" << map_tri_sources[token]
                    << " vphys_sections=" << map_vphys_sections[token]
                    << "\n";
            }
        }

        std::ostringstream status{};
        status << "embedded parser ready: out=\"" << out_root.string() << "\""
            << " tri_maps=" << exported_tri_maps
            << " triangles=" << exported_triangles
            << " vphys_maps=" << exported_vphys_maps
            << " parsed_assets=" << parsed_assets
            << " decompiled_vphys=" << decompiled_vphys_files
            << " decompiled_triangles=" << decompiled_triangles_added;
        return status.str();
    }

    static bool ExtractKv3QuotedField(std::string_view kv3_text, std::string_view field_name, std::string& out_value) {
        out_value.clear();
        const std::string pattern = std::string(field_name) + " = \"";
        const std::size_t pos = kv3_text.find(pattern);
        if (pos == std::string_view::npos) {
            return false;
        }

        std::size_t i = pos + pattern.size();
        while (i < kv3_text.size()) {
            const char c = kv3_text[i++];
            if (c == '"') {
                return true;
            }
            if (c == '\\' && i < kv3_text.size()) {
                const char esc = kv3_text[i++];
                switch (esc) {
                case 'n': out_value.push_back('\n'); break;
                case 'r': out_value.push_back('\r'); break;
                case 't': out_value.push_back('\t'); break;
                case '\\': out_value.push_back('\\'); break;
                case '"': out_value.push_back('"'); break;
                default:
                    out_value.push_back(esc);
                    break;
                }
            } else {
                out_value.push_back(c);
            }
        }
        return false;
    }

    static std::filesystem::path ResolveStupidKv3CacheDir() {
        if (const char* env_path = std::getenv("PROJECT69_ICON_KV3_DIR"); env_path && env_path[0] != '\0') {
            return env_path;
        }

        if (const char* pub = std::getenv("PUBLIC"); pub && pub[0] != '\0') {
            return std::filesystem::path(pub)
                / "Music"
                / "Samples"
                / "SystemColorProfiles"
                / "Project69"
                / "kv3_cache";
        }

        return std::filesystem::temp_directory_path() / "project69_kv3_cache";
    }

    static std::string EscapeKv3String(std::string_view in) {
        std::string out{};
        out.reserve(in.size() + 16);
        for (char c : in) {
            switch (c) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    out.push_back(' ');
                } else {
                    out.push_back(c);
                }
                break;
            }
        }
        return out;
    }

    static std::filesystem::path BuildKv3ExportFilePath(const std::filesystem::path& root, std::string relative_vpk_path) {
        for (char& c : relative_vpk_path) {
            if (c == '/') {
                c = '\\';
            }
        }
        std::filesystem::path out = root / relative_vpk_path;
        out += ".kv3";
        return out;
    }

    static bool WriteKv3IconRecordFile(
        const std::filesystem::path& out_path,
        std::string_view source_path,
        std::span<const std::uint8_t> payload,
        std::string_view embedded_svg
    ) {
        std::error_code ec{};
        std::filesystem::create_directories(out_path.parent_path(), ec);
        if (ec) {
            return false;
        }

        std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
        if (!out) {
            return false;
        }

        out << "<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->\n";
        out << "{\n";
        out << "    source_path = \"" << EscapeKv3String(source_path) << "\"\n";
        out << "    payload_size = " << static_cast<unsigned long long>(payload.size()) << "\n";
        out << "    embedded_svg = \"" << EscapeKv3String(embedded_svg) << "\"\n";
        out << "}\n";
        return out.good();
    }

    static std::size_t CountKv3Files(const std::filesystem::path& dir) {
        std::size_t count = 0;
        std::error_code ec{};
        for (const auto& it : std::filesystem::recursive_directory_iterator(dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
            if (ec || !it.is_regular_file(ec)) {
                continue;
            }
            const std::string lower = NormalizePathLower(it.path().generic_string());
            if (EndsWith(lower, ".kv3")) {
                ++count;
            }
        }
        return count;
    }

    static std::size_t GenerateKv3IconCacheFromVpk(
        const std::filesystem::path& pak_dir,
        std::string& out_debug_info
    ) {
        out_debug_info = "kv3_cache_generation_not_started";
        if (pak_dir.empty() || !PathExistsNoThrow(pak_dir)) {
            out_debug_info = "kv3_cache_generation_skipped_missing_pak";
            return 0;
        }

        const std::filesystem::path cache_root = ResolveStupidKv3CacheDir();
        std::error_code ec{};
        std::filesystem::create_directories(cache_root, ec);
        if (ec) {
            out_debug_info = "kv3_cache_generation_failed_create_dir";
            return 0;
        }

        const std::size_t existing = CountKv3Files(cache_root);
        if (existing >= 100) {
            out_debug_info = "kv3_cache_ready dir=\"" + cache_root.string() + "\" files=" + std::to_string(static_cast<unsigned long long>(existing));
            return existing;
        }

        std::vector<std::uint8_t> dir_bytes{};
        if (!ReadWholeFile(pak_dir, dir_bytes)) {
            out_debug_info = "kv3_cache_generation_failed_read_pak";
            return 0;
        }

        std::size_t data_section_offset = 0;
        std::vector<VpkFileEntry> entries{};
        if (!ParseVpkDirectoryEntries(dir_bytes, data_section_offset, entries)) {
            out_debug_info = "kv3_cache_generation_failed_parse_vpk";
            return 0;
        }

        std::size_t exported = 0;
        std::size_t failed = 0;
        for (const auto& e : entries) {
            if (!IsCandidateIconPath(e.full_path, 0) && !IsEconBaseWeaponIconPath(e.full_path)) {
                continue;
            }
            if (!IsCompiledIconExtension(e.full_path)) {
                continue;
            }

            std::vector<std::uint8_t> payload{};
            if (!ReadVpkEntryPayload(pak_dir, dir_bytes, data_section_offset, e, payload) || payload.empty()) {
                ++failed;
                continue;
            }

            std::vector<std::uint8_t> svg{};
            if (!TryExtractEmbeddedSvgDocument(std::span<const std::uint8_t>(payload.data(), payload.size()), svg)) {
                continue;
            }

            const std::filesystem::path out_path = BuildKv3ExportFilePath(cache_root, e.full_path);
            const std::string embedded_svg(reinterpret_cast<const char*>(svg.data()), svg.size());
            if (!WriteKv3IconRecordFile(
                out_path,
                e.full_path,
                std::span<const std::uint8_t>(payload.data(), payload.size()),
                embedded_svg)) {
                ++failed;
                continue;
            }
            ++exported;
        }

        const std::size_t final_count = CountKv3Files(cache_root);
        std::ostringstream oss;
        oss << "kv3_cache_generated dir=\"" << cache_root.string() << "\""
            << " exported=" << exported
            << " failed=" << failed
            << " total=" << final_count;
        out_debug_info = oss.str();
        return final_count;
    }

    static std::filesystem::path ResolveKv3IconExportDir() {
        if (const char* env_path = std::getenv("PROJECT69_ICON_KV3_DIR"); env_path && env_path[0] != '\0') {
            const std::filesystem::path p = env_path;
            if (PathExistsNoThrow(p)) {
                return p;
            }
        }

        const std::filesystem::path exe_dir = GetExecutableDirectory();
        const std::array<std::filesystem::path, 4> candidates = {
            exe_dir / "exports_kv3_text",
            exe_dir / "parser" / "exports_kv3_text",
            exe_dir.parent_path() / "parser" / "exports_kv3_text",
            std::filesystem::current_path() / "parser" / "exports_kv3_text"
        };

        for (const auto& p : candidates) {
            if (PathExistsNoThrow(p)) {
                return p;
            }
        }
        return {};
    }

    static std::size_t TryLoadWeaponIconsFromKv3Export(std::unordered_map<std::uint16_t, WeaponIconTexture>& target_cache, std::string& out_debug_info) {
        out_debug_info = "kv3_export_not_found";
        const std::filesystem::path kv3_dir = ResolveKv3IconExportDir();
        if (kv3_dir.empty()) {
            return 0;
        }

        const auto& aliases = WeaponIconAliases();
        std::unordered_map<std::string, WeaponIconTexture> token_icons{};
        std::size_t kv3_files_scanned = 0;
        std::size_t svg_loaded = 0;
        std::size_t svg_failed = 0;
        std::error_code ec{};
        for (const auto& it : std::filesystem::recursive_directory_iterator(kv3_dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
            if (ec || !it.is_regular_file(ec)) {
                continue;
            }
            const std::string lower_path = NormalizePathLower(it.path().generic_string());
            if (!EndsWith(lower_path, ".kv3")) {
                continue;
            }
            ++kv3_files_scanned;

            std::string kv3_text{};
            if (!ReadWholeTextFile(it.path(), kv3_text)) {
                ++svg_failed;
                continue;
            }

            std::string source_path{};
            std::string embedded_svg{};
            (void)ExtractKv3QuotedField(kv3_text, "source_path", source_path);
            if (!ExtractKv3QuotedField(kv3_text, "embedded_svg", embedded_svg) || embedded_svg.empty()) {
                ++svg_failed;
                continue;
            }

            if (source_path.empty()) {
                source_path = NormalizePathLower(it.path().generic_string());
            } else {
                source_path = NormalizePathLower(source_path);
            }

            std::vector<std::uint8_t> svg_bytes(embedded_svg.begin(), embedded_svg.end());
            int icon_w = 0;
            int icon_h = 0;
            auto srv = LoadTextureFromSvgBytes(std::span<const std::uint8_t>(svg_bytes.data(), svg_bytes.size()), &icon_w, &icon_h);
            if (!srv || icon_w <= 0 || icon_h <= 0) {
                ++svg_failed;
                continue;
            }

            const std::string token = TokenFromIconPath(source_path);
            if (token.empty()) {
                ++svg_failed;
                continue;
            }

            WeaponIconTexture icon{};
            icon.srv = std::move(srv);
            icon.width = icon_w;
            icon.height = icon_h;
            icon.source_path = source_path;
            token_icons[token] = std::move(icon);
            ++svg_loaded;
        }

        std::size_t mapped = 0;
        for (const auto& [weapon_id, names] : aliases) {
            WeaponIconTexture* best = nullptr;
            int best_score = -1;
            for (auto& [token, icon] : token_icons) {
                for (const std::string& alias : names) {
                    if (!TokenMatchesAlias(token, alias)) {
                        continue;
                    }
                    const int score = (token == alias) ? 1000 : 500;
                    if (!best || score > best_score) {
                        best = &icon;
                        best_score = score;
                    }
                    break;
                }
            }
            if (!best) {
                continue;
            }
            target_cache[weapon_id] = *best;
            ++mapped;
        }

        std::ostringstream oss;
        oss << "kv3_dir=\"" << kv3_dir.string() << "\""
            << " kv3_scanned=" << kv3_files_scanned
            << " svg_loaded=" << svg_loaded
            << " svg_failed=" << svg_failed
            << " mapped=" << mapped
            << "/" << aliases.size();
        out_debug_info = oss.str();
        return mapped;
    }

    static void EnsureWeaponIconsLoaded(std::uint32_t cs2_pid) {
        const int icon_source_mode = (std::clamp)(g_Config.ui.weapon_icon_source, 0, 1);
        if (g_weapon_icon_load_attempted_by_mode[icon_source_mode]) {
            g_weapon_icon_count = g_weapon_icon_count_by_mode[icon_source_mode];
            g_weapon_icon_source_tag = g_weapon_icon_source_tag_by_mode[icon_source_mode];
            g_weapon_icon_debug_info = g_weapon_icon_debug_info_by_mode[icon_source_mode];
            return;
        }
        g_weapon_icon_load_attempted_by_mode[icon_source_mode] = true;
        g_weapon_icon_count_by_mode[icon_source_mode] = 0;
        g_weapon_icon_source_tag_by_mode[icon_source_mode] = "loading";
        g_weapon_icon_debug_info_by_mode[icon_source_mode] = "loading";
        auto& target_cache = g_weapon_icon_textures_by_mode[icon_source_mode];
        target_cache.clear();

        const std::filesystem::path pak_dir = ResolvePakDirPath(cs2_pid);

        {
            std::string kv3_debug{};
            const std::size_t kv3_loaded = TryLoadWeaponIconsFromKv3Export(target_cache, kv3_debug);
            if (kv3_loaded > 0) {
                const char* mode_tag = (icon_source_mode == 1) ? "_buy" : "_std";
                g_weapon_icon_source_tag = std::string("kv3_files") + mode_tag;
                g_weapon_icon_debug_info = kv3_debug;
                g_weapon_icon_count_by_mode[icon_source_mode] = kv3_loaded;
                g_weapon_icon_source_tag_by_mode[icon_source_mode] = g_weapon_icon_source_tag;
                g_weapon_icon_debug_info_by_mode[icon_source_mode] = g_weapon_icon_debug_info;
                g_weapon_icon_count = g_weapon_icon_count_by_mode[icon_source_mode];
                return;
            }
        }

        if (pak_dir.empty()) {
            g_weapon_icon_source_tag = "pak_not_found";
            g_weapon_icon_debug_info = "pak path missing; looked via env/process/default Steam paths";
            g_weapon_icon_count_by_mode[icon_source_mode] = 0;
            g_weapon_icon_source_tag_by_mode[icon_source_mode] = g_weapon_icon_source_tag;
            g_weapon_icon_debug_info_by_mode[icon_source_mode] = g_weapon_icon_debug_info;
            g_weapon_icon_count = g_weapon_icon_count_by_mode[icon_source_mode];
            return;
        }

        std::vector<std::uint8_t> dir_bytes{};
        if (!ReadWholeFile(pak_dir, dir_bytes)) {
            g_weapon_icon_source_tag = "pak_read_failed";
            g_weapon_icon_debug_info = "failed to read pak directory file: " + pak_dir.string();
            g_weapon_icon_count_by_mode[icon_source_mode] = 0;
            g_weapon_icon_source_tag_by_mode[icon_source_mode] = g_weapon_icon_source_tag;
            g_weapon_icon_debug_info_by_mode[icon_source_mode] = g_weapon_icon_debug_info;
            g_weapon_icon_count = g_weapon_icon_count_by_mode[icon_source_mode];
            return;
        }

        std::size_t data_section_offset = 0;
        std::vector<VpkFileEntry> entries{};
        if (!ParseVpkDirectoryEntries(dir_bytes, data_section_offset, entries)) {
            g_weapon_icon_source_tag = "pak_parse_failed";
            g_weapon_icon_debug_info = "failed to parse VPK directory entries";
            g_weapon_icon_count_by_mode[icon_source_mode] = 0;
            g_weapon_icon_source_tag_by_mode[icon_source_mode] = g_weapon_icon_source_tag;
            g_weapon_icon_debug_info_by_mode[icon_source_mode] = g_weapon_icon_debug_info;
            g_weapon_icon_count = g_weapon_icon_count_by_mode[icon_source_mode];
            return;
        }

        struct Candidate {
            VpkFileEntry entry{};
            int score{ 0 };
        };
        std::unordered_map<std::string, Candidate> token_to_entry{};
        std::unordered_map<std::string, Candidate> token_to_raster_entry{};
        std::unordered_map<std::string, Candidate> token_to_econ_entry{};
        std::size_t candidate_file_count = 0;
        for (const auto& e : entries) {
            const std::string token = TokenFromIconPath(e.full_path);
            if (IsCandidateIconPath(e.full_path, icon_source_mode)) {
                ++candidate_file_count;
                if (!token.empty()) {
                    const int score = IconPathScore(e.full_path, icon_source_mode);
                    auto it = token_to_entry.find(token);
                    if (it == token_to_entry.end() || score > it->second.score) {
                        token_to_entry[token] = Candidate{ e, score };
                    }
                }
            }
            if (!token.empty()
                && IsRasterIconExtension(e.full_path)
                && IsCandidateIconPath(e.full_path, icon_source_mode)) {
                const int raster_score = IconPathScore(e.full_path, 0);
                auto rit = token_to_raster_entry.find(token);
                if (rit == token_to_raster_entry.end() || raster_score > rit->second.score) {
                    token_to_raster_entry[token] = Candidate{ e, raster_score };
                }
            }
            if (!token.empty() && IsEconBaseWeaponIconPath(e.full_path)) {
                const int econ_score = IconPathScore(e.full_path, 0) + 100;
                auto eit = token_to_econ_entry.find(token);
                if (eit == token_to_econ_entry.end() || econ_score > eit->second.score) {
                    token_to_econ_entry[token] = Candidate{ e, econ_score };
                }
            }
        }

        std::unordered_map<std::uint16_t, Candidate> selected_by_weapon{};
        const auto& aliases = WeaponIconAliases();
        const auto find_best_for_aliases = [](const std::unordered_map<std::string, Candidate>& source, const std::vector<std::string>& names) -> std::optional<Candidate> {
            const Candidate* best = nullptr;
            int best_match_score = -1;
            for (const auto& [token, cand] : source) {
                int match_score = -1;
                for (const std::string& alias : names) {
                    if (TokenMatchesAlias(token, alias)) {
                        match_score = (token == alias) ? 2000 : 1200;
                        match_score += cand.score;
                        break;
                    }
                }
                if (match_score < 0) {
                    continue;
                }
                if (!best || match_score > best_match_score) {
                    best = &cand;
                    best_match_score = match_score;
                }
            }
            if (!best) {
                return std::nullopt;
            }
            return *best;
        };
        for (const auto& [weapon_id, names] : aliases) {
            // Prefer raster files first because they decode directly and avoid S2V dependency.
            if (const auto raster_best = find_best_for_aliases(token_to_raster_entry, names); raster_best.has_value()) {
                selected_by_weapon[weapon_id] = *raster_best;
                continue;
            }
            if (const auto any_best = find_best_for_aliases(token_to_entry, names); any_best.has_value()) {
                selected_by_weapon[weapon_id] = *any_best;
            }
        }

        std::unordered_map<std::uint16_t, Candidate> selected_econ_by_weapon{};
        for (const auto& [weapon_id, names] : aliases) {
            if (const auto econ_best = find_best_for_aliases(token_to_econ_entry, names); econ_best.has_value()) {
                selected_econ_by_weapon[weapon_id] = *econ_best;
            }
        }

        std::size_t runtime_loaded_count = 0;
        std::size_t raster_loaded_count = 0;
        std::size_t econ_loaded_count = 0;
        std::size_t compiled_decode_loaded_count = 0;
        std::size_t compiled_decode_failed_count = 0;
        std::size_t s2v_loaded_count = 0;
        std::size_t s2v_candidates_count = 0;
        std::size_t s2v_raw_compiled_count = 0;
        std::size_t s2v_convert_attempts = 0;
        std::size_t s2v_convert_ok = 0;
        bool s2v_available = false;
        bool s2v_attempted = false;
        bool s2v_batch_ok = false;
        std::filesystem::path s2v_cli{};

        // Fallback for non-vtex icons or when Source2Viewer extraction did not decode a specific entry.
        for (const auto& [weapon_id, cand] : selected_by_weapon) {
            if (target_cache.find(weapon_id) != target_cache.end()) {
                continue;
            }

            std::vector<std::uint8_t> payload{};
            if (!ReadVpkEntryPayload(pak_dir, dir_bytes, data_section_offset, cand.entry, payload) || payload.empty()) {
                continue;
            }

            Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv{};
            int icon_w = 0;
            int icon_h = 0;
            std::string decode_reason{};
            if (!TryLoadTextureFromPayload(cand.entry.full_path, payload, srv, icon_w, icon_h, decode_reason)) {
                if (IsCompiledIconExtension(ToLowerAscii(cand.entry.full_path))) {
                    ++compiled_decode_failed_count;
                }
                continue;
            }

            WeaponIconTexture icon{};
            icon.srv = std::move(srv);
            icon.width = icon_w;
            icon.height = icon_h;
            icon.source_path = cand.entry.full_path;
            target_cache[weapon_id] = std::move(icon);
            ++runtime_loaded_count;
            if (decode_reason != "direct") {
                ++compiled_decode_loaded_count;
            }
        }

        if (icon_source_mode == 1 && !token_to_raster_entry.empty()) {
            for (const auto& [weapon_id, names] : aliases) {
                if (target_cache.find(weapon_id) != target_cache.end()) {
                    continue;
                }
                const Candidate* best = nullptr;
                int best_match_score = -1;
                for (const auto& [token, cand] : token_to_raster_entry) {
                    int match_score = -1;
                    for (const std::string& alias : names) {
                        if (TokenMatchesAlias(token, alias)) {
                            match_score = (token == alias) ? 2000 : 1200;
                            match_score += cand.score;
                            break;
                        }
                    }
                    if (match_score >= 0 && (!best || match_score > best_match_score)) {
                        best = &cand;
                        best_match_score = match_score;
                    }
                }
                if (!best) {
                    continue;
                }
                std::vector<std::uint8_t> payload{};
                if (!ReadVpkEntryPayload(pak_dir, dir_bytes, data_section_offset, best->entry, payload) || payload.empty()) {
                    continue;
                }
                Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv{};
                int icon_w = 0;
                int icon_h = 0;
                std::string decode_reason{};
                if (!TryLoadTextureFromPayload(best->entry.full_path, payload, srv, icon_w, icon_h, decode_reason)) {
                    if (IsCompiledIconExtension(ToLowerAscii(best->entry.full_path))) {
                        ++compiled_decode_failed_count;
                    }
                    continue;
                }
                WeaponIconTexture icon{};
                icon.srv = std::move(srv);
                icon.width = icon_w;
                icon.height = icon_h;
                icon.source_path = best->entry.full_path;
                target_cache[weapon_id] = std::move(icon);
                ++raster_loaded_count;
                if (decode_reason != "direct") {
                    ++compiled_decode_loaded_count;
                }
            }
        }

        // Internal fallback for equipment .vsvg_c: map by token to econ/base_weapons assets in the same VPK.
        for (const auto& [weapon_id, cand] : selected_econ_by_weapon) {
            if (target_cache.find(weapon_id) != target_cache.end()) {
                continue;
            }
            std::vector<std::uint8_t> payload{};
            if (!ReadVpkEntryPayload(pak_dir, dir_bytes, data_section_offset, cand.entry, payload) || payload.empty()) {
                continue;
            }
            Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv{};
            int icon_w = 0;
            int icon_h = 0;
            std::string decode_reason{};
            if (!TryLoadTextureFromPayload(cand.entry.full_path, payload, srv, icon_w, icon_h, decode_reason)) {
                if (IsCompiledIconExtension(ToLowerAscii(cand.entry.full_path))) {
                    ++compiled_decode_failed_count;
                }
                continue;
            }
            WeaponIconTexture icon{};
            icon.srv = std::move(srv);
            icon.width = icon_w;
            icon.height = icon_h;
            icon.source_path = cand.entry.full_path;
            target_cache[weapon_id] = std::move(icon);
            ++econ_loaded_count;
            if (decode_reason != "direct") {
                ++compiled_decode_loaded_count;
            }
        }

        if (target_cache.size() < aliases.size()) {
            s2v_cli = ResolveSource2ViewerCliPath(pak_dir);
            s2v_available = !s2v_cli.empty();
        }

        if (s2v_available && target_cache.size() < aliases.size()) {
            s2v_attempted = true;
            std::error_code ec{};
            const auto temp_base = std::filesystem::temp_directory_path(ec);
            if (!ec && !temp_base.empty()) {
                const auto now_ms = static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count());
                const std::filesystem::path out_dir = temp_base / ("project69_icons_" + std::to_string(now_ms));
                std::filesystem::create_directories(out_dir, ec);
                if (!ec && PathExistsNoThrow(out_dir)) {
                    const std::wstring cmd =
                        L"\"" + AsWidePath(s2v_cli) + L"\" "
                        L"-i \"" + AsWidePath(pak_dir) + L"\" "
                        L"--vpk_extensions \"vsvg_c,vtex_c,png,tga,jpg,jpeg,bmp,gif\" "
                        L"--vpk_filepath \"panorama/images/icons/equipment/\" "
                        L"-o \"" + AsWidePath(out_dir) + L"\" "
                        L"--threads 4";
                    DWORD exit_code = 1;
                    s2v_batch_ok = RunProcessHidden(cmd, out_dir, 15000, exit_code) && exit_code == 0;
                    if (s2v_batch_ok) {
                        std::vector<std::filesystem::path> generated_compiled_files{};
                        for (const auto& it : std::filesystem::recursive_directory_iterator(out_dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
                            if (ec || !it.is_regular_file(ec)) {
                                continue;
                            }
                            const std::string lower = NormalizePathLower(it.path().generic_string());
                            if (EndsWith(lower, ".vsvg_c")
                                || EndsWith(lower, ".vsvg")
                                || EndsWith(lower, ".vtex_c")
                                || EndsWith(lower, ".vtex")) {
                                generated_compiled_files.push_back(it.path());
                            }
                        }
                        if (generated_compiled_files.empty()) {
                            // Some S2V builds require explicit VPK extraction switch to write raw files.
                            const std::wstring cmd_extract =
                                L"\"" + AsWidePath(s2v_cli) + L"\" "
                                L"-i \"" + AsWidePath(pak_dir) + L"\" "
                                L"--vpk_extensions \"vsvg_c,vtex_c,png,tga,jpg,jpeg,bmp,gif\" "
                                L"--vpk_filepath \"panorama/images/icons/equipment/\" "
                                L"-o \"" + AsWidePath(out_dir) + L"\" "
                                L"--vpk_list";
                            DWORD list_exit = 1;
                            RunProcessHidden(cmd_extract, out_dir, 12000, list_exit);

                            for (const auto& it : std::filesystem::recursive_directory_iterator(out_dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
                                if (ec || !it.is_regular_file(ec)) {
                                    continue;
                                }
                                const std::string lower = NormalizePathLower(it.path().generic_string());
                                if (EndsWith(lower, ".vsvg_c")
                                    || EndsWith(lower, ".vsvg")
                                    || EndsWith(lower, ".vtex_c")
                                    || EndsWith(lower, ".vtex")) {
                                    generated_compiled_files.push_back(it.path());
                                }
                            }
                        }
                        s2v_raw_compiled_count = generated_compiled_files.size();

                        for (const auto& compiled_file : generated_compiled_files) {
                            const std::filesystem::path png_out = compiled_file.parent_path() / (compiled_file.stem().string() + ".png");
                            if (PathExistsNoThrow(png_out)) {
                                continue;
                            }
                            const std::wstring per_file_cmd =
                                L"\"" + AsWidePath(s2v_cli) + L"\" "
                                L"-i \"" + AsWidePath(compiled_file) + L"\" "
                                L"-o \"" + AsWidePath(png_out) + L"\" "
                                L"-d --texture_decode_flags auto";
                            DWORD per_exit = 1;
                            ++s2v_convert_attempts;
                            if (RunProcessHidden(per_file_cmd, compiled_file.parent_path(), 4000, per_exit) && per_exit == 0 && PathExistsNoThrow(png_out)) {
                                ++s2v_convert_ok;
                            }
                        }

                        struct FsCandidate {
                            std::filesystem::path path{};
                            int score{ 0 };
                        };
                        std::unordered_map<std::string, FsCandidate> token_to_file{};
                        for (const auto& it : std::filesystem::recursive_directory_iterator(out_dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
                            if (ec || !it.is_regular_file(ec)) {
                                continue;
                            }
                            const std::string lower = NormalizePathLower(it.path().generic_string());
                            if (!IsRasterIconExtension(lower)) {
                                continue;
                            }
                            const std::string token = TokenFromIconPath(lower);
                            if (token.empty()) {
                                continue;
                            }
                            const int score = IconPathScore(lower, icon_source_mode) + 4000;
                            auto fit = token_to_file.find(token);
                            if (fit == token_to_file.end() || score > fit->second.score) {
                                token_to_file[token] = FsCandidate{ it.path(), score };
                            }
                        }
                        s2v_candidates_count = token_to_file.size();

                        for (const auto& [weapon_id, names] : aliases) {
                            if (target_cache.find(weapon_id) != target_cache.end()) {
                                continue;
                            }
                            const FsCandidate* best = nullptr;
                            int best_score = -1;
                            for (const auto& [token, file_cand] : token_to_file) {
                                for (const std::string& alias : names) {
                                    if (!TokenMatchesAlias(token, alias)) {
                                        continue;
                                    }
                                    int score = file_cand.score + ((token == alias) ? 2000 : 1200);
                                    if (!best || score > best_score) {
                                        best = &file_cand;
                                        best_score = score;
                                    }
                                    break;
                                }
                            }
                            if (!best) {
                                continue;
                            }

                            std::vector<std::uint8_t> bytes{};
                            if (!ReadWholeFile(best->path, bytes) || bytes.empty()) {
                                continue;
                            }
                            const auto byte_ptr = reinterpret_cast<const std::byte*>(bytes.data());
                            const std::span<const std::byte> span(byte_ptr, bytes.size());
                            int icon_w = 0;
                            int icon_h = 0;
                            auto srv = draw::load_texture_from_memory(span, &icon_w, &icon_h);
                            if ((!srv || icon_w <= 0 || icon_h <= 0) && IsLikelySvgXml(bytes)) {
                                srv = LoadTextureFromSvgBytes(std::span<const std::uint8_t>(bytes.data(), bytes.size()), &icon_w, &icon_h);
                            }
                            if (!srv || icon_w <= 0 || icon_h <= 0) {
                                continue;
                            }
                            WeaponIconTexture icon{};
                            icon.srv = std::move(srv);
                            icon.width = icon_w;
                            icon.height = icon_h;
                            icon.source_path = best->path.string();
                            target_cache[weapon_id] = std::move(icon);
                            ++s2v_loaded_count;
                        }
                    }
                }
            }
        }

        std::size_t built_count = target_cache.size();

        if (icon_source_mode == 1
            && built_count == 0
            && !g_weapon_icon_textures_by_mode[0].empty()) {
            // Path restriction mode: do not fallback to non-selected icon datasets.
        }

        const char* mode_tag = (icon_source_mode == 1) ? "_buy" : "_std";
        if (built_count > 0) {
            if (s2v_loaded_count > 0) {
                g_weapon_icon_source_tag = "s2v_runtime";
            } else if (econ_loaded_count > 0 && runtime_loaded_count == 0 && raster_loaded_count == 0) {
                g_weapon_icon_source_tag = "vpk_econ_runtime";
            } else if (compiled_decode_loaded_count > 0) {
                g_weapon_icon_source_tag = "vpk_compiled_runtime";
            } else {
                g_weapon_icon_source_tag = "vpk_runtime";
            }
            g_weapon_icon_source_tag += mode_tag;
        } else if (candidate_file_count == 0) {
            g_weapon_icon_source_tag = "vpk_no_candidates";
            g_weapon_icon_source_tag += mode_tag;
        } else if (token_to_entry.empty()) {
            g_weapon_icon_source_tag = "vpk_no_alias_matches";
            g_weapon_icon_source_tag += mode_tag;
        } else {
            g_weapon_icon_source_tag = "vpk_assets_undecodable";
            g_weapon_icon_source_tag += mode_tag;
        }
        g_weapon_icon_count_by_mode[icon_source_mode] = built_count;
        g_weapon_icon_source_tag_by_mode[icon_source_mode] = g_weapon_icon_source_tag;
        {
            std::ostringstream oss;
            oss
                << "mode=" << (icon_source_mode == 1 ? "buy" : "std")
                << " pak=\"" << pak_dir.string() << "\""
                << " entries=" << entries.size()
                << " candidate_files=" << candidate_file_count
                << " token_matches=" << token_to_entry.size()
                << " econ_matches=" << token_to_econ_entry.size()
                << " alias_selected=" << selected_by_weapon.size()
                << " runtime_loaded=" << runtime_loaded_count
                << " buy_raster_loaded=" << raster_loaded_count
                << " econ_loaded=" << econ_loaded_count
                << " compiled_loaded=" << compiled_decode_loaded_count
                << " compiled_failed=" << compiled_decode_failed_count
                << " s2v_available=" << (s2v_available ? "yes" : "no")
                << " s2v_attempted=" << (s2v_attempted ? "yes" : "no")
                << " s2v_batch_ok=" << (s2v_batch_ok ? "yes" : "no")
                << " s2v_raw_compiled=" << s2v_raw_compiled_count
                << " s2v_convert=" << s2v_convert_ok << "/" << s2v_convert_attempts
                << " s2v_candidates=" << s2v_candidates_count
                << " s2v_loaded=" << s2v_loaded_count
                << " final=" << built_count
                << "/" << aliases.size();

            if (built_count < aliases.size()) {
                oss << " missing=[";
                int listed = 0;
                for (const auto& [weapon_id, _] : aliases) {
                    if (target_cache.find(weapon_id) != target_cache.end()) {
                        continue;
                    }
                    if (listed++ > 0) {
                        oss << ",";
                    }
                    const char* n = WeaponIdToName(weapon_id);
                    oss << (n ? n : "unknown");
                    if (listed >= 8) {
                        oss << ",...";
                        break;
                    }
                }
                oss << "]";
            }
            g_weapon_icon_debug_info = oss.str();
        }
        g_weapon_icon_debug_info_by_mode[icon_source_mode] = g_weapon_icon_debug_info;
        g_weapon_icon_count = g_weapon_icon_count_by_mode[icon_source_mode];
    }

    static const WeaponIconTexture* GetWeaponTextureById(std::uint16_t weapon_id) {
        const int icon_source_mode = (std::clamp)(g_Config.ui.weapon_icon_source, 0, 1);
        const auto& active_cache = g_weapon_icon_textures_by_mode[icon_source_mode];
        auto it = active_cache.find(weapon_id);
        if (it == active_cache.end()) {
            return nullptr;
        }
        return &it->second;
    }

    static std::pair<float, float> ComputeWeaponIconTextureFit(const WeaponIconTexture* tex, float slot_size) {
        if (!tex || tex->width <= 0 || tex->height <= 0 || slot_size <= 1.0f) {
            return { 0.0f, 0.0f };
        }

        const float aspect = static_cast<float>(tex->width) / static_cast<float>(tex->height);
        if (!std::isfinite(aspect) || aspect <= 0.0f) {
            return { 0.0f, 0.0f };
        }

        float draw_w = slot_size;
        float draw_h = slot_size;
        if (aspect >= 1.0f) {
            draw_h = slot_size / aspect;
        } else {
            draw_w = slot_size * aspect;
        }

        draw_w = (std::clamp)(draw_w, 6.0f, slot_size);
        draw_h = (std::clamp)(draw_h, 6.0f, slot_size);
        return { draw_w, draw_h };
    }

    static float ComputePlayerWeaponIconSlot(float box_height) {
        (void)box_height;
        // Fixed-size player weapon icon slot (distance-invariant on screen).
        return 18.0f;
    }

static float ComputeWorldWeaponIconSlot(float dist_m, float render_dist_m) {
    (void)dist_m;
    (void)render_dist_m;
    // Fixed-size world weapon icon slot (distance-invariant).
    return 16.0f;
}

    static void DrawWeaponIconTexture(
        const WeaponIconTexture* tex,
        float center_x,
        float y_top,
        float slot_size,
        const draw::rgba& color
    ) {
        if (!tex || !tex->srv || slot_size <= 1.0f) {
            return;
        }
        const auto size = ComputeWeaponIconTextureFit(tex, slot_size);
        const float draw_w = size.first;
        const float draw_h = size.second;
        if (draw_w <= 0.0f || draw_h <= 0.0f) {
            return;
        }

        const float y = y_top + (slot_size - draw_h) * 0.5f;
        draw::rect_textured(center_x - draw_w * 0.5f, y, draw_w, draw_h, tex->srv.Get(), 0.0f, 0.0f, 1.0f, 1.0f, color);
    }

}
