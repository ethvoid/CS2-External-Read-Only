#pragma once

static draw::font* LoadFirstExistingFont(std::initializer_list<const char*> paths, float size_px) {
    for (const char* p : paths) {
        if (!p || !p[0]) continue;
        std::error_code ec{};
        if (std::filesystem::exists(p, ec)) {
            if (draw::font* f = draw::add_font_from_file(p, size_px)) {
                return f;
            }
        }
    }
    return nullptr;
}

struct EntityLayout {
    std::ptrdiff_t entry_off;
    std::ptrdiff_t stride;
};

struct BombIndicatorState {
    bool ticking{ false };
    bool being_defused{ false };
    bool cannot_be_defused{ false };
    bool has_exploded{ false };
    bool bomb_defused{ false };
    bool defuser_known{ false };
    bool enemy_defusing{ false };
    bool defuse_in_time{ false };
    int site{ -1 };
    int defuser_team{ 0 };
    int predicted_damage{ 0 };
    int predicted_health_after{ 0 };
    float blow_time{ 0.0f };
    float timer_length{ 0.0f };
    float defuse_countdown{ 0.0f };
    float defuse_length{ 0.0f };
    float time_remaining{ 0.0f };
    float defuse_remaining{ 0.0f };
    Vector3 bomb_origin{};
    bool bomb_origin_valid{ false };
    std::string defuser_name{};
};

static bool IsFiniteVector3(const Vector3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

static bool IsReasonableWorldPos(const Vector3& p) {
    if (!IsFiniteVector3(p)) return false;
    if (std::fabs(p.x) > 100000.0f || std::fabs(p.y) > 100000.0f) return false;
    if (p.z < -10000.0f || p.z > 10000.0f) return false;
    return true;
}

static bool IsReasonableBoneWorldPoint(const Vector3& point, const Vector3& pawn_origin) {
    if (!IsFiniteVector3(point) || !IsFiniteVector3(pawn_origin)) {
        return false;
    }

    const float dx = point.x - pawn_origin.x;
    const float dy = point.y - pawn_origin.y;
    const float dz = point.z - pawn_origin.z;
    const float horizontal = std::sqrt(dx * dx + dy * dy);

    if (!std::isfinite(horizontal) || horizontal > 95.0f) {
        return false;
    }
    if (dz < -40.0f || dz > 115.0f) {
        return false;
    }

    return true;
}

static bool IsLikelyValidViewMatrix(const view_matrix_t& m) {
    float total_abs = 0.0f;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            const float v = m.matrix[r][c];
            if (!std::isfinite(v)) {
                return false;
            }
            total_abs += std::fabs(v);
        }
    }
    return total_abs > 0.001f && total_abs < 10000000.0f;
}

static uintptr_t GetEntityByIndex(Memory& mem, uintptr_t entity_list, std::ptrdiff_t entry_off, std::ptrdiff_t stride, int index) {
    if (!entity_list || index <= 0) return 0;
    const uintptr_t bucket_offset = static_cast<uintptr_t>(index >> 9) * sizeof(uintptr_t);
    const uintptr_t list_entry = mem.Read<uintptr_t>(entity_list + static_cast<uintptr_t>(entry_off) + bucket_offset);
    if (!list_entry) return 0;
    const uintptr_t slot_offset = static_cast<uintptr_t>(index & 0x1FF) * static_cast<uintptr_t>(stride);
    return mem.Read<uintptr_t>(list_entry + slot_offset);
}

static EntityLayout SelectBestLayout(Memory& mem, uintptr_t entity_list, uintptr_t local_pawn) {
    const std::ptrdiff_t entry_offsets[] = { offsets::entity_list_entry, 0x10, 0x8 };
    const std::ptrdiff_t strides[] = { offsets::entity_list_controller_stride, 0x78, 0x70 };

    EntityLayout best{ offsets::entity_list_entry, offsets::entity_list_controller_stride };
    int best_score = -1;

    for (std::ptrdiff_t entry_off : entry_offsets) {
        for (std::ptrdiff_t stride : strides) {
            int score = 0;
            for (int i = 1; i <= 64; ++i) {
                const uintptr_t controller = GetEntityByIndex(mem, entity_list, entry_off, stride, i);
                if (!controller) continue;
                const uint32_t pawn_handle = mem.Read<uint32_t>(controller + schemas::CCSPlayerController::m_hPlayerPawn);
                if (!pawn_handle) continue;
                const uint32_t idx = pawn_handle & 0x7FFF;
                if (!idx) continue;
                const uintptr_t pawn = GetEntityByIndex(mem, entity_list, entry_off, stride, static_cast<int>(idx));
                if (!pawn || pawn == local_pawn) continue;
                const int hp = mem.Read<int>(pawn + schemas::C_BaseEntity::m_iHealth);
                if (hp > 0 && hp <= 100) {
                    ++score;
                }
            }
            if (score > best_score) {
                best_score = score;
                best = { entry_off, stride };
            }
        }
    }

    return best;
}

