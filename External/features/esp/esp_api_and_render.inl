namespace {
    const runtime::threading::EntitySnapshot* g_threaded_entity_snapshot = nullptr;
    const runtime::threading::EspFrameCache* g_threaded_esp_frame = nullptr;
}

void ESP::WarmupAssets() {
    if (g_flag_font_normal && g_flag_font_small && g_esp_font && g_watermark_font) {
        return;
    }

    if (!g_flag_font_normal) {
        g_flag_font_normal = LoadFirstExistingFont({
            "C:\\Windows\\Fonts\\tahomabd.ttf",
            "C:\\Windows\\Fonts\\tahoma.ttf"
        }, 12.0f);
    }
    if (!g_flag_font_small) {
        g_flag_font_small = LoadFirstExistingFont({
            "C:\\Windows\\Fonts\\tahomabd.ttf",
            "C:\\Windows\\Fonts\\tahoma.ttf"
        }, 10.0f);
    }
    if (!g_esp_font) {
        g_esp_font = g_flag_font_normal ? g_flag_font_normal : g_flag_font_small;
    }
    if (!g_watermark_font) {
        g_watermark_font = LoadFirstExistingFont({
            "C:\\Windows\\Fonts\\tahomabd.ttf",
            "C:\\Windows\\Fonts\\tahoma.ttf"
        }, 16.0f);
    }
}

const char* ESP::EnsureMapCollisionParserCache(std::uint32_t cs2_pid) {
    if (!g_map_collision_parser_attempted) {
        g_map_collision_parser_attempted = true;
        g_map_collision_parser_status = BuildEmbeddedMapCollisionParserCache(cs2_pid);
    }
    return g_map_collision_parser_status.c_str();
}

void ESP::PreloadStartupAssets(std::uint32_t cs2_pid) {
    WarmupAssets();
    const int original_mode = (std::clamp)(g_Config.ui.weapon_icon_source, 0, 1);

    g_Config.ui.weapon_icon_source = 0;
    EnsureWeaponIconsLoaded(cs2_pid);

    g_Config.ui.weapon_icon_source = 1;
    EnsureWeaponIconsLoaded(cs2_pid);

    g_Config.ui.weapon_icon_source = original_mode;
    EnsureWeaponIconsLoaded(cs2_pid);
}

std::size_t ESP::ParsedWeaponIconCount() {
    return g_weapon_icon_count;
}

const char* ESP::WeaponIconSourceTag() {
    return g_weapon_icon_source_tag.c_str();
}

std::size_t ESP::ParsedWeaponIconCountForMode(int mode) {
    const int m = (std::clamp)(mode, 0, 1);
    return g_weapon_icon_count_by_mode[static_cast<std::size_t>(m)];
}

const char* ESP::WeaponIconSourceTagForMode(int mode) {
    const int m = (std::clamp)(mode, 0, 1);
    return g_weapon_icon_source_tag_by_mode[static_cast<std::size_t>(m)].c_str();
}

const char* ESP::WeaponIconDebugInfo() {
    return g_weapon_icon_debug_info.c_str();
}

const char* ESP::WeaponIconDebugInfoForMode(int mode) {
    const int m = (std::clamp)(mode, 0, 1);
    return g_weapon_icon_debug_info_by_mode[static_cast<std::size_t>(m)].c_str();
}

ID3D11ShaderResourceView* ESP::GetWeaponIconTexture(std::uint16_t weapon_id, int* out_width, int* out_height) {
    EnsureWeaponIconsLoaded(0);
    const WeaponIconTexture* tex = GetWeaponTextureById(weapon_id);
    if (!tex || !tex->srv) {
        if (out_width) *out_width = 0;
        if (out_height) *out_height = 0;
        return nullptr;
    }
    if (out_width) *out_width = tex->width;
    if (out_height) *out_height = tex->height;
    return tex->srv.Get();
}

const char* ESP::VisCheckDebugInfo() {
    RefreshVisCheckDebugLine();
    return g_vischeck_debug_line.c_str();
}

std::size_t ESP::ParsedAgentModelCount() { return 0; }
std::size_t ESP::ParsedChamsTriangleCount() { return 0; }
bool ESP::IsEncryptedChamsMeshLoaded() { return false; }
const char* ESP::ChamsMeshSourceTag() { return "disabled"; }

void ESP::SetThreadedEntitySnapshot(const runtime::threading::EntitySnapshot* snapshot) {
    g_threaded_entity_snapshot = snapshot;
}

void ESP::SetThreadedEspFrame(const runtime::threading::EspFrameCache* frame) {
    g_threaded_esp_frame = frame;
}

