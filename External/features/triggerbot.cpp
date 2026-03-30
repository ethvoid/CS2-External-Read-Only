#include "triggerbot.h"
#include "combat_utils.h"
#include "map_visibility.h"
#include "../sdk/config.h"
#include "../sdk/offsets.h"
#include "../sdk/perf_profiler.h"
#include "../sdk/structs.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <windows.h>

namespace {
    using namespace combat_utils;








    static bool ResolveBestHitboxPoint(
        Memory& mem,
        uintptr_t pawn,
        int hitbox_mask,
        const Vector3& local_eye,
        float cur_pitch,
        float cur_yaw,
        Vector3& out_point,
        float& out_fov,
        int& out_mode
    ) {
        bool found = false;
        float best_fov = 9999.0f;
        Vector3 best_point{};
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
                best_mode = mode;
            }
        }

        if (!found) {
            return false;
        }

        out_point = best_point;
        out_fov = best_fov;
        out_mode = best_mode;
        return true;
    }


    static void FireShot() {
        INPUT in[2]{};
        in[0].type = INPUT_MOUSE;
        in[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        in[1].type = INPUT_MOUSE;
        in[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
        SendInput(2, in, sizeof(INPUT));
    }

    static const settings::combat::triggerbot& ResolveTriggerbotConfigForWeaponGroup(int weapon_group) {
        const auto& groups = settings::g_combat.groups;
        const auto& global_cfg = groups[0].triggerbot;
        const int group_index = (std::clamp)(weapon_group, 0, static_cast<int>(groups.size()) - 1);
        if (group_index > 0) {
            const auto& group_cfg = groups[group_index].triggerbot;
            if (group_cfg.enabled) {
                return group_cfg;
            }
        }
        return global_cfg;
    }
}

void Triggerbot::Run(Memory& mem, uintptr_t client) {
    static ULONGLONG next_fire_time = 0;
    static uintptr_t last_target = 0;
    static ULONGLONG target_seen_time = 0;
    static uintptr_t burst_target = 0;
    static int burst_shots = 0;

    const auto reset_target_state = [&]() {
        last_target = 0;
        target_seen_time = 0;
        burst_target = 0;
        burst_shots = 0;
        next_fire_time = 0;
    };

    const uintptr_t local_pawn = mem.Read<uintptr_t>(client + offsets::dwLocalPlayerPawn);
    if (!local_pawn) return;

    const int weapon_group = WeaponGroupFromId(ReadLocalWeaponId(mem, client, local_pawn));
    const auto& cfg = ResolveTriggerbotConfigForWeaponGroup(weapon_group);

    if (!cfg.enabled) {
        reset_target_state();
        return;
    }
    if (cfg.key != 0 && !KeyHeld(cfg.key)) {
        reset_target_state();
        return;
    }

    const ULONGLONG now = GetTickCount64();
    if (now < next_fire_time) return;

    if (cfg.flash_check && IsLocalPlayerFlashed(mem, client, local_pawn)) {
        return;
    }

    const uintptr_t entity_list = mem.Read<uintptr_t>(client + offsets::dwEntityList);
    if (!entity_list) return;
    static EntityLayout s_layout{ offsets::entity_list_entry, offsets::entity_list_controller_stride };
    static uintptr_t s_layout_entity_list = 0;
    static uintptr_t s_layout_local_pawn = 0;
    static ULONGLONG s_layout_last_tick = 0;

    if (s_layout_entity_list != entity_list
        || s_layout_local_pawn != local_pawn
        || (now - s_layout_last_tick) > 1000ULL) {
        s_layout = SelectBestLayout(mem, entity_list, local_pawn);
        s_layout_entity_list = entity_list;
        s_layout_local_pawn = local_pawn;
        s_layout_last_tick = now;
    }

    const int crosshair_index = mem.Read<int>(local_pawn + schemas::C_CSPlayerPawn::m_iIDEntIndex);
    if (crosshair_index <= 0 || crosshair_index > 2048) {
        reset_target_state();
        return;
    }

    const uintptr_t target = GetEntityByIndex(mem, entity_list, s_layout.entry_off, s_layout.stride, crosshair_index);
    if (!target || target == local_pawn) {
        reset_target_state();
        return;
    }

    const int health = mem.Read<int>(target + schemas::C_BaseEntity::m_iHealth);
    if (health <= 0 || health > 100) {
        reset_target_state();
        return;
    }

    const int local_team = mem.Read<int>(local_pawn + schemas::C_BaseEntity::m_iTeamNum);
    const int target_team = mem.Read<int>(target + schemas::C_BaseEntity::m_iTeamNum);
    if (settings::g_misc.team_check && target_team == local_team) {
        reset_target_state();
        return;
    }

    if (target != last_target) {
        last_target = target;
        target_seen_time = now;
        burst_target = target;
        burst_shots = 0;
    }

    const int reaction_delay_ms = (std::clamp)(cfg.delay, 0, 1000);
    if ((now - target_seen_time) < static_cast<ULONGLONG>(reaction_delay_ms)) {
        return;
    }

    const Vector3 local_eye = ReadEyePosition(mem, local_pawn);
    const Vector3 view = mem.Read<Vector3>(client + offsets::dwViewAngles);
    const Vector3 local_origin = mem.Read<Vector3>(local_pawn + schemas::C_BaseEntity::m_vOldOrigin);
    runtime::threading::BeginVisibilityCacheFrame(
        static_cast<std::uint64_t>(GetTickCount64()),
        mem.process_id,
        local_origin,
        view
    );
    const float cur_pitch = ClampPitch(view.x);
    const float cur_yaw = NormalizeYaw(view.y);

    const int hitbox_mask = DecodeHitboxMask(cfg.hitbox_mask);
    Vector3 aim_point{};
    float fov = 9999.0f;
    int hitbox_mode = 2;
    if (!ResolveBestHitboxPoint(mem, target, hitbox_mask, local_eye, cur_pitch, cur_yaw, aim_point, fov, hitbox_mode)) {
        return;
    }
    if (!PassesMapVisibilityCheck(mem, client, local_eye, aim_point, target, hitbox_mode)) {
        return;
    }

    static constexpr std::array<float, 5> k_trigger_hitbox_fov = { 1.20f, 1.40f, 1.80f, 2.10f, 2.60f };
    if (fov > k_trigger_hitbox_fov[hitbox_mode]) {
        return;
    }

    const int max_bullets = (std::clamp)(cfg.max_bullets, 0, 30);
    if (max_bullets > 0) {
        if (target != burst_target) {
            burst_target = target;
            burst_shots = 0;
        }
        if (burst_shots >= max_bullets) {
            return;
        }
    }

    FireShot();
    if (max_bullets > 0 && target == burst_target) {
        ++burst_shots;
    }
    next_fire_time = now + static_cast<ULONGLONG>((std::max)(25, reaction_delay_ms));
}