static bool IsPawnRadarSpotted(Memory& mem, uintptr_t pawn) {
    if (!pawn) {
        return false;
    }
    const uintptr_t spotted_state = pawn + schemas::C_CSPlayerPawn::m_entitySpottedState;
    const bool spotted = mem.Read<bool>(spotted_state + schemas::EntitySpottedState_t::m_bSpotted);
    if (spotted) {
        return true;
    }
    const std::uint32_t mask_lo = mem.Read<std::uint32_t>(spotted_state + schemas::EntitySpottedState_t::m_bSpottedByMask);
    const std::uint32_t mask_hi = mem.Read<std::uint32_t>(spotted_state + schemas::EntitySpottedState_t::m_bSpottedByMask + 4);
    return (mask_lo | mask_hi) != 0u;
}

static std::string ReadPlayerName(Memory& mem, uintptr_t controller) {
    const auto raw = mem.Read<std::array<char, 128>>(controller + schemas::CCSPlayerController::m_iszPlayerName);
    std::string name(raw.data(), strnlen_s(raw.data(), raw.size()));
    for (char& c : name) {
        if (!std::isprint(static_cast<unsigned char>(c))) {
            c = '?';
        }
    }
    if (name.empty()) {
        return "enemy";
    }
    return name;
}

static const char* WeaponIdToName(uint16_t id) {
    if (id == 0) {
        return "";
    }
    switch (id) {
    case 1: return "deagle"; case 2: return "elite"; case 3: return "fiveseven"; case 4: return "glock";
    case 7: return "ak47"; case 8: return "aug"; case 9: return "awp"; case 10: return "famas"; case 11: return "g3sg1";
    case 13: return "galil"; case 14: return "m249"; case 16: return "m4a4"; case 17: return "mac10"; case 19: return "p90";
    case 23: return "mp5"; case 24: return "ump45"; case 25: return "xm1014"; case 26: return "bizon"; case 27: return "mag7";
    case 28: return "negev"; case 29: return "sawedoff"; case 30: return "tec9"; case 31: return "zeus"; case 32: return "p2000";
    case 33: return "mp7"; case 34: return "mp9"; case 35: return "nova"; case 36: return "p250"; case 38: return "scar20";
    case 39: return "sg553"; case 40: return "ssg08"; case 42: return "knife"; case 43: return "flash";
    case 44: return "he"; case 45: return "smoke"; case 46: return "molotov"; case 47: return "decoy"; case 48: return "inc";
    case 49: return "c4"; case 57: return "healthshot"; case 58: return "knife_t"; case 59: return "m4a1";
    case 60: return "m4a1s"; case 61: return "usp"; case 63: return "cz75"; case 64: return "revolver";
    default: {
        static thread_local char s_unknown[24]{};
        std::snprintf(s_unknown, sizeof(s_unknown), "id_%u", static_cast<unsigned>(id));
        return s_unknown;
    }
    }
}

static uint16_t ReadWeaponId(Memory& mem, uintptr_t entity_list, std::ptrdiff_t entry_off, std::ptrdiff_t stride, uintptr_t pawn) {
    return combat_utils::ReadWeaponIdFromPawn(mem, entity_list, entry_off, stride, pawn);
}

static bool ReadHasDefuser(Memory& mem, uintptr_t pawn, uintptr_t controller) {
    if (mem.Read<bool>(controller + schemas::CCSPlayerController::m_bPawnHasDefuser)) {
        return true;
    }
    const uintptr_t item_services = mem.Read<uintptr_t>(pawn + schemas::C_CSPlayerPawnBase::m_pItemServices);
    if (!item_services) return false;
    return mem.Read<bool>(item_services + schemas::CCSPlayer_ItemServices::m_bHasDefuser);
}

static bool ReadHasHelmet(Memory& mem, uintptr_t pawn, uintptr_t controller) {
    if (mem.Read<bool>(controller + schemas::CCSPlayerController::m_bPawnHasHelmet)) {
        return true;
    }
    const uintptr_t item_services = mem.Read<uintptr_t>(pawn + schemas::C_CSPlayerPawnBase::m_pItemServices);
    if (!item_services) return false;
    return mem.Read<bool>(item_services + schemas::CCSPlayer_ItemServices::m_bHasHelmet);
}

static int ReadMoney(Memory& mem, uintptr_t controller) {
    const uintptr_t money_services = mem.Read<uintptr_t>(controller + schemas::CCSPlayerController::m_pInGameMoneyServices);
    if (!money_services) return -1;
    return mem.Read<int>(money_services + schemas::CCSPlayerController_InGameMoneyServices::m_iAccount);
}

static Vector3 ReadPawnEyePosition(Memory& mem, uintptr_t pawn) {
    const Vector3 origin = mem.Read<Vector3>(pawn + schemas::C_BaseEntity::m_vOldOrigin);
    if (!IsFiniteVector3(origin)) {
        return {};
    }

    const Vector3 vo = mem.Read<Vector3>(pawn + schemas::C_BaseModelEntity::m_vecViewOffset);
    const float vz = (std::isfinite(vo.z) && vo.z > 30.0f && vo.z < 90.0f) ? vo.z : 64.0f;
    const bool vo_xy_valid = std::isfinite(vo.x) && std::isfinite(vo.y) && std::fabs(vo.x) < 8.0f && std::fabs(vo.y) < 8.0f;

    return {
        origin.x + (vo_xy_valid ? vo.x : 0.0f),
        origin.y + (vo_xy_valid ? vo.y : 0.0f),
        origin.z + vz
    };
}

