static std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

static std::string TrimAscii(std::string s) {
    std::size_t b = 0;
    while (b < s.size() && (s[b] == ' ' || s[b] == '\t' || s[b] == '"' || s[b] == '\'')) {
        ++b;
    }
    std::size_t e = s.size();
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '"' || s[e - 1] == '\'')) {
        --e;
    }
    return s.substr(b, e - b);
}

static bool IsLikelyMapToken(std::string_view token) {
    if (token.size() < 4 || token.size() > 96) {
        return false;
    }
    const std::string low = ToLowerAscii(std::string(token));
    return low.rfind("de_", 0) == 0
        || low.rfind("cs_", 0) == 0
        || low.rfind("ar_", 0) == 0
        || low.rfind("aim_", 0) == 0
        || low.rfind("workshop/", 0) == 0
        || low.find("/maps/") != std::string::npos
        || low.find("de_") != std::string::npos
        || low.find("cs_") != std::string::npos;
}

static std::string NormalizeMapToken(std::string token) {
    token = TrimAscii(token);
    if (token.empty()) {
        return {};
    }
    for (char& c : token) {
        if (c == '\\') {
            c = '/';
        }
    }

    const std::string low = ToLowerAscii(token);
    const std::size_t maps_pos = low.find("/maps/");
    if (maps_pos != std::string::npos) {
        token = token.substr(maps_pos + 6);
    }

    if (token.rfind("maps/", 0) == 0) {
        token = token.substr(5);
    }

    if (token.rfind("workshop/", 0) != 0) {
        const std::size_t slash = token.find_last_of('/');
        if (slash != std::string::npos && slash + 1 < token.size()) {
            token = token.substr(slash + 1);
        }
    }

    const std::string low2 = ToLowerAscii(token);
    for (const char* ext : { ".vpk", ".bsp", ".vmap_c", ".vphys_c" }) {
        const std::size_t ext_len = std::strlen(ext);
        if (low2.size() > ext_len && low2.compare(low2.size() - ext_len, ext_len, ext) == 0) {
            token.resize(token.size() - ext_len);
            break;
        }
    }

    token = TrimAscii(token);
    if (!IsLikelyMapToken(token)) {
        return {};
    }
    return token;
}

static std::string ReadRemoteCString(Memory& mem, uintptr_t address) {
    if (address < 0x10000ull || address > 0x7FFFFFFFFFFFull) {
        return {};
    }
    const std::array<char, 128> raw = mem.Read<std::array<char, 128>>(address);
    std::size_t len = 0;
    while (len < raw.size() && raw[len] != '\0') {
        const unsigned char c = static_cast<unsigned char>(raw[len]);
        if (c < 0x20 || c > 0x7E) {
            return {};
        }
        ++len;
    }
    if (len == 0 || len >= raw.size()) {
        return {};
    }
    return std::string(raw.data(), len);
}

static std::string TryResolveMapNameFromGlobalVars(Memory& mem, uintptr_t client) {
    const uintptr_t global_vars = mem.Read<uintptr_t>(client + offsets::dwGlobalVars);
    if (!global_vars) {
        return {};
    }

    static constexpr std::array<std::ptrdiff_t, 11> k_candidate_offsets = {
        0x178, 0x180, 0x188, 0x190, 0x198, 0x1A0, 0x1A8, 0x1B0, 0x248, 0x250, 0x258
    };

    auto try_ptr = [&](std::ptrdiff_t off) -> std::string {
        const uintptr_t p = mem.Read<uintptr_t>(global_vars + off);
        const std::string raw = ReadRemoteCString(mem, p);
        if (raw.empty()) {
            return {};
        }
        return NormalizeMapToken(raw);
    };

    for (const std::ptrdiff_t off : k_candidate_offsets) {
        if (std::string s = try_ptr(off); !s.empty()) {
            return s;
        }
    }

    for (std::ptrdiff_t off = 0x80; off <= 0x320; off += 8) {
        if (std::string s = try_ptr(off); !s.empty()) {
            return s;
        }
    }
    return {};
}

static std::string TryResolveMapNameFromWindowTitle(DWORD cs2_pid) {
    const HWND hwnd = FindTopLevelWindowForPid(cs2_pid);
    if (!hwnd) {
        return {};
    }

    char title[256]{};
    const int n = GetWindowTextA(hwnd, title, static_cast<int>(std::size(title)));
    if (n <= 0) {
        return {};
    }

    const std::string raw = title;
    if (raw.empty()) {
        return {};
    }

    const std::string normalized = raw;
    const std::string delimiters = " |-:";
    std::size_t start = 0;
    while (start < normalized.size()) {
        while (start < normalized.size() && delimiters.find(normalized[start]) != std::string::npos) {
            ++start;
        }
        std::size_t end = start;
        while (end < normalized.size() && delimiters.find(normalized[end]) == std::string::npos) {
            ++end;
        }
        if (end > start) {
            if (std::string s = NormalizeMapToken(normalized.substr(start, end - start)); !s.empty()) {
                return s;
            }
        }
        start = end + 1;
    }
    return {};
}