void ESP::CollectEntitySnapshot(Memory& mem, uintptr_t client, runtime::threading::EntitySnapshot& out, bool collect_player_bones, bool map_vis_check_enabled) {
    struct EntityLayoutCache {
        DWORD process_id{ 0 };
        uintptr_t entity_list{ 0 };
        uintptr_t local_pawn{ 0 };
        ULONGLONG last_refresh_tick{ 0 };
        EntityLayout layout{ offsets::entity_list_entry, offsets::entity_list_controller_stride };
    };

    static thread_local EntityLayoutCache s_layout_cache{};
    static thread_local ULONGLONG s_last_map_poll_tick = 0;
    static thread_local std::string s_cached_map_name{};
    static thread_local DWORD s_last_map_preload_pid = 0;
    static thread_local bool s_last_map_vis_enabled = false;

    out.clear_reuse();
    out.process_id = mem.process_id;
    out.in_game = client != 0;
    if (!client) {
        return;
    }

    const uintptr_t entity_list = mem.Read<uintptr_t>(client + offsets::dwEntityList);
    const uintptr_t local_pawn = mem.Read<uintptr_t>(client + offsets::dwLocalPlayerPawn);
    const uintptr_t local_controller = mem.Read<uintptr_t>(client + offsets::dwLocalPlayerController);
    if (!entity_list || !local_pawn) {
        return;
    }

    out.local_pawn = local_pawn;
    out.local_controller = local_controller;
    const auto add_offset = [](uintptr_t base, std::ptrdiff_t off) -> uintptr_t {
        return base + static_cast<uintptr_t>(off);
    };

    const Vector3 local_origin = mem.Read<Vector3>(add_offset(local_pawn, schemas::C_BaseEntity::m_vOldOrigin));
    const Vector3 view_angles = mem.Read<Vector3>(add_offset(client, offsets::dwViewAngles));
    runtime::threading::BeginVisibilityCacheFrame(
        static_cast<std::uint64_t>(GetTickCount64()),
        mem.process_id,
        local_origin,
        view_angles);

    out.local_team = mem.Read<int>(add_offset(local_pawn, schemas::C_BaseEntity::m_iTeamNum));
    out.local_origin = runtime::threading::Vec3f{ local_origin.x, local_origin.y, local_origin.z };
    const Vector3 local_eye = ReadPawnEyePosition(mem, local_pawn);
    out.local_eye = runtime::threading::Vec3f{ local_eye.x, local_eye.y, local_eye.z };
    out.view_matrix = mem.Read<view_matrix_t>(add_offset(client, offsets::dwViewMatrix));
    const uintptr_t global_vars = mem.Read<uintptr_t>(client + offsets::dwGlobalVars);
    out.current_time = global_vars ? mem.Read<float>(global_vars + 0x30) : 0.0f;

    const ULONGLONG now = GetTickCount64();

    if (map_vis_check_enabled) {
        if (s_last_map_preload_pid != mem.process_id || !s_last_map_vis_enabled) {
            MapVisibility::PreloadAllMapsOnStartup(&mem, client);
            s_last_map_preload_pid = mem.process_id;
        }
    }
    s_last_map_vis_enabled = map_vis_check_enabled;

    if (s_layout_cache.process_id != mem.process_id
        || s_layout_cache.entity_list != entity_list
        || s_layout_cache.local_pawn != local_pawn
        || (now - s_layout_cache.last_refresh_tick) > 1000ULL) {
        s_layout_cache.layout = SelectBestLayout(mem, entity_list, local_pawn);
        s_layout_cache.process_id = mem.process_id;
        s_layout_cache.entity_list = entity_list;
        s_layout_cache.local_pawn = local_pawn;
        s_layout_cache.last_refresh_tick = now;
    }
    const EntityLayout layout = s_layout_cache.layout;

    if ((now - s_last_map_poll_tick) >= 250ULL) {
        s_last_map_poll_tick = now;
        const MapVisibility::DebugInfo vis_info = MapVisibility::GetDebugInfo(&mem, client, map_vis_check_enabled);
        s_cached_map_name = vis_info.active_map;
    }
    out.map_name = s_cached_map_name;

    const std::uint32_t local_pawn_handle = local_controller
        ? mem.Read<std::uint32_t>(local_controller + schemas::CCSPlayerController::m_hPlayerPawn)
        : 0u;
    const std::uint32_t local_pawn_index = local_pawn_handle ? (local_pawn_handle & 0x7FFFu) : 0u;
    const std::array<EntityLayout, 6> scan_layouts = {
        EntityLayout{ offsets::entity_list_entry, offsets::entity_list_controller_stride },
        EntityLayout{ layout.entry_off, layout.stride },
        EntityLayout{ 0x10, 0x78 },
        EntityLayout{ 0x10, 0x70 },
        EntityLayout{ 0x8, 0x78 },
        EntityLayout{ 0x8, 0x70 }
    };

    const auto resolve_handle_robust = [&](std::uint32_t handle) -> uintptr_t {
        if (!handle) {
            return 0;
        }
        for (const auto& l : scan_layouts) {
            const uintptr_t ent = ResolveEntityFromHandle(mem, entity_list, l.entry_off, l.stride, handle);
            if (ent) {
                return ent;
            }
        }
        return 0;
    };

    const auto get_controller_by_slot = [&](int slot) -> uintptr_t {
        for (const auto& l : scan_layouts) {
            const uintptr_t c = GetEntityByIndex(mem, entity_list, l.entry_off, l.stride, slot);
            if (c) {
                return c;
            }
        }
        return 0;
    };

    std::uint32_t local_controller_index = 0u;
    for (int i = 1; i <= 64; ++i) {
        if (get_controller_by_slot(i) == local_controller) {
            local_controller_index = static_cast<std::uint32_t>(i);
            break;
        }
    }

    out.players.reserve(64);
    for (int i = 1; i <= 64; ++i) {
        const uintptr_t controller = GetEntityByIndex(mem, entity_list, layout.entry_off, layout.stride, i);
        if (!controller) continue;

        const std::uint32_t pawn_handle = mem.Read<std::uint32_t>(controller + schemas::CCSPlayerController::m_hPlayerPawn);
        if (!pawn_handle) continue;
        const std::uint32_t pawn_index = pawn_handle & 0x7FFFu;
        const uintptr_t pawn = GetEntityByIndex(mem, entity_list, layout.entry_off, layout.stride, static_cast<int>(pawn_index));
        if (!pawn || pawn == local_pawn || controller == local_controller
            || (local_pawn_handle != 0u && pawn_handle == local_pawn_handle)
            || (local_pawn_index != 0u && pawn_index == local_pawn_index)) {
            continue;
        }

        const int health = mem.Read<int>(pawn + schemas::C_BaseEntity::m_iHealth);
        runtime::threading::EntityPlayerState entry{};
        entry.slot = i;
        entry.controller_id = controller;
        entry.entity_id = pawn;
        entry.pawn_handle = pawn_handle;
        entry.pawn_index = pawn_index;
        entry.health = health;
        entry.team = mem.Read<int>(add_offset(pawn, schemas::C_BaseEntity::m_iTeamNum));
        const Vector3 origin = mem.Read<Vector3>(add_offset(pawn, schemas::C_BaseEntity::m_vOldOrigin));
        entry.origin = runtime::threading::Vec3f{ origin.x, origin.y, origin.z };
        entry.origin_valid = IsReasonableWorldPos(origin);
        entry.alive = (health > 0 && health <= 100);
        entry.visible = IsPawnVisibleCached(mem, client, entity_list, layout.entry_off, layout.stride, pawn, local_eye, map_vis_check_enabled);
        entry.scoped = mem.Read<bool>(add_offset(pawn, schemas::C_CSPlayerPawn::m_bIsScoped));
        entry.defusing = mem.Read<bool>(add_offset(pawn, schemas::C_CSPlayerPawn::m_bIsDefusing));
        entry.armor = (std::clamp)(mem.Read<int>(add_offset(pawn, schemas::C_CSPlayerPawn::m_ArmorValue)), 0, 200);
        {
            const int raw_ping = mem.Read<int>(add_offset(controller, schemas::CCSPlayerController::m_iPing));
            entry.ping = (raw_ping >= 0 && raw_ping <= 2000) ? raw_ping : -1;
        }
        entry.has_defuser = ReadHasDefuser(mem, pawn, controller);
        entry.has_helmet = ReadHasHelmet(mem, pawn, controller);
        {
            const int raw_money = ReadMoney(mem, controller);
            entry.money = (raw_money >= 0 && raw_money <= 100000) ? raw_money : -1;
        }
        {
            const float flash_end_time = mem.Read<float>(add_offset(pawn, schemas::C_CSPlayerPawnBase::m_flFlashBangTime));
            const float flash_duration = mem.Read<float>(add_offset(pawn, schemas::C_CSPlayerPawnBase::m_flFlashDuration));
            const float remaining = flash_end_time - out.current_time;
            entry.flashed =
                std::isfinite(out.current_time) && out.current_time > 0.0f
                && std::isfinite(flash_end_time)
                && std::isfinite(flash_duration)
                && flash_duration > 0.01f
                && remaining > 0.01f
                && remaining <= 12.0f;
        }
        entry.weapon_id = ReadWeaponId(mem, entity_list, layout.entry_off, layout.stride, pawn);
        entry.name = ReadPlayerName(mem, controller);

        const uintptr_t observer_services = mem.Read<uintptr_t>(add_offset(pawn, schemas::C_CSPlayerPawnBase::m_pObserverServices));
        if (observer_services && combat_utils::IsLikelyPointer(static_cast<std::uint64_t>(observer_services))) {
            const int observer_mode = mem.Read<int>(add_offset(observer_services, schemas::CPlayer_ObserverServices::m_iObserverMode));
            const std::uint32_t observer_target_handle = mem.Read<std::uint32_t>(add_offset(observer_services, schemas::CPlayer_ObserverServices::m_hObserverTarget));
            entry.observer_mode = observer_mode;
            entry.observer_target_handle = observer_target_handle;

            const bool spectating_mode = (observer_mode == 4 || observer_mode == 5 || observer_mode == 6);
            if (spectating_mode && observer_target_handle != 0u) {
                const std::uint32_t target_index = observer_target_handle & 0x7FFFu;
                bool watching_local = false;
                if (local_pawn_index != 0u && target_index == local_pawn_index) {
                    watching_local = true;
                }
                if (!watching_local && local_controller_index != 0u && target_index == local_controller_index) {
                    watching_local = true;
                }
                if (!watching_local) {
                    const uintptr_t target_entity = resolve_handle_robust(observer_target_handle);
                    watching_local = (target_entity == local_pawn || target_entity == local_controller);
                }
                entry.observing = watching_local;
                if (watching_local) {
                    entry.spectator_row = entry.name + " (" + ObserverModeToText(observer_mode) + ")";
                }
            }
        }

        if (collect_player_bones && entry.alive) {
            for (int bone_idx = 0; bone_idx < 32; ++bone_idx) {
                Vector3 bone_world{};
                if (ReadBone(mem, pawn, bone_idx, bone_world) && IsFiniteVector3(bone_world)) {
                    entry.bones[static_cast<std::size_t>(bone_idx)] = runtime::threading::Vec3f{ bone_world.x, bone_world.y, bone_world.z };
                    entry.bone_valid[static_cast<std::size_t>(bone_idx)] = 1u;
                }
            }
        }

        out.players.push_back(std::move(entry));
    }

    out.captured_at = std::chrono::steady_clock::now();
}

