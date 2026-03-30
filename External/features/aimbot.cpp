#include "aimbot.h"
#include "combat_utils.h"
#include "map_visibility.h"
#include "../sdk/config.h"
#include "../sdk/offsets.h"
#include "../sdk/perf_profiler.h"
#include "../sdk/structs.h"
#include "../runtime/threading/frame_types.h"
#include "../ui/imgui_layer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <windows.h>

namespace {
    constexpr int k_hitbox_count = 5;
    constexpr int k_hitbox_bitmask_flag = 0x80;

    struct EntityLayout {
        std::ptrdiff_t entry_off;
        std::ptrdiff_t stride;
    };

    struct BonePos {
        float x, y, z, pad;
    };

    struct TargetInfo {
        uintptr_t pawn{ 0 };
        Vector3 point{};
        Vector3 angles{};
        float fov{ 9999.0f };
        float distance_m{ 0.0f };
        float metric{ 9999.0f };
    };

    struct AimState {
        uintptr_t locked_pawn{ 0 };
        ULONGLONG lock_until_ms{ 0 };
        ULONGLONG first_seen_ms{ 0 };
        float yaw_deg_per_count{ 0.022f };
        float pitch_deg_per_count{ 0.022f };
        int yaw_sign{ 1 };
        int pitch_sign{ 1 };
        float last_pitch{ 0.0f };
        float last_yaw{ 0.0f };
        long last_cmd_x{ 0 };
        long last_cmd_y{ 0 };
        float last_yaw_scale_used{ 0.022f };
        float last_pitch_scale_used{ 0.022f };
        bool last_spraying{ false };
        bool has_last_sample{ false };
        float filtered_step_pitch{ 0.0f };
        float filtered_step_yaw{ 0.0f };
        bool filter_initialized{ false };
        float rcs_est_pitch{ 0.0f };
        float rcs_est_yaw{ 0.0f };
        float rcs_inst_pitch{ 0.0f };
        float rcs_inst_yaw{ 0.0f };
        float last_punch_pitch{ 0.0f };
        float last_punch_yaw{ 0.0f };
        bool has_last_punch{ false };
    };

    struct LocalFrameCache {
        DWORD process_id{ 0 };
        uintptr_t client{ 0 };
        ULONGLONG tick_ms{ 0 };
        uintptr_t local_pawn{ 0 };
        std::uint16_t weapon_id{ 0 };
        int weapon_group{ 0 };
        bool valid{ false };
    };

    static float NormalizeYaw(float yaw) {
        while (yaw > 180.0f) yaw -= 360.0f;
        while (yaw < -180.0f) yaw += 360.0f;
        return yaw;
    }

    static float ClampPitch(float pitch) {
        if (pitch > 89.0f) return 89.0f;
        if (pitch < -89.0f) return -89.0f;
        return pitch;
    }

    static bool IsProcessForeground(DWORD pid) {
        if (pid == 0) {
            return false;
        }
        const HWND foreground = GetForegroundWindow();
        if (!foreground) {
            return false;
        }
        DWORD foreground_pid = 0;
        GetWindowThreadProcessId(foreground, &foreground_pid);
        return foreground_pid == pid;
    }

    static bool IsInGameMenuLikelyOpen(DWORD cs2_pid) {
        if (!IsProcessForeground(cs2_pid)) {
            return false;
        }

        CURSORINFO cursor_info{};
        cursor_info.cbSize = sizeof(cursor_info);
        if (!GetCursorInfo(&cursor_info)) {
            return false;
        }
        return (cursor_info.flags & CURSOR_SHOWING) != 0;
    }

    static bool KeyHeld(int key) {
        if (key <= 0 || key > 255) return false;
        return (GetAsyncKeyState(key) & 0x8000) != 0;
    }

    static bool IsScoped(Memory& mem, uintptr_t pawn) {
        if (!pawn) {
            return false;
        }
        return mem.Read<bool>(pawn + schemas::C_CSPlayerPawn::m_bIsScoped);
    }