static std::string ResolveCurrentMapName(Memory& mem, uintptr_t client, DWORD cs2_pid) {
    if (std::string map = TryResolveMapNameFromGlobalVars(mem, client); !map.empty()) {
        return map;
    }
    if (std::string map = TryResolveMapNameFromWindowTitle(cs2_pid); !map.empty()) {
        return map;
    }
    return "unknown";
}

static bool IsInGameForVischeck(Memory& mem, uintptr_t client) {
    if (!client || !mem.IsValid()) {
        return false;
    }

    const uintptr_t local_controller = mem.Read<uintptr_t>(client + offsets::dwLocalPlayerController);
    const uintptr_t local_pawn = mem.Read<uintptr_t>(client + offsets::dwLocalPlayerPawn);
    if (!local_controller || !local_pawn) {
        return false;
    }

    std::string map_token = TryResolveMapNameFromGlobalVars(mem, client);
    if (map_token.empty()) {
        map_token = TryResolveMapNameFromWindowTitle(mem.process_id);
    }
    if (map_token.empty()) {
        return false;
    }

    const std::string map_low = ToLowerAscii(map_token);
    if (map_low == "unknown"
        || map_low.find("lobby") != std::string::npos
        || map_low.find("mainmenu") != std::string::npos
        || map_low.find("front_end") != std::string::npos) {
        return false;
    }

    return true;
}

static void UpdateOverlayInputMode(bool menuOpen, DWORD cs2_pid) {
    static bool s_last_menu_open = false;
    static DWORD s_last_pid = 0;
    if (menuOpen == s_last_menu_open && cs2_pid == s_last_pid) {
        return;
    }
    s_last_menu_open = menuOpen;
    s_last_pid = cs2_pid;
    if (!g_hwndOverlay) {
        return;
    }

    LONG_PTR exStyle = GetWindowLongPtr(g_hwndOverlay, GWL_EXSTYLE);
    if (menuOpen) {
        exStyle &= ~WS_EX_TRANSPARENT;
        exStyle &= ~WS_EX_NOACTIVATE;
    } else {
        exStyle |= WS_EX_TRANSPARENT;
        exStyle |= WS_EX_NOACTIVATE;
    }
    SetWindowLongPtr(g_hwndOverlay, GWL_EXSTYLE, exStyle);

    UINT pos_flags = SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED;
    if (!menuOpen) {
        pos_flags |= SWP_NOACTIVATE;
    }
    SetWindowPos(g_hwndOverlay, HWND_TOPMOST, 0, 0, 0, 0, pos_flags);

    if (menuOpen) {
        SetForegroundWindow(g_hwndOverlay);
        SetFocus(g_hwndOverlay);
    } else {
        if (HWND cs2_hwnd = FindTopLevelWindowForPid(cs2_pid)) {
            SetForegroundWindow(cs2_hwnd);
            SetFocus(cs2_hwnd);
        }
    }
}

static void ApplyCaptureProtection(bool enabled) {
    if (!g_hwndOverlay) {
        return;
    }
    if (enabled) {
        SetWindowDisplayAffinity(g_hwndOverlay, WDA_EXCLUDEFROMCAPTURE);
    } else {
        SetWindowDisplayAffinity(g_hwndOverlay, WDA_NONE);
    }
}

static void ApplyMenuBackgroundBlur(bool menu_open) {
    (void)menu_open;
    // Keep DWM frame extension behavior untouched. Disabling blur/composition on
    // some systems can make the entire layered overlay render as opaque black.
}