void ESP::BuildThreadedEspFrame(const runtime::threading::EntitySnapshot& in, runtime::threading::EspFrameCache& out) {
    out.clear_reuse();
    out.source_frame_id = in.frame_id;
    out.settings_revision = in.settings_revision;
    out.built_at = std::chrono::steady_clock::now();

    out.players.reserve((std::max)(out.players.capacity(), in.players.size()));
    for (const auto& p : in.players) {
        runtime::threading::EspCachedPlayer entry{};
        entry.slot = p.slot;
        entry.controller = p.controller_id;
        entry.pawn = p.entity_id;
        entry.pawn_handle = p.pawn_handle;
        entry.pawn_index = p.pawn_index;
        entry.observer_target_handle = p.observer_target_handle;
        entry.health = p.health;
        entry.team = p.team;
        entry.origin = Vector3{ p.origin.x, p.origin.y, p.origin.z };
        entry.origin_valid = p.origin_valid;
        entry.alive = p.alive;
        entry.observing = p.observing;
        entry.observer_mode = p.observer_mode;
        entry.skip_target = p.skip_target;
        entry.visible = p.visible;
        entry.scoped = p.scoped;
        entry.defusing = p.defusing;
        entry.flashed = p.flashed;
        entry.armor = p.armor;
        entry.ping = p.ping;
        entry.has_defuser = p.has_defuser;
        entry.has_helmet = p.has_helmet;
        entry.money = p.money;
        entry.weapon_id = p.weapon_id;
        entry.bones = p.bones;
        entry.bone_valid = p.bone_valid;
        entry.name = p.name;
        entry.spectator_row = p.spectator_row;
        out.players.push_back(std::move(entry));
    }
}

static float NormalizeFlashAlphaTo255(float alpha_value, float flash_max_alpha) {
    if (!std::isfinite(alpha_value) || alpha_value <= 0.0f) {
        return 0.0f;
    }

    if ((std::isfinite(flash_max_alpha) && flash_max_alpha > 1.0f) || alpha_value > 1.0f) {
        const float denom = (std::max)(1.0f, std::isfinite(flash_max_alpha) ? flash_max_alpha : 255.0f);
        return (std::clamp)(alpha_value / denom, 0.0f, 1.0f) * 255.0f;
    }

    return (std::clamp)(alpha_value, 0.0f, 1.0f) * 255.0f;
}

struct LocalFlashState {
    float ratio{ 0.0f };
    bool active{ false };
};

static std::uint8_t ComputeFlashEffectAlpha(float flash_ratio, int max_alpha) {
    const int clamped_max_alpha = (std::clamp)(max_alpha, 0, 255);
    const float ratio = (std::clamp)(flash_ratio, 0.0f, 1.0f);
    if (clamped_max_alpha <= 0 || ratio <= 0.001f) {
        return 0;
    }

    constexpr float k_dim_strength = 0.68f;
    return static_cast<std::uint8_t>((std::clamp)(
        static_cast<int>(ratio * static_cast<float>(clamped_max_alpha) * k_dim_strength),
        0,
        255));
}

static LocalFlashState ComputeLocalFlashState(Memory& mem, uintptr_t local_pawn, float current_time) {
    LocalFlashState out{};
    if (!local_pawn) {
        return out;
    }

    const float flash_end_time = mem.Read<float>(local_pawn + schemas::C_CSPlayerPawnBase::m_flFlashBangTime);
    const float flash_duration = mem.Read<float>(local_pawn + schemas::C_CSPlayerPawnBase::m_flFlashDuration);
    const float flash_overlay_alpha = mem.Read<float>(local_pawn + schemas::C_CSPlayerPawnBase::m_flFlashOverlayAlpha);
    const float flash_screenshot_alpha = mem.Read<float>(local_pawn + schemas::C_CSPlayerPawnBase::m_flFlashScreenshotAlpha);
    const float flash_max_alpha = mem.Read<float>(local_pawn + schemas::C_CSPlayerPawnBase::m_flFlashMaxAlpha);

    const float overlay_alpha_255 = NormalizeFlashAlphaTo255(flash_overlay_alpha, flash_max_alpha);
    const float screenshot_alpha_255 = NormalizeFlashAlphaTo255(flash_screenshot_alpha, flash_max_alpha);
    const float alpha_255 = (std::max)(overlay_alpha_255, screenshot_alpha_255);
    const bool duration_valid =
        std::isfinite(flash_duration)
        && flash_duration > 0.01f
        && flash_duration <= 12.0f;

    // Stability guard: avoid fullscreen dimming from stale/noisy netvars by requiring
    // a valid game-time anchored flash window. Alpha-only fallback can cause false positives.
    if (!std::isfinite(current_time) || current_time <= 0.0f || !duration_valid) {
        return out;
    }

    const float remaining = flash_end_time - current_time;
    if (!std::isfinite(flash_end_time) || remaining <= 0.01f || remaining > 12.0f) {
        return out;
    }

    const float peak = (std::clamp)(flash_duration, 0.10f, 12.0f);
    const float ratio_by_time = (std::clamp)(remaining / peak, 0.0f, 1.0f);
    const float ratio_by_alpha = (std::clamp)(alpha_255 / 255.0f, 0.0f, 1.0f);
    out.ratio = (std::max)(ratio_by_time, ratio_by_alpha);
    out.active = out.ratio > 0.02f;
    return out;
}