struct BoneMatrix3x4 {
    float m[3][4];
};

enum class BoneReadMode {
    Matrix30 = 0,
    Pos30,
    Pos20
};

static bool IsValidMatrix3x4(const BoneMatrix3x4& m) {
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) {
            if (!std::isfinite(m.m[r][c])) {
                return false;
            }
        }
    }

    const float lx = std::sqrt(m.m[0][0] * m.m[0][0] + m.m[1][0] * m.m[1][0] + m.m[2][0] * m.m[2][0]);
    const float ly = std::sqrt(m.m[0][1] * m.m[0][1] + m.m[1][1] * m.m[1][1] + m.m[2][1] * m.m[2][1]);
    const float lz = std::sqrt(m.m[0][2] * m.m[0][2] + m.m[1][2] * m.m[1][2] + m.m[2][2] * m.m[2][2]);

    return lx >= 0.15f && lx <= 3.5f
        && ly >= 0.15f && ly <= 3.5f
        && lz >= 0.15f && lz <= 3.5f;
}

static bool TryReadBonePoint(Memory& mem, uintptr_t bones, int idx, BoneReadMode mode, Vector3& out) {
    if (!bones || idx < 0 || idx > 255) {
        return false;
    }

    struct BonePos { float x, y, z, pad; };

    switch (mode) {
    case BoneReadMode::Matrix30: {
        const BoneMatrix3x4 mat = mem.Read<BoneMatrix3x4>(bones + static_cast<uintptr_t>(idx) * 0x30ull);
        if (!IsValidMatrix3x4(mat)) {
            return false;
        }
        const Vector3 p{ mat.m[0][3], mat.m[1][3], mat.m[2][3] };
        if (!IsFiniteVector3(p)) {
            return false;
        }
        out = p;
        return true;
    }
    case BoneReadMode::Pos30: {
        const BonePos bp = mem.Read<BonePos>(bones + static_cast<uintptr_t>(idx) * 0x30ull);
        const Vector3 p{ bp.x, bp.y, bp.z };
        if (!IsFiniteVector3(p) || (bp.x == 0.0f && bp.y == 0.0f && bp.z == 0.0f)) {
            return false;
        }
        out = p;
        return true;
    }
    case BoneReadMode::Pos20: {
        const BonePos bp = mem.Read<BonePos>(bones + static_cast<uintptr_t>(idx) * 0x20ull);
        const Vector3 p{ bp.x, bp.y, bp.z };
        if (!IsFiniteVector3(p) || (bp.x == 0.0f && bp.y == 0.0f && bp.z == 0.0f)) {
            return false;
        }
        out = p;
        return true;
    }
    }

    return false;
}

static bool SelectBestBoneSource(Memory& mem, uintptr_t pawn, uintptr_t node, const Vector3& pawn_origin, uintptr_t& out_bones, BoneReadMode& out_mode) {
    const uintptr_t bone_candidates[] = {
        mem.Read<uintptr_t>(node + 0x1F0),
        mem.Read<uintptr_t>(node + 0x170 + 0x80),
        mem.Read<uintptr_t>(node + 0x160 + 0x80),
        mem.Read<uintptr_t>(node + 0x80 + 0x80)
    };

    constexpr BoneReadMode modes[] = { BoneReadMode::Matrix30, BoneReadMode::Pos30, BoneReadMode::Pos20 };
    constexpr std::array<int, 10> sample_bones = { 0, 4, 5, 6, 8, 13, 22, 23, 25, 26 };

    int best_score = -1;
    uintptr_t best_bones = 0;
    BoneReadMode best_mode = BoneReadMode::Matrix30;

    for (const uintptr_t bones : bone_candidates) {
        if (!bones) continue;

        for (const BoneReadMode mode : modes) {
            int score = 0;
            for (const int idx : sample_bones) {
                Vector3 p{};
                if (!TryReadBonePoint(mem, bones, idx, mode, p)) {
                    continue;
                }
                if (!IsReasonableBoneWorldPoint(p, pawn_origin)) {
                    continue;
                }

                ++score;
                const float dz = p.z - pawn_origin.z;
                if (idx == 6 && dz >= 46.0f && dz <= 95.0f) ++score; // head sanity
                if (idx == 0 && dz >= 10.0f && dz <= 60.0f) ++score; // pelvis sanity
            }

            if (score > best_score) {
                best_score = score;
                best_bones = bones;
                best_mode = mode;
            }
        }
    }

    if (best_score < 6 || !best_bones) {
        return false;
    }

    out_bones = best_bones;
    out_mode = best_mode;
    return true;
}