static void PrintRuntimeDebug(Memory& mem, uintptr_t client) {
    static ULONGLONG last_tick = 0;
    const ULONGLONG now = GetTickCount64();
    if (now - last_tick < 2000) {
        return;
    }
    last_tick = now;

    const uintptr_t entity_list = mem.Read<uintptr_t>(client + offsets::dwEntityList);
    const uintptr_t local_pawn = mem.Read<uintptr_t>(client + offsets::dwLocalPlayerPawn);
    struct ProbeRes { int ctrls; int pawns; int alive; std::ptrdiff_t entry; std::ptrdiff_t stride; };
    ProbeRes best = { 0, 0, 0, offsets::entity_list_entry, offsets::entity_list_controller_stride };
    const std::ptrdiff_t entry_opts[] = { offsets::entity_list_entry, 0x10, 0x8 };
    const std::ptrdiff_t stride_opts[] = { offsets::entity_list_controller_stride, 0x78, 0x70 };

    if (entity_list) {
        for (std::ptrdiff_t entry_off : entry_opts) {
            for (std::ptrdiff_t stride : stride_opts) {
                ProbeRes cur = { 0, 0, 0, entry_off, stride };
                for (int i = 1; i <= 64; i++) {
                    const uintptr_t bucket_offset = static_cast<uintptr_t>(i >> 9) * sizeof(uintptr_t);
                    const uintptr_t list_entry = mem.Read<uintptr_t>(entity_list + static_cast<uintptr_t>(entry_off) + bucket_offset);
                    if (!list_entry) continue;
                    const uintptr_t ctrl_slot_offset = static_cast<uintptr_t>(i & 0x1FF) * static_cast<uintptr_t>(stride);
                    const uintptr_t controller = mem.Read<uintptr_t>(list_entry + ctrl_slot_offset);
                    if (!controller) continue;
                    cur.ctrls++;

                    const uint32_t pawn_handle = mem.Read<uint32_t>(controller + schemas::CCSPlayerController::m_hPlayerPawn);
                    if (!pawn_handle) continue;
                    const uint32_t index = pawn_handle & 0x7FFF;
                    if (!index) continue;
                    const uintptr_t pawn_bucket_offset = static_cast<uintptr_t>(index >> 9) * sizeof(uintptr_t);
                    const uintptr_t pawn_entry = mem.Read<uintptr_t>(entity_list + static_cast<uintptr_t>(entry_off) + pawn_bucket_offset);
                    if (!pawn_entry) continue;
                    const uintptr_t pawn_slot_offset = static_cast<uintptr_t>(index & 0x1FF) * static_cast<uintptr_t>(stride);
                    const uintptr_t pawn = mem.Read<uintptr_t>(pawn_entry + pawn_slot_offset);
                    if (!pawn || pawn == local_pawn) continue;
                    cur.pawns++;

                    const int hp = mem.Read<int>(pawn + schemas::C_BaseEntity::m_iHealth);
                    if (hp > 0 && hp <= 100) {
                        cur.alive++;
                    }
                }
                if (cur.pawns > best.pawns || (cur.pawns == best.pawns && cur.alive > best.alive)) {
                    best = cur;
                }
            }
        }
    }

    char buf[256];
    std::snprintf(
        buf,
        sizeof(buf),
        "dbg client=%p entity=%p local=%p ctrls=%d pawns=%d alive=%d stride=0x%llX",
        (void*)client,
        (void*)entity_list,
        (void*)local_pawn,
        best.ctrls,
        best.pawns,
        best.alive,
        (unsigned long long)best.stride
    );
    logger::info(buf);

    char buf2[160];
    std::snprintf(
        buf2,
        sizeof(buf2),
        "dbg probe entry=0x%llX stride=0x%llX (best)",
        (unsigned long long)best.entry,
        (unsigned long long)best.stride
    );
    logger::info(buf2);
}

static bool IsCs2Foreground(DWORD cs2_pid) {
    const HWND fg = GetForegroundWindow();
    if (!fg) {
        return false;
    }
    DWORD fg_pid = 0;
    GetWindowThreadProcessId(fg, &fg_pid);
    return fg_pid == cs2_pid;
}

static bool IsGameOrOverlayForeground(DWORD cs2_pid, HWND overlay, bool menu_open) {
    if (IsCs2Foreground(cs2_pid)) {
        return true;
    }
    if (menu_open && overlay) {
        return GetForegroundWindow() == overlay;
    }
    return false;
}

static bool IsVirtualKeyDown(int vk) {
    if (vk <= 0 || vk > 0xFE) {
        return false;
    }
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

static bool IsMouseVirtualKey(int vk) {
    return vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON || vk == VK_XBUTTON1 || vk == VK_XBUTTON2;
}

static bool IsMenuToggleBlockedByUiInteraction(int menu_vk, bool menu_open) {
    if (!menu_open || !IsMouseVirtualKey(menu_vk)) {
        return false;
    }

    POINT cursor{};
    if (!GetCursorPos(&cursor)) {
        return false;
    }

    return ui::hit_test_active_ui(static_cast<float>(cursor.x), static_cast<float>(cursor.y));
}

static std::string BoolWord(bool v) {
    return v ? "yes" : "no";
}

static void SleepUntilFrameDeadline(std::chrono::steady_clock::time_point deadline) {
    while (true) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            break;
        }

        const auto remaining = deadline - now;
        if (remaining > std::chrono::milliseconds(2)) {
            std::this_thread::sleep_for(remaining - std::chrono::milliseconds(1));
            continue;
        }
        if (remaining > std::chrono::microseconds(400)) {
            std::this_thread::sleep_for(std::chrono::microseconds(200));
            continue;
        }
        std::this_thread::yield();
    }
}