static void DrawLocalFlashBlackOverlay(int screen_width, int screen_height, float flash_ratio) {
    if (!g_Config.ui.flash_black_overlay || screen_width <= 0 || screen_height <= 0) {
        return;
    }

    const std::uint8_t alpha = ComputeFlashEffectAlpha(flash_ratio, g_Config.ui.flash_black_overlay_max_alpha);
    if (alpha == 0) {
        return;
    }

    draw::rect_filled(0.0f, 0.0f, static_cast<float>(screen_width), static_cast<float>(screen_height), draw::rgba(0, 0, 0, alpha));
}

static void DrawSniperCrosshair(Memory& mem, uintptr_t client, uintptr_t local_pawn, int screen_width, int screen_height) {
    if (!g_Config.ui.visuals_sniper_crosshair || !client || !local_pawn || screen_width <= 0 || screen_height <= 0) {
        return;
    }

    const int hp = mem.Read<int>(local_pawn + schemas::C_BaseEntity::m_iHealth);
    if (hp <= 0 || hp > 100) {
        return;
    }

    const std::uint16_t weapon_id = combat_utils::ReadLocalWeaponId(mem, client, local_pawn);
    if (combat_utils::WeaponGroupFromId(weapon_id) != 5) {
        return;
    }

    const bool scoped = mem.Read<bool>(local_pawn + schemas::C_CSPlayerPawn::m_bIsScoped);
    if (scoped) {
        return;
    }

    draw::rgba color = g_Config.ui.visuals_sniper_crosshair_color;
    if (color.a == 0) {
        color = draw::rgba(255, 255, 255, 255);
    }

    const float cx = static_cast<float>(screen_width) * 0.5f;
    const float cy = static_cast<float>(screen_height) * 0.5f;
    const float segment = (std::clamp)(static_cast<float>((std::min)(screen_width, screen_height)) * 0.008f, 5.0f, 12.0f);
    const float gap = (std::clamp)(segment * 0.45f, 2.0f, 6.0f);
    const float thickness = 1.6f;

    draw::line(cx - gap - segment, cy, cx - gap, cy, color, thickness);
    draw::line(cx + gap, cy, cx + gap + segment, cy, color, thickness);
    draw::line(cx, cy - gap - segment, cx, cy - gap, color, thickness);
    draw::line(cx, cy + gap, cx, cy + gap + segment, color, thickness);
}

struct PlayerInfoFlagSnapshot {
    bool scoped{ false };
    bool defusing{ false };
    bool flashed{ false };
    int armor{ 0 };
    int ping{ -1 };
    bool has_defuser{ false };
    bool has_helmet{ false };
    int money{ -1 };
};

struct GrenadeRadiusEntry {
    Vector3 origin{};
    std::uint16_t item_id{ 0 };
};

static void DrawPlayerDistanceLabel(float x, float y, float w, float h, float distance_m) {
    if (!std::isfinite(distance_m) || distance_m < 0.0f) {
        return;
    }

    char text[32]{};
    std::snprintf(text, sizeof(text), "%.0fm", distance_m);
    draw::text<draw::tstyles::outlined>(
        x + w + 4.0f,
        y + h - 12.0f,
        text,
        draw::rgba(230, 230, 230, 255));
}

static void DrawPlayerInfoFlagsColumn(float x, float y, float w, int flags_mask, const PlayerInfoFlagSnapshot& flags) {
    constexpr float k_line_height = 11.0f;
    float cursor_y = y;
    const float text_x = x + w + 4.0f;

    const auto draw_line = [&](const char* text, draw::rgba color) {
        if (!text || text[0] == '\0') {
            return;
        }
        draw::text<draw::tstyles::outlined>(text_x, cursor_y, text, color);
        cursor_y += k_line_height;
    };

    if ((flags_mask & (1 << 0)) != 0 && flags.scoped) {
        draw_line("scoped", draw::rgba(145, 200, 255, 255));
    }
    if ((flags_mask & (1 << 1)) != 0 && flags.defusing) {
        draw_line("defusing", draw::rgba(170, 255, 170, 255));
    }
    if ((flags_mask & (1 << 2)) != 0 && flags.flashed) {
        draw_line("flashed", draw::rgba(255, 225, 120, 255));
    }
    if ((flags_mask & (1 << 3)) != 0 && flags.armor > 0) {
        char text[32]{};
        std::snprintf(text, sizeof(text), "armor: %d", flags.armor);
        draw_line(text, draw::rgba(190, 190, 255, 255));
    }
    if ((flags_mask & (1 << 4)) != 0 && flags.ping >= 0) {
        char text[32]{};
        std::snprintf(text, sizeof(text), "ping: %d", flags.ping);
        draw_line(text, draw::rgba(210, 210, 210, 255));
    }
    if ((flags_mask & (1 << 5)) != 0 && flags.has_defuser) {
        draw_line("kit", draw::rgba(150, 255, 190, 255));
    }
    if ((flags_mask & (1 << 6)) != 0 && flags.has_helmet) {
        draw_line("helmet", draw::rgba(180, 220, 255, 255));
    }
    if ((flags_mask & (1 << 7)) != 0 && flags.money >= 0) {
        char text[32]{};
        std::snprintf(text, sizeof(text), "$%d", flags.money);
        draw_line(text, draw::rgba(170, 255, 170, 255));
    }
}

static bool IsSupportedRadiusGrenade(std::uint16_t item_id) {
    return item_id == 43u || item_id == 45u;
}