static bool ReadBone(Memory& mem, uintptr_t pawn, int idx, Vector3& out) {
    if (idx < 0 || idx > 255) {
        return false;
    }

    const uintptr_t node = mem.Read<uintptr_t>(pawn + schemas::C_BaseEntity::m_pGameSceneNode);
    if (!node) {
        return false;
    }

    const Vector3 pawn_origin = mem.Read<Vector3>(pawn + schemas::C_BaseEntity::m_vOldOrigin);
    if (!IsFiniteVector3(pawn_origin)) {
        return false;
    }

    struct BoneReadCache {
        DWORD process_id{ 0 };
        uintptr_t pawn{ 0 };
        uintptr_t node{ 0 };
        uintptr_t bones{ 0 };
        BoneReadMode mode{ BoneReadMode::Matrix30 };
        bool valid{ false };
    };

    static thread_local BoneReadCache cache{};

    if (!cache.valid
        || cache.process_id != mem.process_id
        || cache.pawn != pawn
        || cache.node != node) {
        cache = {};
        cache.process_id = mem.process_id;
        cache.pawn = pawn;
        cache.node = node;
        cache.valid = SelectBestBoneSource(mem, pawn, node, pawn_origin, cache.bones, cache.mode);
    }

    if (cache.valid) {
        Vector3 p{};
        if (TryReadBonePoint(mem, cache.bones, idx, cache.mode, p)
            && IsReasonableBoneWorldPoint(p, pawn_origin)) {
            out = p;
            return true;
        }

        // cached source stale; force one reselection
        cache.valid = SelectBestBoneSource(mem, pawn, node, pawn_origin, cache.bones, cache.mode);
        if (cache.valid
            && TryReadBonePoint(mem, cache.bones, idx, cache.mode, p)
            && IsReasonableBoneWorldPoint(p, pawn_origin)) {
            out = p;
            return true;
        }
    }

    return false;
}

static Vector3 ThreadVec3ToVector3(const runtime::threading::Vec3f& v) {
    return Vector3{ v.x, v.y, v.z };
}

static bool IsPawnVisibleCached(
    Memory& mem,
    uintptr_t client,
    uintptr_t entity_list,
    std::ptrdiff_t entry_off,
    std::ptrdiff_t stride,
    uintptr_t pawn,
    const Vector3& local_eye,
    bool map_vis_check_enabled
) {
    (void)entity_list;
    (void)entry_off;
    (void)stride;

    bool frame_cached_visible = false;
    if (runtime::threading::TryGetVisibilityCache(
        static_cast<std::uint64_t>(pawn),
        runtime::threading::k_visibility_mode_general,
        frame_cached_visible
    )) {
        return frame_cached_visible;
    }

    bool visible = false;
    if (!map_vis_check_enabled) {
        visible = IsPawnRadarSpotted(mem, pawn);
    } else {
        const Vector3 target_eye = ReadPawnEyePosition(mem, pawn);
        if (IsFiniteVector3(local_eye) && IsFiniteVector3(target_eye)) {
            MapVisibility::VisibilityQueryOptions q{};
            q.entity_id = static_cast<std::uint64_t>(pawn);
            q.hitbox_mode = runtime::threading::k_visibility_mode_general;
            q.frame_id = static_cast<std::uint64_t>(GetTickCount64());
            q.process_id = mem.process_id;
            q.high_importance = true;
            q.threat = 1.0f;
            q.allow_probabilistic = false;

            MapVisibility::VisibilityQueryStats qstats{};
            const bool traced_visible = MapVisibility::QueryLineOfSight(mem, client, local_eye, target_eye, q, &qstats);
            if (qstats.tier == MapVisibility::VisibilityTier::Fallback) {
                visible = IsPawnRadarSpotted(mem, pawn);
            } else {
                visible = traced_visible;
            }
        } else {
            visible = IsPawnRadarSpotted(mem, pawn);
        }
    }

    runtime::threading::PutVisibilityCache(
        static_cast<std::uint64_t>(pawn),
        runtime::threading::k_visibility_mode_general,
        visible
    );
    return visible;
}

static bool ComputePlayerScreenBounds(
    Memory& mem,
    uintptr_t pawn,
    const view_matrix_t& view_matrix,
    int screen_width,
    int screen_height,
    float& out_x,
    float& out_y,
    float& out_w,
    float& out_h,
    Vector2* out_feet = nullptr
) {
    const Vector3 origin = mem.Read<Vector3>(pawn + schemas::C_BaseEntity::m_vOldOrigin);
    if (!IsReasonableWorldPos(origin)) {
        return false;
    }

    Vector2 feet{};
    if (!math::WorldToScreen(origin, feet, view_matrix, screen_width, screen_height)) {
        return false;
    }

    const Vector3 head_world{ origin.x, origin.y, origin.z + 72.0f };
    Vector2 head{};
    if (!math::WorldToScreen(head_world, head, view_matrix, screen_width, screen_height)) {
        return false;
    }

    const float h = std::fabs(feet.y - head.y);
    if (!std::isfinite(h) || h < 2.0f) {
        return false;
    }

    const float w = h * 0.45f;
    out_h = h;
    out_w = w;
    out_x = head.x - w * 0.5f;
    out_y = (std::min)(head.y, feet.y);

    if (out_feet) {
        out_feet->x = feet.x;
        out_feet->y = feet.y;
    }

    return std::isfinite(out_x) && std::isfinite(out_y) && std::isfinite(out_w) && std::isfinite(out_h);
}