    static bool IsSpraying() {
        return (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    }

    static uintptr_t GetEntityByIndex(Memory& mem, uintptr_t entity_list, std::ptrdiff_t entry_off, std::ptrdiff_t stride, int index) {
        if (!entity_list || index <= 0) return 0;
        const uintptr_t bucket_offset = static_cast<uintptr_t>(index >> 9) * sizeof(uintptr_t);
        const uintptr_t list_entry = mem.Read<uintptr_t>(entity_list + static_cast<uintptr_t>(entry_off) + bucket_offset);
        if (!list_entry) return 0;
        const uintptr_t slot_offset = static_cast<uintptr_t>(index & 0x1FF) * static_cast<uintptr_t>(stride);
        return mem.Read<uintptr_t>(list_entry + slot_offset);
    }

    static bool TryReadEntityPointerSlice(
        Memory& mem,
        uintptr_t entity_list,
        const EntityLayout& layout,
        int first_index,
        int last_index,
        std::array<uintptr_t, 65>& out
    ) {
        if (!entity_list || first_index < 1 || last_index < first_index || last_index > 64) {
            return false;
        }

        const int first_page = first_index >> 9;
        const int last_page = last_index >> 9;
        if (first_page != last_page) {
            return false;
        }

        const uintptr_t list_entry = mem.Read<uintptr_t>(
            entity_list + layout.entry_off + 8 * first_page);
        if (!list_entry) {
            return false;
        }

        const std::size_t last_slot = static_cast<std::size_t>(last_index & 0x1FF);
        const std::size_t bytes_to_read = static_cast<std::size_t>(layout.stride) * (last_slot + 1u);
        if (bytes_to_read < sizeof(uintptr_t)) {
            return false;
        }

        static thread_local std::vector<std::byte> raw{};
        if (raw.size() < bytes_to_read) {
            raw.resize(bytes_to_read);
        }
        if (!mem.ReadBytes(list_entry, raw.data(), bytes_to_read)) {
            return false;
        }

        for (int i = first_index; i <= last_index; ++i) {
            const std::size_t slot = static_cast<std::size_t>(i & 0x1FF);
            const std::size_t ptr_offset = static_cast<std::size_t>(layout.stride) * slot;
            uintptr_t entity_ptr = 0;
            if (ptr_offset + sizeof(uintptr_t) <= bytes_to_read) {
                std::memcpy(&entity_ptr, raw.data() + ptr_offset, sizeof(uintptr_t));
            }
            out[static_cast<std::size_t>(i)] = entity_ptr;
        }
        return true;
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

    static uintptr_t ResolveEntityFromHandle(Memory& mem, uintptr_t entity_list, const EntityLayout& layout, uint32_t handle) {
        if (!entity_list || !handle) return 0;
        const uint32_t index = handle & 0x7FFF;
        if (!index) return 0;
        return GetEntityByIndex(mem, entity_list, layout.entry_off, layout.stride, static_cast<int>(index));
    }

    static bool IsVisible(Memory& mem, uintptr_t pawn) {
        const uintptr_t spotted_state = pawn + schemas::C_CSPlayerPawn::m_entitySpottedState;
        const bool spotted = mem.Read<bool>(spotted_state + schemas::EntitySpottedState_t::m_bSpotted);
        if (spotted) return true;
        const uint32_t mask_lo = mem.Read<uint32_t>(spotted_state + schemas::EntitySpottedState_t::m_bSpottedByMask);
        const uint32_t mask_hi = mem.Read<uint32_t>(spotted_state + schemas::EntitySpottedState_t::m_bSpottedByMask + 4);
        return (mask_lo | mask_hi) != 0;
    }

    static bool IsLocalFlashed(Memory& mem, uintptr_t client, uintptr_t local_pawn) {
        if (!local_pawn) {
            return false;
        }

        const float flash_dur = mem.Read<float>(local_pawn + schemas::C_CSPlayerPawnBase::m_flFlashDuration);
        const float flash_end = mem.Read<float>(local_pawn + schemas::C_CSPlayerPawnBase::m_flFlashBangTime);
        const float overlay_alpha = mem.Read<float>(local_pawn + schemas::C_CSPlayerPawnBase::m_flFlashOverlayAlpha);
        const float screenshot_alpha = mem.Read<float>(local_pawn + schemas::C_CSPlayerPawnBase::m_flFlashScreenshotAlpha);
        const float flash_max_alpha = mem.Read<float>(local_pawn + schemas::C_CSPlayerPawnBase::m_flFlashMaxAlpha);

        const bool duration_active =
            std::isfinite(flash_dur)
            && flash_dur > 0.05f
            && flash_dur <= 12.0f;

        const uintptr_t global_vars = mem.Read<uintptr_t>(client + offsets::dwGlobalVars);
        const float current_time = global_vars ? mem.Read<float>(global_vars + 0x30) : 0.0f;
        const bool end_time_active =
            std::isfinite(current_time) && current_time > 0.0f
            && std::isfinite(flash_end)
            && (flash_end - current_time) > 0.01f
            && (flash_end - current_time) <= 12.0f;

        const float alpha_norm = [&]() {
            auto normalize = [&](float v) {
                if (!std::isfinite(v) || v <= 0.0f) return 0.0f;
                if ((std::isfinite(flash_max_alpha) && flash_max_alpha > 1.0f) || v > 1.0f) {
                    const float denom = (std::max)(1.0f, std::isfinite(flash_max_alpha) ? flash_max_alpha : 255.0f);
                    return (std::clamp)(v / denom, 0.0f, 1.0f);
                }
                return (std::clamp)(v, 0.0f, 1.0f);
            };
            return (std::max)(normalize(overlay_alpha), normalize(screenshot_alpha));
        }();

        return end_time_active || (duration_active && alpha_norm > 0.02f);
    }

    static bool PassesVisibilityCheck(
        Memory& mem,
        uintptr_t client,
        uintptr_t pawn,
        const Vector3& local_eye,
        const Vector3& target_point,
        std::uint8_t hitbox_mode
    ) {
        bool cached_visible = false;
        if (runtime::threading::TryGetVisibilityCache(static_cast<std::uint64_t>(pawn), hitbox_mode, cached_visible)) {
            return cached_visible;
        }

        bool visible = false;
        if (!g_Config.settings.map_vis_check) {
            visible = IsVisible(mem, pawn);
        } else if (!std::isfinite(target_point.x) || !std::isfinite(target_point.y) || !std::isfinite(target_point.z)) {
            visible = IsVisible(mem, pawn);
        } else {
            MapVisibility::VisibilityQueryOptions q{};
            q.entity_id = static_cast<std::uint64_t>(pawn);
            q.hitbox_mode = hitbox_mode;
            q.frame_id = static_cast<std::uint64_t>(GetTickCount64());
            q.process_id = mem.process_id;
            q.high_importance = true;
            q.threat = 1.0f;
            q.allow_probabilistic = false;

            MapVisibility::VisibilityQueryStats stats{};
            const bool traced_visible = MapVisibility::QueryLineOfSight(mem, client, local_eye, target_point, q, &stats);
            if (stats.tier == MapVisibility::VisibilityTier::Fallback) {
                visible = IsVisible(mem, pawn);
            } else {
                visible = traced_visible;
            }
        }

        runtime::threading::PutVisibilityCache(static_cast<std::uint64_t>(pawn), hitbox_mode, visible);
        return visible;
    }

    static bool ReadBone(Memory& mem, uintptr_t pawn, int idx, const Vector3& pawn_origin, Vector3& out) {
        const uintptr_t node = mem.Read<uintptr_t>(pawn + schemas::C_BaseEntity::m_pGameSceneNode);
        if (!node) return false;

        const uintptr_t bone_candidates[] = {
            mem.Read<uintptr_t>(node + 0x1F0),
            mem.Read<uintptr_t>(node + 0x170 + 0x80),
            mem.Read<uintptr_t>(node + 0x160 + 0x80),
            mem.Read<uintptr_t>(node + 0x80 + 0x80)
        };
        const int strides[] = { 0x20, 0x30 };

        for (uintptr_t bones : bone_candidates) {
            if (!bones) continue;
            for (int stride : strides) {
                const BonePos bp = mem.Read<BonePos>(bones + static_cast<uintptr_t>(idx) * static_cast<uintptr_t>(stride));
                if (!std::isfinite(bp.x) || !std::isfinite(bp.y) || !std::isfinite(bp.z)) continue;
                if (bp.x == 0.0f && bp.y == 0.0f && bp.z == 0.0f) continue;

                const Vector3 point{ bp.x, bp.y, bp.z };
                const float dist = point.Distance(pawn_origin);
                if (!std::isfinite(dist) || dist < 1.0f || dist > 150.0f) continue;

                out = point;
                return true;
            }
        }
        return false;
    }

    struct PawnPostureInfo {
        bool crouched{ false };
        float eye_height{ 64.0f };
    };

    static PawnPostureInfo ReadPawnPosture(Memory& mem, uintptr_t pawn) {
        PawnPostureInfo info{};
        const uint32_t flags = mem.Read<uint32_t>(pawn + schemas::C_BaseEntity::m_fFlags);
        const bool crouch_flag = (flags & (1u << 1)) != 0; // FL_DUCKING
        const Vector3 vo = mem.Read<Vector3>(pawn + schemas::C_BaseModelEntity::m_vecViewOffset);
        const bool vo_valid = std::isfinite(vo.z) && vo.z > 30.0f && vo.z < 90.0f;

        if (vo_valid) {
            info.eye_height = vo.z;
        } else {
            info.eye_height = crouch_flag ? 46.0f : 64.0f;
        }

        const bool crouch_vo = vo_valid && vo.z < 58.0f;
        info.crouched = crouch_flag || crouch_vo;

        if (info.crouched && info.eye_height > 58.0f) {
            info.eye_height = 46.0f;
        } else if (!info.crouched && info.eye_height < 50.0f) {
            info.eye_height = 64.0f;
        }
        return info;
    }

    static Vector3 ReadEyePosition(Memory& mem, uintptr_t pawn) {
        const Vector3 origin = mem.Read<Vector3>(pawn + schemas::C_BaseEntity::m_vOldOrigin);
        if (!std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z)) {
            return {};
        }

        const PawnPostureInfo posture = ReadPawnPosture(mem, pawn);
        const Vector3 vo = mem.Read<Vector3>(pawn + schemas::C_BaseModelEntity::m_vecViewOffset);
        const bool vo_xy_valid = std::isfinite(vo.x) && std::isfinite(vo.y) && std::fabs(vo.x) < 8.0f && std::fabs(vo.y) < 8.0f;

        return {
            origin.x + (vo_xy_valid ? vo.x : 0.0f),
            origin.y + (vo_xy_valid ? vo.y : 0.0f),
            origin.z + posture.eye_height
        };
    }

    static bool IsReasonableHitboxPoint(const Vector3& pawn_origin, int hitbox_mode, const Vector3& point, bool crouched) {
        const float dz = point.z - pawn_origin.z;
        const float dx = point.x - pawn_origin.x;
        const float dy = point.y - pawn_origin.y;
        const float horizontal = std::sqrt(dx * dx + dy * dy);
        const float expected_stand[] = { 72.0f, 64.0f, 52.0f, 40.0f, 28.0f };
        const float expected_crouch[] = { 56.0f, 48.0f, 38.0f, 30.0f, 20.0f };
        const float tol[] = { 24.0f, 22.0f, 21.0f, 19.0f, 21.0f };
        const float horiz[] = { 24.0f, 24.0f, 30.0f, 32.0f, 44.0f };

        const int mode = (std::clamp)(hitbox_mode, 0, 4);
        const float expected = crouched ? expected_crouch[mode] : expected_stand[mode];
        if (std::fabs(dz - expected) > tol[mode]) {
            return false;
        }
        return horizontal <= horiz[mode];
    }

    static Vector3 CalcAimAngles(const Vector3& src, const Vector3& dst) {
        const Vector3 delta{ dst.x - src.x, dst.y - src.y, dst.z - src.z };
        const float hyp = std::sqrt(delta.x * delta.x + delta.y * delta.y);
        Vector3 ang{};
        ang.x = -std::atan2(delta.z, hyp) * 57.2957795131f;
        ang.y = std::atan2(delta.y, delta.x) * 57.2957795131f;
        ang.z = 0.0f;
        ang.x = ClampPitch(ang.x);
        ang.y = NormalizeYaw(ang.y);
        return ang;
    }

    static bool ResolveHitboxPoint(Memory& mem, uintptr_t pawn, int hitbox_mode, Vector3& out_point) {
        struct TargetPointSpec {
            int bone_a;
            int bone_b; // -1 => use single bone
        };

        static constexpr TargetPointSpec k_head_points[] = { {6, 5}, {6, -1} };
        static constexpr TargetPointSpec k_neck_points[] = { {5, 4}, {5, -1} };
        static constexpr TargetPointSpec k_chest_points[] = { {4, 3}, {5, 4}, {4, -1} };
        static constexpr TargetPointSpec k_pelvis_points[] = { {0, 1}, {0, -1} };
        static constexpr TargetPointSpec k_legs_points[] = { {23, 24}, {26, 27}, {23, -1}, {26, -1} };

        const TargetPointSpec* points = nullptr;
        size_t point_count = 0;
        float fallback_z = 52.0f;

        switch ((std::clamp)(hitbox_mode, 0, 4)) {
        case 0: points = k_head_points; point_count = std::size(k_head_points); fallback_z = 72.0f; break;
        case 1: points = k_neck_points; point_count = std::size(k_neck_points); fallback_z = 64.0f; break;
        case 2: points = k_chest_points; point_count = std::size(k_chest_points); fallback_z = 52.0f; break;
        case 3: points = k_pelvis_points; point_count = std::size(k_pelvis_points); fallback_z = 40.0f; break;
        case 4: points = k_legs_points; point_count = std::size(k_legs_points); fallback_z = 28.0f; break;
        }

        const Vector3 origin = mem.Read<Vector3>(pawn + schemas::C_BaseEntity::m_vOldOrigin);
        if (!std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z)) {
            return false;
        }
        const PawnPostureInfo posture = ReadPawnPosture(mem, pawn);
        const bool crouched = posture.crouched;
        if (crouched) {
            switch ((std::clamp)(hitbox_mode, 0, 4)) {
            case 0: fallback_z = 60.0f; break;
            case 1: fallback_z = 52.0f; break;
            case 2: fallback_z = 40.0f; break;
            case 3: fallback_z = 30.0f; break;
            case 4: fallback_z = 20.0f; break;
            }
        }

        for (size_t i = 0; i < point_count; ++i) {
            Vector3 a{};
            if (!ReadBone(mem, pawn, points[i].bone_a, origin, a)) {
                continue;
            }

            Vector3 point = a;
            if (points[i].bone_b >= 0) {
                Vector3 b{};
                if (!ReadBone(mem, pawn, points[i].bone_b, origin, b)) {
                    continue;
                }
                point = { (a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f };
            }

            if (!IsReasonableHitboxPoint(origin, hitbox_mode, point, crouched)) {
                continue;
            }

            out_point = point;
            return true;
        }

        out_point = { origin.x, origin.y, origin.z + fallback_z };
        return true;
    }

    static bool BuildLocalFrameCache(Memory& mem, uintptr_t client, LocalFrameCache& out) {
        static LocalFrameCache cache{};
        static std::uint16_t last_valid_weapon_id = 0;
        const ULONGLONG now_ms = GetTickCount64();
        if (cache.valid
            && cache.process_id == mem.process_id
            && cache.client == client
            && cache.tick_ms == now_ms) {
            out = cache;
            return out.valid;
        }

        LocalFrameCache next{};
        next.process_id = mem.process_id;
        next.client = client;
        next.tick_ms = now_ms;
        next.local_pawn = mem.Read<uintptr_t>(client + offsets::dwLocalPlayerPawn);
        if (!next.local_pawn) {
            cache = next;
            out = cache;
            return false;
        }
        next.weapon_id = combat_utils::ReadLocalWeaponId(mem, client, next.local_pawn);
        if (next.weapon_id != 0) {
            last_valid_weapon_id = next.weapon_id;
        } else if (last_valid_weapon_id != 0) {
            next.weapon_id = last_valid_weapon_id;
        }
        next.weapon_group = combat_utils::WeaponGroupFromId(next.weapon_id);
        if (next.weapon_group == 0 && last_valid_weapon_id != 0) {
            next.weapon_group = combat_utils::WeaponGroupFromId(last_valid_weapon_id);
        }
        next.valid = true;
        cache = next;
        out = cache;
        return true;
    }

    static const settings::combat::aimbot& ResolveAimbotConfigForWeaponGroup(int weapon_group) {
        const auto& groups = settings::g_combat.groups;
        const auto& global_cfg = groups[0].aimbot;
        const int group_index = (std::clamp)(weapon_group, 0, static_cast<int>(groups.size()) - 1);
        if (group_index > 0) {
            const auto& group_cfg = groups[group_index].aimbot;
            if (group_cfg.enabled) {
                return group_cfg;
            }
        }
        return global_cfg;
    }

    static int ResolveHitboxMode(const settings::combat::aimbot& cfg) {
        int mask = 0;
        if ((cfg.hitbox_mask & k_hitbox_bitmask_flag) != 0) {
            mask = (cfg.hitbox_mask & 0x1F);
        } else {
            const int idx = (std::clamp)(cfg.hitbox_mask, 0, k_hitbox_count - 1);
            mask = (1 << idx);
        }
        if (cfg.head_only) {
            mask |= (1 << 0);
        }
        if (mask == 0) {
            mask = (1 << 2); // chest default
        }
        return mask;
    }

    static bool ResolveBestHitboxPoint(
        Memory& mem,
        uintptr_t pawn,
        int hitbox_mask,
        const Vector3& local_eye,
        float cur_pitch,
        float cur_yaw,
        Vector3& out_point,
        Vector3& out_angles,
        float& out_fov,
        int* out_hitbox_mode = nullptr
    ) {
        bool found = false;
        float best_fov = 9999.0f;
        Vector3 best_point{};
        Vector3 best_angles{};
        int best_mode = 2;

        for (int mode = 0; mode < k_hitbox_count; ++mode) {
            if ((hitbox_mask & (1 << mode)) == 0) {
                continue;
            }

            Vector3 point{};
            if (!ResolveHitboxPoint(mem, pawn, mode, point)) {
                continue;
            }

            const Vector3 want = CalcAimAngles(local_eye, point);
            const float dp = want.x - cur_pitch;
            const float dy = NormalizeYaw(want.y - cur_yaw);
            const float fov = std::sqrt(dp * dp + dy * dy);
            if (!found || fov < best_fov) {
                found = true;
                best_fov = fov;
                best_point = point;
                best_angles = want;
                best_mode = mode;
            }
        }

        if (!found) {
            return false;
        }

        out_point = best_point;
        out_angles = best_angles;
        out_fov = best_fov;
        if (out_hitbox_mode) {
            *out_hitbox_mode = best_mode;
        }
        return true;
    }

    static bool IsValidEnemyPawn(Memory& mem, uintptr_t pawn, uintptr_t local_pawn, int local_team, bool enforce_enemy_team) {
        if (!pawn || pawn == local_pawn) return false;
        const int hp = mem.Read<int>(pawn + schemas::C_BaseEntity::m_iHealth);
        if (hp <= 0 || hp > 100) return false;
        if (enforce_enemy_team) {
            const int team = mem.Read<int>(pawn + schemas::C_BaseEntity::m_iTeamNum);
            if (team == local_team) return false;
        }
        return true;
    }

    static float ToMeters(float game_units) {
        return game_units / 39.3701f;
    }

    static long QuantizeStep(float v) {
        long q = static_cast<long>(std::lround(v));
        if (q == 0 && std::fabs(v) > 0.12f) {
            q = (v > 0.0f) ? 1L : -1L;
        }
        return q;
    }

    static void MoveMouseRelative(long dx, long dy) {
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dx = dx;
        in.mi.dy = dy;
        in.mi.dwFlags = MOUSEEVENTF_MOVE;
        SendInput(1, &in, sizeof(INPUT));
    }

    static bool ReadRecoilState(Memory& mem, uintptr_t local_pawn, int& out_shots_fired, Vector3& out_punch) {
        out_shots_fired = 0;
        out_punch = {};
        if (!local_pawn) {
            return false;
        }

        const int shots = mem.Read<int>(local_pawn + schemas::C_CSPlayerPawn::m_iShotsFired);
        const Vector3 punch = mem.Read<Vector3>(local_pawn + schemas::C_CSPlayerPawn::m_aimPunchAngle);
        if (!std::isfinite(punch.x) || !std::isfinite(punch.y)) {
            return false;
        }

        out_shots_fired = (std::max)(0, shots);
        out_punch = punch;
        return true;
    }

    static void DrawAimbotFovCircle(const settings::combat::aimbot& cfg) {
        if (!cfg.draw_fov) {
            return;
        }

        auto [screen_w, screen_h] = draw::get_display_size();
        if (screen_w <= 0 || screen_h <= 0) {
            screen_w = (std::max)(1, GetSystemMetrics(SM_CXSCREEN));
            screen_h = (std::max)(1, GetSystemMetrics(SM_CYSCREEN));
        }

        const float cx = static_cast<float>(screen_w) * 0.5f;
        const float cy = static_cast<float>(screen_h) * 0.5f;
        const float fov_deg = (std::clamp)(static_cast<float>(cfg.fov), 0.1f, 30.0f);
        const float fov_rad = fov_deg * 0.01745329251f;
        const float radius = (std::clamp)(
            std::tan(fov_rad) * static_cast<float>((std::min)(screen_w, screen_h)) * 0.5f,
            4.0f,
            static_cast<float>((std::min)(screen_w, screen_h)) * 0.49f
        );

        draw::circle(cx, cy, radius, cfg.fov_color, 84, 1.5f);
    }
}

void Aimbot::Run(Memory& mem, uintptr_t client) {
    static AimState s{};
    const auto reset_aim_state = [&]() {
        s.locked_pawn = 0;
        s.has_last_sample = false;
        s.filter_initialized = false;
        s.has_last_punch = false;
    };

    LocalFrameCache local_cache{};
    if (!BuildLocalFrameCache(mem, client, local_cache) || !local_cache.local_pawn) return;
    const uintptr_t local_pawn = local_cache.local_pawn;

    const auto& cfg = ResolveAimbotConfigForWeaponGroup(local_cache.weapon_group);

    if (g_Config.menu_open || IsInGameMenuLikelyOpen(mem.process_id)) {
        reset_aim_state();
        return;
    }

    if (!cfg.enabled) {
        reset_aim_state();
        return;
    }

    if (cfg.key != 0 && !KeyHeld(cfg.key)) {
        reset_aim_state();
        return;
    }

    if (cfg.flash_check && IsLocalFlashed(mem, client, local_pawn)) {
        s.has_last_sample = false;
        s.filter_initialized = false;
        s.has_last_punch = false;
        return;
    }

    const uintptr_t entity_list = mem.Read<uintptr_t>(client + offsets::dwEntityList);
    if (!entity_list) return;
    static EntityLayout s_layout{ offsets::entity_list_entry, offsets::entity_list_controller_stride };
    static DWORD s_layout_process_id = 0;
    static uintptr_t s_layout_entity_list = 0;
    static uintptr_t s_layout_local_pawn = 0;
    static ULONGLONG s_layout_last_tick = 0;

    const ULONGLONG now = GetTickCount64();
    if (s_layout_process_id != mem.process_id
        || s_layout_entity_list != entity_list
        || s_layout_local_pawn != local_pawn
        || (now - s_layout_last_tick) > 1000ULL) {
        s_layout = SelectBestLayout(mem, entity_list, local_pawn);
        s_layout_process_id = mem.process_id;
        s_layout_entity_list = entity_list;
        s_layout_local_pawn = local_pawn;
        s_layout_last_tick = now;
    }

    const bool is_scoped = IsScoped(mem, local_pawn);
    const bool enforce_enemy_team = g_Config.misc.team_check && !cfg.teammates;
    const int movement_type = (std::clamp)(cfg.type, 0, 2);
    const float speed_mul = (std::clamp)(static_cast<float>(cfg.speed) / 50.0f, 0.10f, 3.00f);
    const float max_distance_m = (std::clamp)(cfg.max_distance_m, 5.0f, 300.0f);

    const Vector3 local_eye = ReadEyePosition(mem, local_pawn);
    const Vector3 current = mem.Read<Vector3>(client + offsets::dwViewAngles);
    const Vector3 local_origin = mem.Read<Vector3>(local_pawn + schemas::C_BaseEntity::m_vOldOrigin);
    runtime::threading::BeginVisibilityCacheFrame(
        static_cast<std::uint64_t>(GetTickCount64()),
        mem.process_id,
        local_origin,
        current
    );
    const float cur_pitch = ClampPitch(current.x);
    const float cur_yaw = NormalizeYaw(current.y);
    const bool spraying_now = IsSpraying();
    int shots_fired = 0;
    Vector3 aim_punch{};
    const bool have_recoil_state = ReadRecoilState(mem, local_pawn, shots_fired, aim_punch);

    if (s.has_last_sample) {
        const float observed_dp = cur_pitch - s.last_pitch;
        const float observed_dy = NormalizeYaw(cur_yaw - s.last_yaw);
        const float expected_dy = static_cast<float>(s.last_cmd_x) * s.last_yaw_scale_used;
        const float expected_dp = static_cast<float>(s.last_cmd_y) * s.last_pitch_scale_used;
        float residual_dy = NormalizeYaw(observed_dy - expected_dy);
        float residual_dp = observed_dp - expected_dp;
        residual_dy = (std::clamp)(residual_dy, -12.0f, 12.0f);
        residual_dp = (std::clamp)(residual_dp, -12.0f, 12.0f);

        if (cfg.rcs && s.last_spraying) {
            // Fast + stable recoil estimate: keep an immediate term and a smoothed term.
            constexpr float k_rcs_alpha = 0.68f;
            s.rcs_est_yaw += (residual_dy - s.rcs_est_yaw) * k_rcs_alpha;
            s.rcs_est_pitch += (residual_dp - s.rcs_est_pitch) * k_rcs_alpha;
            s.rcs_est_yaw = (std::clamp)(s.rcs_est_yaw, -12.0f, 12.0f);
            s.rcs_est_pitch = (std::clamp)(s.rcs_est_pitch, -12.0f, 12.0f);
            s.rcs_inst_yaw = residual_dy;
            s.rcs_inst_pitch = residual_dp;
        } else {
            s.rcs_est_yaw *= 0.72f;
            s.rcs_est_pitch *= 0.72f;
            s.rcs_inst_yaw = 0.0f;
            s.rcs_inst_pitch = 0.0f;
        }

        // Calibrate mouse-angle scale only when recoil is not actively polluting samples.
        if (s.last_cmd_x != 0 && !s.last_spraying) {
            const float sample = observed_dy / static_cast<float>(s.last_cmd_x);
            const float abs_sample = std::fabs(sample);
            if (std::isfinite(abs_sample) && abs_sample >= 0.002f && abs_sample <= 0.30f) {
                s.yaw_sign = (sample < 0.0f) ? -1 : 1;
                s.yaw_deg_per_count = (std::clamp)(s.yaw_deg_per_count * 0.90f + abs_sample * 0.10f, 0.002f, 0.30f);
            }
        }
        if (s.last_cmd_y != 0 && !s.last_spraying) {
            const float sample = observed_dp / static_cast<float>(s.last_cmd_y);
            const float abs_sample = std::fabs(sample);
            if (std::isfinite(abs_sample) && abs_sample >= 0.002f && abs_sample <= 0.30f) {
                s.pitch_sign = (sample < 0.0f) ? -1 : 1;
                s.pitch_deg_per_count = (std::clamp)(s.pitch_deg_per_count * 0.90f + abs_sample * 0.10f, 0.002f, 0.30f);
            }
        }
    }
    if (!cfg.rcs) {
        s.rcs_est_yaw = 0.0f;
        s.rcs_est_pitch = 0.0f;
        s.rcs_inst_yaw = 0.0f;
        s.rcs_inst_pitch = 0.0f;
        s.has_last_punch = false;
    }

    const auto finish_frame = [&](long cmd_x, long cmd_y, float used_yaw_scale, float used_pitch_scale, bool spraying_state) {
        s.last_pitch = cur_pitch;
        s.last_yaw = cur_yaw;
        s.last_cmd_x = cmd_x;
        s.last_cmd_y = cmd_y;
        s.last_yaw_scale_used = used_yaw_scale;
        s.last_pitch_scale_used = used_pitch_scale;
        s.last_spraying = spraying_state;
        s.has_last_sample = true;
    };
    const float base_yaw_scale = (std::max)(0.002f, s.yaw_deg_per_count) * static_cast<float>(s.yaw_sign);
    const float base_pitch_scale = (std::max)(0.002f, s.pitch_deg_per_count) * static_cast<float>(s.pitch_sign);
    const auto apply_standalone_rcs = [&]() -> bool {
        if (!cfg.rcs || !cfg.rcs_standalone) {
            return false;
        }
        const bool spraying = spraying_now || (have_recoil_state && shots_fired > 0);
        if (!spraying) {
            s.has_last_punch = false;
            s.last_punch_pitch = 0.0f;
            s.last_punch_yaw = 0.0f;
            return false;
        }

        const float rcs_strength = (std::clamp)(static_cast<float>(cfg.rcs_strength), 0.0f, 200.0f) * 0.01f;
        float corr_pitch = 0.0f;
        float corr_yaw = 0.0f;
        if (have_recoil_state && shots_fired > 0) {
            constexpr float k_punch_to_view_scale = 2.0f;
            const float punch_pitch = aim_punch.x * k_punch_to_view_scale;
            const float punch_yaw = aim_punch.y * k_punch_to_view_scale;

            // Standalone RCS applies mouse deltas, so compensate punch delta (not full punch each frame)
            // to avoid cumulative over-pull during long sprays.
            if (s.has_last_punch && shots_fired > 1) {
                corr_pitch = (aim_punch.x - s.last_punch_pitch) * k_punch_to_view_scale;
                corr_yaw = NormalizeYaw((aim_punch.y - s.last_punch_yaw) * k_punch_to_view_scale);
            } else {
                corr_pitch = punch_pitch;
                corr_yaw = punch_yaw;
            }
        } else {
            corr_pitch = s.rcs_est_pitch * 0.55f + s.rcs_inst_pitch * 0.95f;
            corr_yaw = s.rcs_est_yaw * 0.55f + s.rcs_inst_yaw * 0.95f;
        }

        float dp_only = -corr_pitch * rcs_strength;
        float dy_only = NormalizeYaw(-corr_yaw * rcs_strength);
        const float smoothing = (std::max)(2.0f, static_cast<float>((std::clamp)(cfg.smoothing, 5, 100)) * 0.60f);
        float mx_f = (dy_only / smoothing) / base_yaw_scale;
        float my_f = (dp_only / smoothing) / base_pitch_scale;
        mx_f = (std::clamp)(mx_f, -92.0f, 92.0f);
        my_f = (std::clamp)(my_f, -92.0f, 92.0f);
        const long mx = QuantizeStep(mx_f);
        const long my = QuantizeStep(my_f);
        if (mx != 0 || my != 0) {
            MoveMouseRelative(mx, my);
        }
        if (have_recoil_state && shots_fired > 0) {
            s.last_punch_pitch = aim_punch.x;
            s.last_punch_yaw = aim_punch.y;
            s.has_last_punch = true;
        } else {
            s.has_last_punch = false;
            s.last_punch_pitch = 0.0f;
            s.last_punch_yaw = 0.0f;
        }
        finish_frame(mx, my, base_yaw_scale, base_pitch_scale, spraying_now);
        return true;
    };

    const int local_team = mem.Read<int>(local_pawn + schemas::C_BaseEntity::m_iTeamNum);
    std::array<uintptr_t, 65> controller_slice{};
    const bool have_controller_slice = TryReadEntityPointerSlice(mem, entity_list, s_layout, 1, 64, controller_slice);
    const int hitbox_mask = ResolveHitboxMode(cfg);
    const auto visibility_mode_from_hitbox = [](int hitbox_mode) -> std::uint8_t {
        const int clamped = (std::clamp)(hitbox_mode, 0, 4);
        return static_cast<std::uint8_t>(clamped);
    };
    float max_fov = (std::clamp)(static_cast<float>(cfg.fov), 0.1f, 30.0f);
    if (cfg.dynamic_fov && is_scoped) {
        max_fov = (std::clamp)(max_fov + static_cast<float>(cfg.dynamic_fov_bonus), 0.1f, 30.0f);
    }
    const bool aimbot_scope_blocked = cfg.scoped_only && !is_scoped;
    const auto metric_for_target = [&](float fov, float distance_m) -> float {
        return (cfg.target_selection == 1) ? distance_m : fov;
    };

    TargetInfo best{};
    if (!aimbot_scope_blocked) {
        perf::ScopeTimer visibility_timer(perf::Section::CombatVisibilityCache);
        if (s.locked_pawn && now <= s.lock_until_ms) {
            if (IsValidEnemyPawn(mem, s.locked_pawn, local_pawn, local_team, enforce_enemy_team)) {
                Vector3 point{};
                Vector3 want{};
                float fov = 9999.0f;
                int hitbox_mode = 2;
                if (ResolveBestHitboxPoint(mem, s.locked_pawn, hitbox_mask, local_eye, cur_pitch, cur_yaw, point, want, fov, &hitbox_mode)
                    && (!cfg.visible_only || PassesVisibilityCheck(mem, client, s.locked_pawn, local_eye, point, visibility_mode_from_hitbox(hitbox_mode)))
                    && fov <= max_fov * 1.25f) {
                    const float distance_m = ToMeters(local_eye.Distance(point));
                    if (distance_m <= max_distance_m) {
                        best.pawn = s.locked_pawn;
                        best.point = point;
                        best.angles = want;
                        best.fov = fov;
                        best.distance_m = distance_m;
                        best.metric = metric_for_target(fov, distance_m);
                    }
                }
            }
        }

        for (int visibility_pass = 0; visibility_pass < 2; ++visibility_pass) {
            const bool enforce_visible = cfg.visible_only && visibility_pass == 0;

            for (int i = 1; i <= 64; ++i) {
                const uintptr_t controller = have_controller_slice
                    ? controller_slice[static_cast<std::size_t>(i)]
                    : GetEntityByIndex(mem, entity_list, s_layout.entry_off, s_layout.stride, i);
                if (!controller) continue;

                const uint32_t pawn_handle = mem.Read<uint32_t>(controller + schemas::CCSPlayerController::m_hPlayerPawn);
                if (!pawn_handle) continue;

                const uintptr_t pawn = ResolveEntityFromHandle(mem, entity_list, s_layout, pawn_handle);
                if (!IsValidEnemyPawn(mem, pawn, local_pawn, local_team, enforce_enemy_team)) continue;
                Vector3 point{};
                Vector3 want{};
                float fov = 9999.0f;
                int hitbox_mode = 2;
                if (!ResolveBestHitboxPoint(mem, pawn, hitbox_mask, local_eye, cur_pitch, cur_yaw, point, want, fov, &hitbox_mode)) continue;
                if (enforce_visible && !PassesVisibilityCheck(mem, client, pawn, local_eye, point, visibility_mode_from_hitbox(hitbox_mode))) continue;

                if (cfg.predictive) {
                    const Vector3 vel = mem.Read<Vector3>(pawn + schemas::C_BaseEntity::m_vecVelocity);
                    const float dist = local_eye.Distance(point);
                    const float time_to_hit = (std::clamp)(dist / 30000.0f, 0.0f, 0.25f);
                    want = CalcAimAngles(local_eye, point + vel * time_to_hit);
                    const float dp = want.x - cur_pitch;
                    const float dy = NormalizeYaw(want.y - cur_yaw);
                    fov = std::sqrt(dp * dp + dy * dy);
                }
                if (fov > max_fov) continue;
                const float distance_m = ToMeters(local_eye.Distance(point));
                if (distance_m > max_distance_m) continue;
                const float metric = metric_for_target(fov, distance_m);

                bool should_replace = false;
                if (!best.pawn) {
                    should_replace = true;
                } else if (cfg.sticky && best.pawn == s.locked_pawn && pawn != s.locked_pawn) {
                    should_replace = metric < best.metric * 0.60f;
                } else {
                    should_replace = metric < best.metric;
                }

                if (should_replace) {
                    best.pawn = pawn;
                    best.point = point;
                    best.angles = want;
                    best.fov = fov;
                    best.distance_m = distance_m;
                    best.metric = metric;
                }
            }

            // With visible-only enabled, never fall back to a non-visible selection pass.
            if (best.pawn || cfg.visible_only) {
                break;
            }
        }
    }

    if (!best.pawn) {
        s.locked_pawn = 0;
        s.first_seen_ms = 0;
        if (apply_standalone_rcs()) {
            return;
        }
        finish_frame(0, 0, base_yaw_scale, base_pitch_scale, spraying_now);
        return;
    }

    if (s.locked_pawn != best.pawn) {
        s.locked_pawn = best.pawn;
        s.first_seen_ms = now;
    }
    const ULONGLONG lock_ms = static_cast<ULONGLONG>((std::clamp)(cfg.max_lock_time_ms, 50, 2000));
    s.lock_until_ms = now + lock_ms;

    const int reaction_delay_ms = (std::clamp)(cfg.reaction_delay_ms, 0, 1000);
    if ((now - s.first_seen_ms) < static_cast<ULONGLONG>(reaction_delay_ms)) {
        finish_frame(0, 0, base_yaw_scale, base_pitch_scale, spraying_now);
        return;
    }

    float dp = best.angles.x - cur_pitch;
    float dy = NormalizeYaw(best.angles.y - cur_yaw);
    const bool spraying = spraying_now || (have_recoil_state && shots_fired > 0);
    const float deadzone = (std::clamp)(static_cast<float>(cfg.deadzone), 0.0f, (std::max)(0.0f, max_fov - 0.05f));
    if (best.fov <= deadzone) {
        finish_frame(0, 0, base_yaw_scale, base_pitch_scale, spraying_now);
        return;
    }

    if (cfg.rcs && spraying) {
        const float rcs_strength = (std::clamp)(static_cast<float>(cfg.rcs_strength), 0.0f, 200.0f) * 0.01f;
        if (have_recoil_state && shots_fired > 0) {
            // Primary compensation path: direct punch compensation catches up instantly during spray.
            constexpr float k_punch_to_view_scale = 2.0f;
            dp -= aim_punch.x * k_punch_to_view_scale * rcs_strength;
            dy = NormalizeYaw(dy - aim_punch.y * k_punch_to_view_scale * rcs_strength);

            // Add delta term to reduce one-frame lag on fast spray transitions.
            if (s.has_last_punch) {
                const float delta_pitch = (aim_punch.x - s.last_punch_pitch) * k_punch_to_view_scale;
                const float delta_yaw = NormalizeYaw((aim_punch.y - s.last_punch_yaw) * k_punch_to_view_scale);
                dp -= delta_pitch * rcs_strength * 0.85f;
                dy = NormalizeYaw(dy - delta_yaw * rcs_strength * 0.85f);
            }
        } else {
            // Fallback estimator if punch netvar is unavailable.
            const float comp_pitch = s.rcs_est_pitch * 0.55f + s.rcs_inst_pitch * 0.95f;
            const float comp_yaw = s.rcs_est_yaw * 0.55f + s.rcs_inst_yaw * 0.95f;
            dp -= comp_pitch * rcs_strength;
            dy = NormalizeYaw(dy - comp_yaw * rcs_strength);
        }
    }

    if (cfg.humanization) {
        const float spray_noise_scale = spraying ? 0.35f : 1.0f;
        const float r = (std::max)(0.0f, cfg.overaim) * 0.02f * spray_noise_scale;
        const float c = (std::clamp)(cfg.curve_randomness, 0.0f, 2.0f);
        const float noise_x = (static_cast<float>(std::rand() % 1000) / 999.0f - 0.5f) * 2.0f * r * c;
        const float noise_y = (static_cast<float>(std::rand() % 1000) / 999.0f - 0.5f) * 2.0f * r * c;
        dy = NormalizeYaw(dy + noise_x);
        dp += noise_y;
    }

    if (std::fabs(dp) < 0.06f && std::fabs(dy) < 0.06f) {
        finish_frame(0, 0, base_yaw_scale, base_pitch_scale, spraying_now);
        return;
    }

    const float base_smoothing = static_cast<float>((std::clamp)(cfg.smoothing, 5, 100));
    // While spraying, reduce smoothing to let RCS keep pace with punch growth.
    const float spray_smoothing_mul = spraying ? 0.58f : 1.0f;
    const float smoothing = base_smoothing * spray_smoothing_mul;
    const float fov_norm = (max_fov > 0.001f) ? (std::clamp)(best.fov / max_fov, 0.0f, 1.0f) : 0.0f;
    float response_scale = 1.0f;
    if (movement_type == 1) {
        response_scale = 1.0f; // linear
    } else if (movement_type == 2) {
        response_scale = 0.50f + std::sqrt(fov_norm) * 1.40f; // curve
    } else {
        response_scale = 0.35f + (fov_norm * fov_norm) * 1.85f; // exponential
    }
    response_scale *= speed_mul;

    const float raw_step_pitch = (dp / smoothing) * response_scale;
    const float raw_step_yaw = (dy / smoothing) * response_scale;

    const float filter_alpha = spraying ? 0.72f : 0.55f;
    if (!s.filter_initialized) {
        s.filtered_step_pitch = raw_step_pitch;
        s.filtered_step_yaw = raw_step_yaw;
        s.filter_initialized = true;
    } else {
        s.filtered_step_pitch += (raw_step_pitch - s.filtered_step_pitch) * filter_alpha;
        s.filtered_step_yaw += (raw_step_yaw - s.filtered_step_yaw) * filter_alpha;
    }

    const float step_pitch = s.filtered_step_pitch;
    const float step_yaw = s.filtered_step_yaw;

    const float yaw_scale = (std::max)(0.002f, s.yaw_deg_per_count) * static_cast<float>(s.yaw_sign);
    const float pitch_scale = (std::max)(0.002f, s.pitch_deg_per_count) * static_cast<float>(s.pitch_sign);

    float mx_f = step_yaw / yaw_scale;
    float my_f = step_pitch / pitch_scale;

    const float spray_cap = spraying ? 92.0f : 24.0f;
    mx_f = (std::clamp)(mx_f, -spray_cap, spray_cap);
    my_f = (std::clamp)(my_f, -spray_cap, spray_cap);

    const long mx = QuantizeStep(mx_f);
    const long my = QuantizeStep(my_f);
    if (mx != 0 || my != 0) {
        MoveMouseRelative(mx, my);
    }
    if (have_recoil_state && shots_fired > 0) {
        s.last_punch_pitch = aim_punch.x;
        s.last_punch_yaw = aim_punch.y;
        s.has_last_punch = true;
    } else {
        s.has_last_punch = false;
        s.last_punch_pitch = 0.0f;
        s.last_punch_yaw = 0.0f;
    }
    finish_frame(mx, my, yaw_scale, pitch_scale, spraying_now);
}

void Aimbot::Render(Memory& mem, uintptr_t client) {
    LocalFrameCache local_cache{};
    if (!BuildLocalFrameCache(mem, client, local_cache) || !local_cache.local_pawn) {
        return;
    }

    const auto& cfg = ResolveAimbotConfigForWeaponGroup(local_cache.weapon_group);

    settings::combat::aimbot draw_cfg = cfg;
    if (draw_cfg.dynamic_fov && IsScoped(mem, local_cache.local_pawn)) {
        draw_cfg.fov = (std::clamp)(draw_cfg.fov + draw_cfg.dynamic_fov_bonus, 1, 30);
    }
    DrawAimbotFovCircle(draw_cfg);
}