static void CollectActiveGrenadeRadiusEntries(
    Memory& mem,
    uintptr_t entity_list,
    const EntityLayout& layout,
    std::vector<GrenadeRadiusEntry>& out
) {
    struct GrenadeRadiusCache {
        DWORD process_id{ 0 };
        uintptr_t entity_list{ 0 };
        ULONGLONG last_scan_tick{ 0 };
        std::vector<GrenadeRadiusEntry> entries{};
    };

    static thread_local GrenadeRadiusCache s_cache{};
    const ULONGLONG now = GetTickCount64();
    const bool should_refresh =
        s_cache.process_id != mem.process_id
        || s_cache.entity_list != entity_list
        || (now - s_cache.last_scan_tick) >= 120ULL;

    if (should_refresh) {
        s_cache.entries.clear();
        s_cache.entries.reserve(32);
        for (int i = 65; i < 2048; ++i) {
            const uintptr_t ent = GetEntityByIndex(mem, entity_list, layout.entry_off, layout.stride, i);
            if (!ent || !combat_utils::IsLikelyPointer(static_cast<std::uint64_t>(ent))) {
                continue;
            }

            const std::uint16_t item_id = combat_utils::ReadItemIdFromWeaponEntity(mem, ent);
            if (!IsSupportedRadiusGrenade(item_id)) {
                continue;
            }

            Vector3 origin = mem.Read<Vector3>(ent + schemas::C_BaseEntity::m_vOldOrigin);
            bool active = false;

            if (item_id == 45u) {
                const bool did_smoke_effect = mem.Read<bool>(ent + schemas::C_SmokeGrenadeProjectile::m_bDidSmokeEffect);
                const bool smoke_spawned = mem.Read<bool>(ent + schemas::C_SmokeGrenadeProjectile::m_bSmokeEffectSpawned);
                const int smoke_tick = mem.Read<int>(ent + schemas::C_SmokeGrenadeProjectile::m_nSmokeEffectTickBegin);
                const Vector3 detonation_pos = mem.Read<Vector3>(ent + schemas::C_SmokeGrenadeProjectile::m_vSmokeDetonationPos);
                if (IsReasonableWorldPos(detonation_pos)) {
                    origin = detonation_pos;
                }
                active = did_smoke_effect || smoke_spawned || smoke_tick > 0;
            } else if (item_id == 43u) {
                const int explode_tick = mem.Read<int>(ent + schemas::C_BaseCSGrenadeProjectile::m_nExplodeEffectTickBegin);
                active = explode_tick <= 0;
            }

            if (!active || !IsReasonableWorldPos(origin)) {
                continue;
            }

            s_cache.entries.push_back(GrenadeRadiusEntry{ origin, item_id });
        }

        s_cache.process_id = mem.process_id;
        s_cache.entity_list = entity_list;
        s_cache.last_scan_tick = now;
    }

    out = s_cache.entries;
}