static bool ComputePlayerScreenBoundsFromCachedBones(
    const runtime::threading::EspCachedPlayer& entry,
    const view_matrix_t& view_matrix,
    int screen_width,
    int screen_height,
    float& out_x,
    float& out_y,
    float& out_w,
    float& out_h,
    Vector2* out_feet = nullptr
) {
    float min_x = 1e9f;
    float min_y = 1e9f;
    float max_x = -1e9f;
    float max_y = -1e9f;
    int projected_count = 0;

    for (std::size_t i = 0; i < entry.bones.size(); ++i) {
        if (entry.bone_valid[i] == 0u) {
            continue;
        }

        Vector2 screen{};
        if (!math::WorldToScreen(ThreadVec3ToVector3(entry.bones[i]), screen, view_matrix, screen_width, screen_height)) {
            continue;
        }
        if (!std::isfinite(screen.x) || !std::isfinite(screen.y)) {
            continue;
        }

        min_x = (std::min)(min_x, screen.x);
        min_y = (std::min)(min_y, screen.y);
        max_x = (std::max)(max_x, screen.x);
        max_y = (std::max)(max_y, screen.y);
        ++projected_count;
    }

    if (projected_count <= 0) {
        return false;
    }

    const float w = max_x - min_x;
    const float h = max_y - min_y;
    if (!std::isfinite(w) || !std::isfinite(h) || w < 1.0f || h < 2.0f) {
        return false;
    }

    out_x = min_x;
    out_y = min_y;
    out_w = w;
    out_h = h;

    if (out_feet) {
        out_feet->x = min_x + w * 0.5f;
        out_feet->y = max_y;
    }

    return true;
}

static void DrawPlayerBox(const settings::esp::player::box& box_cfg, float x, float y, float w, float h, bool visible) {
    const draw::rgba color = visible ? box_cfg.visible_color : box_cfg.occluded_color;
    if (box_cfg.fill) {
        draw::rect_filled(x + 1.0f, y + 1.0f, w - 2.0f, h - 2.0f, draw::rgba(color.r, color.g, color.b, 40));
    }
    draw::rect(x, y, w, h, color, 1.0f);
}

static void DrawSkeleton(
    Memory& mem,
    uintptr_t pawn,
    const view_matrix_t& view_matrix,
    int sw,
    int sh,
    draw::rgba color,
    float thickness,
    const FixedScreenScale* fixed_scale = nullptr
) {
    (void)fixed_scale;

    const Vector3 pawn_origin = mem.Read<Vector3>(pawn + schemas::C_BaseEntity::m_vOldOrigin);
    if (!IsFiniteVector3(pawn_origin)) {
        return;
    }

    static constexpr std::array<std::pair<int, int>, 18> bones = {{
        {6,5},{5,4},{4,3},{3,2},{2,1},{1,0},
        {4,8},{8,9},{9,10},
        {4,13},{13,14},{14,15},
        {0,22},{22,23},{23,24},
        {0,25},{25,26},{26,27}
    }};

    for (const auto& [a, b] : bones) {
        Vector3 pa{}, pb{};
        if (!ReadBone(mem, pawn, a, pa) || !ReadBone(mem, pawn, b, pb)) {
            continue;
        }
        if (!IsReasonableBoneWorldPoint(pa, pawn_origin) || !IsReasonableBoneWorldPoint(pb, pawn_origin)) {
            continue;
        }

        const float seg_len = pa.Distance(pb);
        if (!std::isfinite(seg_len) || seg_len < 0.5f || seg_len > 70.0f) {
            continue;
        }

        Vector2 sa{}, sb{};
        if (!math::WorldToScreen(pa, sa, view_matrix, sw, sh) || !math::WorldToScreen(pb, sb, view_matrix, sw, sh)) {
            continue;
        }

        draw::line(sa.x, sa.y, sb.x, sb.y, color, (std::clamp)(thickness, 0.5f, 4.0f));
    }
}

static void DrawSkeletonFromCachedBones(
    const runtime::threading::EspCachedPlayer& entry,
    const view_matrix_t& view_matrix,
    int sw,
    int sh,
    draw::rgba color,
    float thickness,
    float distance_m,
    const FixedScreenScale* fixed_scale = nullptr
) {
    (void)distance_m;
    (void)fixed_scale;

    const Vector3 pawn_origin = entry.origin;
    if (!IsFiniteVector3(pawn_origin)) {
        return;
    }

    static constexpr std::array<std::pair<int, int>, 18> bones = {{
        {6,5},{5,4},{4,3},{3,2},{2,1},{1,0},
        {4,8},{8,9},{9,10},
        {4,13},{13,14},{14,15},
        {0,22},{22,23},{23,24},
        {0,25},{25,26},{26,27}
    }};

    for (const auto& [a, b] : bones) {
        if (a < 0 || b < 0 || static_cast<std::size_t>(a) >= entry.bones.size() || static_cast<std::size_t>(b) >= entry.bones.size()) {
            continue;
        }
        if (entry.bone_valid[static_cast<std::size_t>(a)] == 0u || entry.bone_valid[static_cast<std::size_t>(b)] == 0u) {
            continue;
        }

        const Vector3 pa = ThreadVec3ToVector3(entry.bones[static_cast<std::size_t>(a)]);
        const Vector3 pb = ThreadVec3ToVector3(entry.bones[static_cast<std::size_t>(b)]);
        if (!IsReasonableBoneWorldPoint(pa, pawn_origin) || !IsReasonableBoneWorldPoint(pb, pawn_origin)) {
            continue;
        }

        const float seg_len = pa.Distance(pb);
        if (!std::isfinite(seg_len) || seg_len < 0.5f || seg_len > 70.0f) {
            continue;
        }

        Vector2 sa{}, sb{};
        if (!math::WorldToScreen(pa, sa, view_matrix, sw, sh)
            || !math::WorldToScreen(pb, sb, view_matrix, sw, sh)) {
            continue;
        }

        draw::line(sa.x, sa.y, sb.x, sb.y, color, (std::clamp)(thickness, 0.5f, 4.0f));
    }
}

static void DrawGroundRadius(const Vector3& origin, float radius_world, const view_matrix_t& view_matrix, int sw, int sh, draw::rgba color) {
    constexpr int kSegments = 72;
    std::array<float, kSegments * 2> pts{};
    std::array<bool, kSegments> valid{};

    for (int i = 0; i < kSegments; ++i) {
        const float t = (static_cast<float>(i) / static_cast<float>(kSegments)) * 6.28318530718f;
        const Vector3 wp{
            origin.x + std::cos(t) * radius_world,
            origin.y + std::sin(t) * radius_world,
            origin.z
        };

        Vector2 sp{};
        if (!math::WorldToScreen(wp, sp, view_matrix, sw, sh)) {
            continue;
        }

        pts[i * 2 + 0] = sp.x;
        pts[i * 2 + 1] = sp.y;
        valid[i] = true;
    }

    for (int i = 0; i < kSegments; ++i) {
        const int j = (i + 1) % kSegments;
        if (!valid[i] || !valid[j]) continue;
        draw::line(pts[i * 2 + 0], pts[i * 2 + 1], pts[j * 2 + 0], pts[j * 2 + 1], color, 1.2f);
    }
}

static int ComputeBombDamageWithArmor(float raw_damage, int armor) {
    if (!std::isfinite(raw_damage) || raw_damage <= 0.0f) {
        return 0;
    }

    float damage = raw_damage;
    if (armor > 0) {
        constexpr float k_armor_ratio = 0.5f;
        constexpr float k_armor_bonus = 0.5f;
        float damage_to_health = damage * k_armor_ratio;
        float damage_to_armor = (damage - damage_to_health) * k_armor_bonus;
        const float armor_f = static_cast<float>((std::max)(0, armor));
        if (damage_to_armor > armor_f) {
            damage_to_armor = armor_f;
            damage_to_health = damage - (damage_to_armor / k_armor_bonus);
        }
        damage = damage_to_health;
    }

    return (std::max)(0, static_cast<int>(std::floor(damage)));
}

static int PredictBombDamageAtPosition(const Vector3& bomb_origin, const Vector3& target_origin, int armor) {
    const float distance = bomb_origin.Distance(target_origin);
    if (!std::isfinite(distance)) {
        return 0;
    }

    // CS-style planted C4 damage falloff approximation.
    const float transformed = (distance - 75.68f) / 789.2f;
    const float raw_damage = 450.7f * std::exp(-(transformed * transformed));
    return ComputeBombDamageWithArmor(raw_damage, armor);
}