void ESP::Render(Memory& mem, uintptr_t client, int screen_width, int screen_height) {
    const auto& cfg = settings::g_esp.m_player;
    constexpr int k_player_name_flag = (1 << 8);
    constexpr int k_player_info_flags_mask = (1 << 8) - 1;
    constexpr float k_world_to_meter = 0.01905f;
    const bool show_name = (cfg.m_info_flags.flags & k_player_name_flag) != 0;
    const bool show_spectator_widget = settings::g_misc.spectator_list;
    const bool show_radar_widget = settings::g_misc.radar;
    const bool show_watermark_widget = settings::g_misc.watermark;
    const bool show_bomb_widget = settings::g_misc.bomb;
    const bool show_spotify_widget = g_Config.ui.spotify_enabled;
    const bool show_sniper_crosshair = g_Config.ui.visuals_sniper_crosshair;
    const bool flash_black_overlay_feature_enabled = g_Config.ui.flash_black_overlay;
    const bool show_distance = cfg.distance;
    const bool show_info_flags = cfg.m_info_flags.enabled && ((cfg.m_info_flags.flags & k_player_info_flags_mask) != 0);
    const int enabled_info_flags_mask = cfg.m_info_flags.flags & k_player_info_flags_mask;
    const bool player_overlay_enabled =
        cfg.enabled
        || cfg.m_weapon.enabled
        || cfg.m_weapon.show_icon
        || show_name
        || show_distance
        || show_info_flags;
    const bool has_weapon_overlay = cfg.m_weapon.enabled || cfg.m_weapon.show_icon;
    const bool show_smoke_radius = settings::g_esp.smoke_radius;

    if (!player_overlay_enabled
        && !flash_black_overlay_feature_enabled
        && !show_spectator_widget
        && !show_radar_widget
        && !show_watermark_widget
        && !show_bomb_widget
        && !show_spotify_widget
        && !show_sniper_crosshair
        && !show_smoke_radius) {
        return;
    }

    DrawWatermarkWidget(screen_width, screen_height);
    DrawSpotifyWidget(screen_width, screen_height);

    if (has_weapon_overlay) {
        EnsureWeaponIconsLoaded(mem.process_id);
    }

    const uintptr_t entity_list = mem.Read<uintptr_t>(client + offsets::dwEntityList);
    const uintptr_t local_pawn = mem.Read<uintptr_t>(client + offsets::dwLocalPlayerPawn);
    const uintptr_t local_controller = mem.Read<uintptr_t>(client + offsets::dwLocalPlayerController);
    if (!entity_list || !local_pawn) {
        return;
    }

    if (show_sniper_crosshair) {
        DrawSniperCrosshair(mem, client, local_pawn, screen_width, screen_height);
    }

    const std::uint32_t local_pawn_handle = local_controller
        ? mem.Read<std::uint32_t>(local_controller + schemas::CCSPlayerController::m_hPlayerPawn)
        : 0u;
    const std::uint32_t local_pawn_index = local_pawn_handle ? (local_pawn_handle & 0x7FFFu) : 0u;

    const int local_team = mem.Read<int>(local_pawn + schemas::C_BaseEntity::m_iTeamNum);
    const Vector3 local_eye = ReadPawnEyePosition(mem, local_pawn);
    const Vector3 local_origin = mem.Read<Vector3>(local_pawn + schemas::C_BaseEntity::m_vOldOrigin);
    const Vector3 view_angles = mem.Read<Vector3>(client + offsets::dwViewAngles);

    const uintptr_t global_vars = mem.Read<uintptr_t>(client + offsets::dwGlobalVars);
    const float current_time = global_vars ? mem.Read<float>(global_vars + 0x30) : 0.0f;

    const LocalFlashState flash_state = ComputeLocalFlashState(mem, local_pawn, current_time);
    if (flash_black_overlay_feature_enabled && flash_state.active) {
        DrawLocalFlashBlackOverlay(screen_width, screen_height, flash_state.ratio);
    }

    struct RenderLayoutCache {
        DWORD process_id{ 0 };
        uintptr_t entity_list{ 0 };
        uintptr_t local_pawn{ 0 };
        ULONGLONG last_refresh_tick{ 0 };
        EntityLayout layout{ offsets::entity_list_entry, offsets::entity_list_controller_stride };
    };
    static RenderLayoutCache s_render_layout_cache{};
    const ULONGLONG now = GetTickCount64();
    if (s_render_layout_cache.process_id != mem.process_id
        || s_render_layout_cache.entity_list != entity_list
        || s_render_layout_cache.local_pawn != local_pawn
        || (now - s_render_layout_cache.last_refresh_tick) > 1000ULL) {
        s_render_layout_cache.layout = SelectBestLayout(mem, entity_list, local_pawn);
        s_render_layout_cache.process_id = mem.process_id;
        s_render_layout_cache.entity_list = entity_list;
        s_render_layout_cache.local_pawn = local_pawn;
        s_render_layout_cache.last_refresh_tick = now;
    }
    const EntityLayout layout = s_render_layout_cache.layout;
    const view_matrix_t view_matrix = mem.Read<view_matrix_t>(client + offsets::dwViewMatrix);
    static thread_local std::vector<Vector3> radar_enemy_origins{};
    radar_enemy_origins.clear();
    if (show_radar_widget) {
        radar_enemy_origins.reserve(32);
    }

    if (player_overlay_enabled || show_radar_widget) {
        const bool use_threaded_players = g_threaded_esp_frame != nullptr;
        if (use_threaded_players) {
            for (const auto& player : g_threaded_esp_frame->players) {
                if (!player.alive || player.health <= 0 || player.health > 100) {
                    continue;
                }
                if (settings::g_esp.team_check && player.team == local_team) {
                    continue;
                }

                const Vector3 pawn_origin = player.origin;
                if (show_radar_widget && player.origin_valid && IsReasonableWorldPos(pawn_origin)) {
                    radar_enemy_origins.push_back(pawn_origin);
                }

                if (!player_overlay_enabled) {
                    continue;
                }

                const bool is_visible = player.visible;
                if (cfg.visible_only && !is_visible) {
                    continue;
                }

                float x = 0.0f;
                float y = 0.0f;
                float w = 0.0f;
                float h = 0.0f;
                bool have_bounds = ComputePlayerScreenBoundsFromCachedBones(
                    player,
                    view_matrix,
                    screen_width,
                    screen_height,
                    x,
                    y,
                    w,
                    h,
                    nullptr);
                if (!have_bounds && player.pawn != 0) {
                    have_bounds = ComputePlayerScreenBounds(
                        mem,
                        player.pawn,
                        view_matrix,
                        screen_width,
                        screen_height,
                        x,
                        y,
                        w,
                        h,
                        nullptr);
                }
                if (!have_bounds) {
                    continue;
                }

                if (cfg.m_box.enabled) {
                    DrawPlayerBox(cfg.m_box, x, y, w, h, is_visible);
                }

                if (cfg.m_health_bar.enabled) {
                    const float hp_norm = (std::clamp)(static_cast<float>(player.health) / 100.0f, 0.0f, 1.0f);
                    const float bar_h = h * hp_norm;
                    const float bar_w = 3.0f;
                    const float bar_x = x - (6.0f + bar_w);
                    const float bar_y = y + (h - bar_h);
                    draw::rect_filled(bar_x, y, bar_w, h, draw::rgba(0, 0, 0, 160));
                    draw::rect_filled(bar_x, bar_y, bar_w, bar_h, draw::rgba(0, 220, 0, 255));
                }

                if (cfg.m_skeleton.enabled) {
                    const draw::rgba skel_col = is_visible ? cfg.m_skeleton.visible_color : cfg.m_skeleton.occluded_color;
                    DrawSkeletonFromCachedBones(
                        player,
                        view_matrix,
                        screen_width,
                        screen_height,
                        skel_col,
                        (std::max)(0.5f, cfg.m_skeleton.thickness),
                        0.0f,
                        nullptr);
                }

                if (show_name) {
                    const std::string name = player.name.empty() ? std::string("enemy") : player.name;
                    const auto name_size = draw::measure_text(name);
                    const float name_x = x + (w - name_size.first) * 0.5f;
                    const float name_y = y - 14.0f;
                    draw::text<draw::tstyles::outlined>(name_x, name_y, name, draw::rgba(255, 255, 255, 255));
                }

                if (show_distance && player.origin_valid && IsReasonableWorldPos(player.origin) && IsReasonableWorldPos(local_origin)) {
                    const float distance_m = local_origin.Distance(player.origin) * k_world_to_meter;
                    DrawPlayerDistanceLabel(x, y, w, h, distance_m);
                }

                if (show_info_flags) {
                    const PlayerInfoFlagSnapshot flags_snapshot{
                        player.scoped,
                        player.defusing,
                        player.flashed,
                        player.armor,
                        player.ping,
                        player.has_defuser,
                        player.has_helmet,
                        player.money
                    };
                    DrawPlayerInfoFlagsColumn(x, y, w, enabled_info_flags_mask, flags_snapshot);
                }

                if (cfg.m_weapon.enabled || cfg.m_weapon.show_icon) {
                    const std::uint16_t wid = player.weapon_id;
                    draw::rgba weap_col = cfg.m_weapon.text_color;
                    if (weap_col.a == 0) {
                        weap_col = draw::rgba(255, 255, 255, 255);
                    }
                    if (cfg.m_weapon.show_icon) {
                        const float slot = ComputePlayerWeaponIconSlot(h);
                        if (const WeaponIconTexture* tex = GetWeaponTextureById(wid)) {
                            DrawWeaponIconTexture(tex, x + w * 0.5f, y + h + 2.0f, slot, weap_col);
                        } else if (cfg.m_weapon.enabled && wid != 0) {
                            if (const char* weapon_label = WeaponIdToName(wid); weapon_label && weapon_label[0] != '\0') {
                                draw::text<draw::tstyles::outlined>(x, y + h + 2.0f, weapon_label, weap_col);
                            }
                        }
                    } else if (cfg.m_weapon.enabled && wid != 0) {
                        if (const char* weapon_label = WeaponIdToName(wid); weapon_label && weapon_label[0] != '\0') {
                            draw::text<draw::tstyles::outlined>(x, y + h + 2.0f, weapon_label, weap_col);
                        }
                    }
                }
            }
        } else {
            for (int i = 1; i <= 64; ++i) {
                const uintptr_t controller = GetEntityByIndex(mem, entity_list, layout.entry_off, layout.stride, i);
                if (!controller) {
                    continue;
                }

                const std::uint32_t pawn_handle = mem.Read<std::uint32_t>(controller + schemas::CCSPlayerController::m_hPlayerPawn);
                if (!pawn_handle) {
                    continue;
                }
                const std::uint32_t pawn_index = pawn_handle & 0x7FFFu;
                const uintptr_t pawn = GetEntityByIndex(mem, entity_list, layout.entry_off, layout.stride, static_cast<int>(pawn_index));
                if (!pawn || pawn == local_pawn || controller == local_controller
                    || (local_pawn_handle != 0u && pawn_handle == local_pawn_handle)
                    || (local_pawn_index != 0u && pawn_index == local_pawn_index)) {
                    continue;
                }

                const int hp = mem.Read<int>(pawn + schemas::C_BaseEntity::m_iHealth);
                if (hp <= 0 || hp > 100) {
                    continue;
                }

                const int team = mem.Read<int>(pawn + schemas::C_BaseEntity::m_iTeamNum);
                if (settings::g_esp.team_check && team == local_team) {
                    continue;
                }

                const Vector3 pawn_origin = mem.Read<Vector3>(pawn + schemas::C_BaseEntity::m_vOldOrigin);
                if (show_radar_widget && IsReasonableWorldPos(pawn_origin)) {
                    radar_enemy_origins.push_back(pawn_origin);
                }

                if (!player_overlay_enabled) {
                    continue;
                }

                const bool is_visible = IsPawnVisibleCached(mem, client, entity_list, layout.entry_off, layout.stride, pawn, local_eye, g_Config.settings.map_vis_check);
                if (cfg.visible_only && !is_visible) {
                    continue;
                }

                float x = 0.0f;
                float y = 0.0f;
                float w = 0.0f;
                float h = 0.0f;
                if (!ComputePlayerScreenBounds(mem, pawn, view_matrix, screen_width, screen_height, x, y, w, h, nullptr)) {
                    continue;
                }

                if (cfg.m_box.enabled) {
                    DrawPlayerBox(cfg.m_box, x, y, w, h, is_visible);
                }

                if (cfg.m_health_bar.enabled) {
                    const float hp_norm = (std::clamp)(static_cast<float>(hp) / 100.0f, 0.0f, 1.0f);
                    const float bar_h = h * hp_norm;
                    const float bar_w = 3.0f;
                    const float bar_x = x - (6.0f + bar_w);
                    const float bar_y = y + (h - bar_h);
                    draw::rect_filled(bar_x, y, bar_w, h, draw::rgba(0, 0, 0, 160));
                    draw::rect_filled(bar_x, bar_y, bar_w, bar_h, draw::rgba(0, 220, 0, 255));
                }

                if (cfg.m_skeleton.enabled) {
                    const draw::rgba skel_col = is_visible ? cfg.m_skeleton.visible_color : cfg.m_skeleton.occluded_color;
                    DrawSkeleton(mem, pawn, view_matrix, screen_width, screen_height, skel_col, (std::max)(0.5f, cfg.m_skeleton.thickness), nullptr);
                }

                if (show_name) {
                    const std::string name = ReadPlayerName(mem, controller);
                    const auto name_size = draw::measure_text(name);
                    const float name_x = x + (w - name_size.first) * 0.5f;
                    const float name_y = y - 14.0f;
                    draw::text<draw::tstyles::outlined>(name_x, name_y, name, draw::rgba(255, 255, 255, 255));
                }

                if (show_distance && IsReasonableWorldPos(pawn_origin) && IsReasonableWorldPos(local_origin)) {
                    const float distance_m = local_origin.Distance(pawn_origin) * k_world_to_meter;
                    DrawPlayerDistanceLabel(x, y, w, h, distance_m);
                }

                if (show_info_flags) {
                    const bool scoped = mem.Read<bool>(pawn + schemas::C_CSPlayerPawn::m_bIsScoped);
                    const bool defusing = mem.Read<bool>(pawn + schemas::C_CSPlayerPawn::m_bIsDefusing);
                    const int armor = (std::clamp)(mem.Read<int>(pawn + schemas::C_CSPlayerPawn::m_ArmorValue), 0, 200);
                    const int raw_ping = mem.Read<int>(controller + schemas::CCSPlayerController::m_iPing);
                    const int ping = (raw_ping >= 0 && raw_ping <= 2000) ? raw_ping : -1;
                    const bool has_defuser = ReadHasDefuser(mem, pawn, controller);
                    const bool has_helmet = ReadHasHelmet(mem, pawn, controller);
                    const int raw_money = ReadMoney(mem, controller);
                    const int money = (raw_money >= 0 && raw_money <= 100000) ? raw_money : -1;
                    const float flash_end_time = mem.Read<float>(pawn + schemas::C_CSPlayerPawnBase::m_flFlashBangTime);
                    const float flash_duration = mem.Read<float>(pawn + schemas::C_CSPlayerPawnBase::m_flFlashDuration);
                    const float flash_remaining = flash_end_time - current_time;
                    const bool flashed =
                        std::isfinite(current_time) && current_time > 0.0f
                        && std::isfinite(flash_end_time)
                        && std::isfinite(flash_duration)
                        && flash_duration > 0.01f
                        && flash_remaining > 0.01f
                        && flash_remaining <= 12.0f;

                    const PlayerInfoFlagSnapshot flags_snapshot{
                        scoped,
                        defusing,
                        flashed,
                        armor,
                        ping,
                        has_defuser,
                        has_helmet,
                        money
                    };
                    DrawPlayerInfoFlagsColumn(x, y, w, enabled_info_flags_mask, flags_snapshot);
                }

                if (cfg.m_weapon.enabled || cfg.m_weapon.show_icon) {
                    const std::uint16_t wid = ReadWeaponId(mem, entity_list, layout.entry_off, layout.stride, pawn);

                    draw::rgba weap_col = cfg.m_weapon.text_color;
                    if (weap_col.a == 0) {
                        weap_col = draw::rgba(255, 255, 255, 255);
                    }
                    if (cfg.m_weapon.show_icon) {
                        const float slot = ComputePlayerWeaponIconSlot(h);
                        if (const WeaponIconTexture* tex = GetWeaponTextureById(wid)) {
                            DrawWeaponIconTexture(tex, x + w * 0.5f, y + h + 2.0f, slot, weap_col);
                        } else if (cfg.m_weapon.enabled && wid != 0) {
                            const char* weapon_label = WeaponIdToName(wid);
                            if (weapon_label && weapon_label[0] != '\0') {
                                draw::text<draw::tstyles::outlined>(x, y + h + 2.0f, weapon_label, weap_col);
                            }
                        }
                    } else if (cfg.m_weapon.enabled && wid != 0) {
                        const char* weapon_label = WeaponIdToName(wid);
                        if (weapon_label && weapon_label[0] != '\0') {
                            draw::text<draw::tstyles::outlined>(x, y + h + 2.0f, weapon_label, weap_col);
                        }
                    }
                }
            }
        }
    }

    if (show_smoke_radius) {
        static thread_local std::vector<GrenadeRadiusEntry> grenade_radius_entries{};
        CollectActiveGrenadeRadiusEntries(mem, entity_list, layout, grenade_radius_entries);
        for (const GrenadeRadiusEntry& entry : grenade_radius_entries) {
            if (!IsReasonableWorldPos(entry.origin)) {
                continue;
            }

            if (entry.item_id == 45u) {
                DrawGroundRadius(entry.origin, 145.0f, view_matrix, screen_width, screen_height, draw::rgba(190, 190, 190, 190));
            } else if (entry.item_id == 43u) {
                DrawGroundRadius(entry.origin, 210.0f, view_matrix, screen_width, screen_height, draw::rgba(255, 220, 120, 170));
                Vector2 pos{};
                if (math::WorldToScreen(entry.origin, pos, view_matrix, screen_width, screen_height)) {
                    draw::text<draw::tstyles::outlined>(pos.x + 4.0f, pos.y - 8.0f, "flash", draw::rgba(255, 220, 120, 230));
                }
            }
        }
    }

    bool use_legacy_spectator_scan = show_spectator_widget && local_controller;
    if (show_spectator_widget && g_threaded_esp_frame) {
        std::vector<std::string> spectator_rows{};
        spectator_rows.reserve(12);
        std::unordered_set<std::string> seen_rows{};
        for (const auto& p : g_threaded_esp_frame->players) {
            if (!p.observing) {
                continue;
            }
            std::string row = p.spectator_row;
            if (row.empty()) {
                const std::string name = p.name.empty() ? ("slot_" + std::to_string(p.slot)) : p.name;
                row = name + " (" + ObserverModeToText(p.observer_mode) + ")";
            }
            if (seen_rows.insert(row).second) {
                spectator_rows.push_back(std::move(row));
            }
        }
        if (!spectator_rows.empty() || !local_controller) {
            DrawSpectatorListWidget(spectator_rows, screen_width, screen_height);
            use_legacy_spectator_scan = false;
        }
    }

    if (use_legacy_spectator_scan) {
        std::vector<std::string> spectator_rows{};
        spectator_rows.reserve(12);
        std::unordered_set<std::string> seen_rows{};

        static std::array<uintptr_t, 65> s_last_known_pawn_by_slot{};
        const auto add_offset = [](uintptr_t base, std::ptrdiff_t off) -> uintptr_t {
            return base + static_cast<uintptr_t>(off);
        };

        const std::array<EntityLayout, 6> scan_layouts = {
            EntityLayout{ offsets::entity_list_entry, offsets::entity_list_controller_stride },
            EntityLayout{ layout.entry_off, layout.stride },
            EntityLayout{ 0x10, 0x78 },
            EntityLayout{ 0x10, 0x70 },
            EntityLayout{ 0x8, 0x78 },
            EntityLayout{ 0x8, 0x70 }
        };

        const auto resolve_handle_robust = [&](std::uint32_t handle) -> uintptr_t {
            if (!handle) {
                return 0;
            }
            for (const auto& l : scan_layouts) {
                const uintptr_t ent = ResolveEntityFromHandle(mem, entity_list, l.entry_off, l.stride, handle);
                if (ent) {
                    return ent;
                }
            }
            return 0;
        };

        const auto get_controller_by_slot = [&](int slot) -> uintptr_t {
            for (const auto& l : scan_layouts) {
                const uintptr_t c = GetEntityByIndex(mem, entity_list, l.entry_off, l.stride, slot);
                if (c) {
                    return c;
                }
            }
            return 0;
        };

        const auto is_spectating_mode = [](int mode) -> bool {
            return mode == 4 || mode == 5 || mode == 6;
        };

        const std::uint32_t confirmed_local_pawn_handle =
            mem.Read<std::uint32_t>(add_offset(local_controller, schemas::CCSPlayerController::m_hPlayerPawn));
        const std::uint32_t confirmed_local_pawn_index = confirmed_local_pawn_handle & 0x7FFFu;

        std::uint32_t confirmed_local_controller_slot = 0u;
        for (int i = 1; i <= 64; ++i) {
            if (get_controller_by_slot(i) == local_controller) {
                confirmed_local_controller_slot = static_cast<std::uint32_t>(i);
                break;
            }
        }

        for (int slot = 1; slot <= 64; ++slot) {
            const uintptr_t controller = get_controller_by_slot(slot);
            if (!controller || controller == local_controller) {
                continue;
            }

            uintptr_t pawn = 0;
            const std::uint32_t pawn_handle = mem.Read<std::uint32_t>(add_offset(controller, schemas::CCSPlayerController::m_hPlayerPawn));
            if (pawn_handle) {
                pawn = resolve_handle_robust(pawn_handle);
            }
            const std::size_t slot_index = static_cast<std::size_t>(static_cast<unsigned int>(slot));
            if (pawn && combat_utils::IsLikelyPointer(static_cast<std::uint64_t>(pawn))) {
                s_last_known_pawn_by_slot[slot_index] = pawn;
            } else {
                pawn = s_last_known_pawn_by_slot[slot_index];
            }

            if (!pawn || !combat_utils::IsLikelyPointer(static_cast<std::uint64_t>(pawn))) {
                continue;
            }

            const uintptr_t observer_services = mem.Read<uintptr_t>(add_offset(pawn, schemas::C_CSPlayerPawnBase::m_pObserverServices));
            if (!observer_services || !combat_utils::IsLikelyPointer(static_cast<std::uint64_t>(observer_services))) {
                continue;
            }

            const int observer_mode = mem.Read<int>(add_offset(observer_services, schemas::CPlayer_ObserverServices::m_iObserverMode));
            if (!is_spectating_mode(observer_mode)) {
                continue;
            }

            const std::uint32_t target_handle = mem.Read<std::uint32_t>(add_offset(observer_services, schemas::CPlayer_ObserverServices::m_hObserverTarget));
            if (!target_handle) {
                continue;
            }

            const std::uint32_t target_index = target_handle & 0x7FFFu;
            bool spectating_local = false;
            if (confirmed_local_pawn_index != 0u && target_index == confirmed_local_pawn_index) {
                spectating_local = true;
            }
            if (!spectating_local && confirmed_local_controller_slot != 0u && target_index == confirmed_local_controller_slot) {
                spectating_local = true;
            }
            if (!spectating_local) {
                const uintptr_t target_entity = resolve_handle_robust(target_handle);
                spectating_local = (target_entity == local_pawn || target_entity == local_controller);
            }

            if (!spectating_local) {
                continue;
            }

            std::string player_name = ReadPlayerName(mem, controller);
            if (player_name.empty()) {
                player_name = "slot_" + std::to_string(slot);
            }
            const std::string row = player_name + " (" + ObserverModeToText(observer_mode) + ")";
            if (seen_rows.insert(row).second) {
                spectator_rows.push_back(row);
            }
        }

        DrawSpectatorListWidget(spectator_rows, screen_width, screen_height);
    }

    if (show_radar_widget) {
        DrawRadarWidget(radar_enemy_origins, local_origin, view_angles.y, screen_width, screen_height);
    }

    if (show_bomb_widget) {
        const int local_health = mem.Read<int>(local_pawn + schemas::C_BaseEntity::m_iHealth);
        const int local_armor = mem.Read<int>(local_pawn + schemas::C_CSPlayerPawn::m_ArmorValue);
        BombIndicatorState bomb_state{};
        const bool has_planted_bomb = ReadBombIndicatorState(
            mem,
            client,
            entity_list,
            layout.entry_off,
            layout.stride,
            current_time,
            local_origin,
            local_team,
            local_health,
            local_armor,
            bomb_state
        );
        float& bx = settings::g_misc.bomb_pos_x;
        float& by = settings::g_misc.bomb_pos_y;
        DrawBombIndicatorWidget(
            has_planted_bomb ? &bomb_state : nullptr,
            bx,
            by,
            screen_width,
            screen_height,
            g_Config.ui.visuals_bomb_color
        );
    }
}