static bool ReadBombIndicatorState(
    Memory& mem,
    uintptr_t client,
    uintptr_t entity_list,
    std::ptrdiff_t entry_off,
    std::ptrdiff_t stride,
    float current_time,
    const Vector3& local_origin,
    int local_team,
    int local_health,
    int local_armor,
    BombIndicatorState& out
) {
    const auto is_likely_bomb_entity = [&](uintptr_t ent) -> bool {
        if (!ent || ent < 0x10000ull) {
            return false;
        }

        const int site = mem.Read<int>(ent + schemas::C_PlantedC4::m_nBombSite);
        const float timer_length = mem.Read<float>(ent + schemas::C_PlantedC4::m_flTimerLength);
        const float blow_time = mem.Read<float>(ent + schemas::C_PlantedC4::m_flC4Blow);
        const bool ticking = mem.Read<bool>(ent + schemas::C_PlantedC4::m_bBombTicking);
        const bool activated = mem.Read<bool>(ent + schemas::C_PlantedC4::m_bC4Activated);
        const bool being_defused = mem.Read<bool>(ent + schemas::C_PlantedC4::m_bBeingDefused);
        const bool has_exploded = mem.Read<bool>(ent + schemas::C_PlantedC4::m_bHasExploded);
        const bool bomb_defused = mem.Read<bool>(ent + schemas::C_PlantedC4::m_bBombDefused);

        if (site < 0 || site > 1) {
            return false;
        }
        if (!std::isfinite(timer_length) || timer_length < 5.0f || timer_length > 80.0f) {
            return false;
        }
        if (!std::isfinite(blow_time) || blow_time <= 0.0f) {
            return false;
        }
        if (has_exploded && bomb_defused) {
            return false;
        }

        return ticking || activated || being_defused || (!has_exploded && !bomb_defused);
    };

    uintptr_t bomb = 0;
    const uintptr_t planted_ptr = mem.Read<uintptr_t>(client + offsets::dwPlantedC4);
    if (is_likely_bomb_entity(planted_ptr)) {
        bomb = planted_ptr;
    }

    if (!bomb) {
        const std::uint32_t planted_handle = mem.Read<std::uint32_t>(client + offsets::dwPlantedC4);
        const uintptr_t resolved = ResolveEntityFromHandle(mem, entity_list, entry_off, stride, planted_handle);
        if (is_likely_bomb_entity(resolved)) {
            bomb = resolved;
        }
    }

    if (!bomb) {
        for (int i = 65; i < 2048; ++i) {
            const uintptr_t ent = GetEntityByIndex(mem, entity_list, entry_off, stride, i);
            if (!is_likely_bomb_entity(ent)) {
                continue;
            }
            bomb = ent;
            break;
        }
    }

    if (!bomb || bomb < 0x10000ull) {
        return false;
    }

    out.ticking = mem.Read<bool>(bomb + schemas::C_PlantedC4::m_bBombTicking);
    out.being_defused = mem.Read<bool>(bomb + schemas::C_PlantedC4::m_bBeingDefused);
    out.cannot_be_defused = mem.Read<bool>(bomb + schemas::C_PlantedC4::m_bCannotBeDefused);
    out.has_exploded = mem.Read<bool>(bomb + schemas::C_PlantedC4::m_bHasExploded);
    out.bomb_defused = mem.Read<bool>(bomb + schemas::C_PlantedC4::m_bBombDefused);
    out.site = mem.Read<int>(bomb + schemas::C_PlantedC4::m_nBombSite);
    out.blow_time = mem.Read<float>(bomb + schemas::C_PlantedC4::m_flC4Blow);
    out.timer_length = mem.Read<float>(bomb + schemas::C_PlantedC4::m_flTimerLength);
    out.defuse_countdown = mem.Read<float>(bomb + schemas::C_PlantedC4::m_flDefuseCountDown);
    out.defuse_length = mem.Read<float>(bomb + schemas::C_PlantedC4::m_flDefuseLength);
    out.defuser_known = false;
    out.enemy_defusing = false;
    out.defuse_in_time = false;
    out.defuser_team = 0;
    out.defuser_name.clear();
    out.bomb_origin = mem.Read<Vector3>(bomb + schemas::C_BaseEntity::m_vOldOrigin);
    out.bomb_origin_valid = IsReasonableWorldPos(out.bomb_origin);
    out.predicted_damage = 0;
    out.predicted_health_after = (std::max)(0, local_health);

    if (std::isfinite(current_time) && current_time > 0.0f) {
        out.time_remaining = std::isfinite(out.blow_time) ? (out.blow_time - current_time) : 0.0f;
        out.defuse_remaining = std::isfinite(out.defuse_countdown) ? (out.defuse_countdown - current_time) : 0.0f;
    } else {
        out.time_remaining = 0.0f;
        out.defuse_remaining = 0.0f;
    }
    out.time_remaining = (std::max)(0.0f, out.time_remaining);
    out.defuse_remaining = (std::max)(0.0f, out.defuse_remaining);

    if (out.being_defused) {
        const std::uint32_t defuser_handle = mem.Read<std::uint32_t>(bomb + schemas::C_PlantedC4::m_hBombDefuser);
        if (defuser_handle != 0u) {
            const uintptr_t defuser_pawn = ResolveEntityFromHandle(mem, entity_list, entry_off, stride, defuser_handle);
            if (defuser_pawn && combat_utils::IsLikelyPointer(static_cast<std::uint64_t>(defuser_pawn))) {
                out.defuser_known = true;
                out.defuser_team = mem.Read<int>(defuser_pawn + schemas::C_BaseEntity::m_iTeamNum);
                out.enemy_defusing = (local_team > 0 && out.defuser_team > 0 && out.defuser_team != local_team);

                const std::uint32_t defuser_index = defuser_handle & 0x7FFFu;
                for (int slot = 1; slot <= 64; ++slot) {
                    const uintptr_t controller = GetEntityByIndex(mem, entity_list, entry_off, stride, slot);
                    if (!controller) {
                        continue;
                    }
                    const std::uint32_t pawn_handle = mem.Read<std::uint32_t>(controller + schemas::CCSPlayerController::m_hPlayerPawn);
                    if ((pawn_handle & 0x7FFFu) != defuser_index) {
                        continue;
                    }
                    out.defuser_name = ReadPlayerName(mem, controller);
                    break;
                }
            }
        }
        out.defuse_in_time = (out.defuse_remaining > 0.0f && out.time_remaining > 0.0f && out.defuse_remaining <= (out.time_remaining + 0.02f));
    }

    if (out.bomb_origin_valid && IsReasonableWorldPos(local_origin) && local_health > 0) {
        out.predicted_damage = PredictBombDamageAtPosition(out.bomb_origin, local_origin, (std::max)(0, local_armor));
        out.predicted_health_after = (std::max)(0, local_health - out.predicted_damage);
    }

    return out.ticking || out.being_defused || (!out.has_exploded && !out.bomb_defused);
}

static void DrawBombIndicatorWidget(
    const BombIndicatorState* bomb,
    float& x,
    float& y,
    int screen_width,
    int screen_height,
    draw::rgba accent_color
) {
    const float w = 318.0f;
    const float h = 126.0f;

    static bool dragging = false;
    static float drag_off_x = 0.0f;
    static float drag_off_y = 0.0f;
    HandleDraggableWidget(
        g_Config.menu_open,
        x,
        y,
        w,
        h,
        screen_width,
        screen_height,
        dragging,
        drag_off_x,
        drag_off_y
    );

    draw::rect_filled(x, y, w, h, draw::rgba(12, 12, 12, 208));
    draw::rect(x, y, w, h, draw::rgba(62, 62, 62, 230), 1.0f);
    draw::rect_filled(x + 1.0f, y + 1.0f, w - 2.0f, 1.0f, draw::rgba(accent_color.r, accent_color.g, accent_color.b, 165));

    draw::text<draw::tstyles::outlined>(x + 8.0f, y + 6.0f, "bomb", draw::rgba(235, 235, 235, 255));
    draw::line(x + 8.0f, y + 22.0f, x + w - 8.0f, y + 22.0f, draw::rgba(42, 42, 42, 210), 1.0f);

    if (!bomb) {
        draw::text<draw::tstyles::outlined>(x + 10.0f, y + 32.0f, "state: idle", draw::rgba(175, 175, 175, 255));
        return;
    }

    const char* site = (bomb->site == 0) ? "A" : ((bomb->site == 1) ? "B" : "?");
    char line1[160]{};
    char line2[160]{};
    char line3[160]{};
    char line4[160]{};
    char line5[160]{};

    std::snprintf(line1, sizeof(line1), "site: %s | explode in: %.1fs", site, (std::max)(0.0f, bomb->time_remaining));
    if (bomb->being_defused) {
        const char* defuse_team = bomb->defuser_known ? (bomb->enemy_defusing ? "enemy" : "teammate") : "unknown";
        const char* defuse_timing = bomb->defuse_in_time ? "YES" : "NO";
        const char* defuser_name = bomb->defuser_name.empty() ? "unknown" : bomb->defuser_name.c_str();
        std::snprintf(line2, sizeof(line2), "defuse in: %.1fs | in-time: %s", (std::max)(0.0f, bomb->defuse_remaining), defuse_timing);
        std::snprintf(line3, sizeof(line3), "defuser: %s (%s)", defuser_name, defuse_team);
    } else {
        std::snprintf(line2, sizeof(line2), "state: %s", bomb->cannot_be_defused ? "cannot defuse" : "active");
        std::snprintf(line3, sizeof(line3), "defuser: none");
    }

    const bool lethal = bomb->predicted_damage > 0 && bomb->predicted_health_after <= 0;
    std::snprintf(line4, sizeof(line4), "pred dmg: %d | hp after: %d", (std::max)(0, bomb->predicted_damage), (std::max)(0, bomb->predicted_health_after));
    std::snprintf(line5, sizeof(line5), "lethal: %s", lethal ? "YES" : "NO");

    draw::text<draw::tstyles::outlined>(x + 10.0f, y + 30.0f, line1, draw::rgba(225, 225, 225, 255));
    draw::text<draw::tstyles::outlined>(x + 10.0f, y + 46.0f, line2, draw::rgba(255, 180, 180, 255));
    draw::text<draw::tstyles::outlined>(x + 10.0f, y + 62.0f, line3, draw::rgba(220, 220, 220, 255));
    draw::text<draw::tstyles::outlined>(x + 10.0f, y + 78.0f, line4, draw::rgba(220, 220, 220, 255));
    draw::text<draw::tstyles::outlined>(x + 10.0f, y + 94.0f, line5, lethal ? draw::rgba(255, 120, 120, 255) : draw::rgba(160, 255, 160, 255));
}

static std::string ReadEntityDesignerName(Memory& mem, uintptr_t ent) {
    (void)mem;
    (void)ent;
    return {};
}

static std::string ReadEntityRttiClassName(Memory& mem, uintptr_t ent) {
    (void)mem;
    (void)ent;
    return {};
}
