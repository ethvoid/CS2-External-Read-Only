#pragma once
#include <cmath>
#include <cstdint>
#include <algorithm>
#include <array>
#include <unordered_map>
#include <windows.h>
#include "map_visibility.h"
#include "../sdk/config.h"
#include "../sdk/offsets.h"
#include "../sdk/perf_profiler.h"
#include "../sdk/structs.h"
#include "../runtime/threading/frame_types.h"

namespace combat_utils {
    constexpr int k_hitbox_count = 5;
    constexpr int k_hitbox_bitmask_flag = 0x80;

    struct EntityLayout {
        std::ptrdiff_t entry_off;
        std::ptrdiff_t stride;
    };

    struct BonePos {
        float x, y, z, pad;
    };

    inline float NormalizeYaw(float yaw) {
        while (yaw > 180.0f) yaw -= 360.0f;
        while (yaw < -180.0f) yaw += 360.0f;
        return yaw;
    }

    inline float ClampPitch(float pitch) {
        if (pitch > 89.0f) return 89.0f;
        if (pitch < -89.0f) return -89.0f;
        return pitch;
    }

    inline bool KeyHeld(int key) {
        if (key <= 0 || key > 255) return false;
        return (GetAsyncKeyState(key) & 0x8000) != 0;
    }

    inline uintptr_t GetEntityByIndex(Memory& mem, uintptr_t entity_list, std::ptrdiff_t entry_off, std::ptrdiff_t stride, int index) {
        if (!entity_list || index <= 0) return 0;
        const uintptr_t bucket_offset = static_cast<uintptr_t>(index >> 9) * sizeof(uintptr_t);
        const uintptr_t list_entry = mem.Read<uintptr_t>(entity_list + static_cast<uintptr_t>(entry_off) + bucket_offset);
        if (!list_entry) return 0;
        const uintptr_t slot_offset = static_cast<uintptr_t>(index & 0x1FF) * static_cast<uintptr_t>(stride);
        return mem.Read<uintptr_t>(list_entry + slot_offset);
    }

    inline bool IsKnownWeaponId(uint16_t id) {
        switch (id) {
        case 1: case 2: case 3: case 4:
        case 7: case 8: case 9: case 10: case 11:
        case 13: case 14: case 16: case 17: case 19:
        case 23: case 24: case 25: case 26: case 27:
        case 28: case 29: case 30: case 31: case 32:
        case 33: case 34: case 35: case 36: case 38:
        case 39: case 40: case 42: case 43: case 44:
        case 45: case 46: case 47: case 48: case 49:
        case 57: case 58: case 59: case 60: case 61:
        case 63: case 64:
            return true;
        default:
            return false;
        }
    }

    inline uint16_t NormalizeWeaponIdCandidate(uint16_t id) {
        if (IsKnownWeaponId(id)) {
            return id;
        }
        if (id == 0) {
            return 0;
        }

        // Recover from occasional byte-shifted reads (e.g. 0x0700 or 0x0007).
        const uint16_t low = static_cast<uint16_t>(id & 0x00FFu);
        const uint16_t high = static_cast<uint16_t>((id >> 8) & 0x00FFu);
        if (IsKnownWeaponId(low)) {
            return low;
        }
        if (IsKnownWeaponId(high)) {
            return high;
        }

        return 0;
    }

    inline EntityLayout SelectBestLayout(Memory& mem, uintptr_t entity_list, uintptr_t local_pawn) {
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

    inline bool IsLikelyPointer(std::uint64_t value) {
        return value >= 0x10000ull && value <= 0x0000FFFFFFFFFFFFull;
    }

    inline uint16_t ReadItemIdFromWeaponEntity(Memory& mem, uintptr_t weapon_entity) {
        if (!weapon_entity || !IsLikelyPointer(static_cast<std::uint64_t>(weapon_entity))) {
            return 0;
        }

        const auto try_item_view = [&](uintptr_t item_view) -> uint16_t {
            if (!item_view || !IsLikelyPointer(static_cast<std::uint64_t>(item_view))) {
                return 0;
            }

            const std::array<std::ptrdiff_t, 6> id_offsets = {
                schemas::C_EconItemView::m_iItemDefinitionIndex,
                0x1BA,
                0x1B8,
                0x1BC,
                0x1C0,
                0x1B6
            };

            for (const std::ptrdiff_t id_off : id_offsets) {
                if (id_off <= 0) {
                    continue;
                }
                const uintptr_t id_addr = item_view + static_cast<uintptr_t>(id_off);
                if (const uint16_t id = NormalizeWeaponIdCandidate(mem.Read<uint16_t>(id_addr)); id != 0) {
                    return id;
                }
                const std::uint32_t id32 = mem.Read<std::uint32_t>(id_addr);
                if (id32 <= 0xFFFFu) {
                    if (const uint16_t id = NormalizeWeaponIdCandidate(static_cast<uint16_t>(id32)); id != 0) {
                        return id;
                    }
                }
            }
            return 0;
        };

        const std::array<std::ptrdiff_t, 5> attribute_offsets = {
            schemas::C_EconEntity::m_AttributeManager,
            0x1378,
            0x13B8,
            0x11D0,
            0x13A8
        };
        const std::array<std::ptrdiff_t, 4> item_offsets = {
            schemas::C_AttributeContainer::m_Item,
            0x50,
            0x48,
            0x58
        };

        for (const std::ptrdiff_t attribute_off : attribute_offsets) {
            if (attribute_off <= 0) {
                continue;
            }

            const uintptr_t attribute_base = weapon_entity + static_cast<uintptr_t>(attribute_off);
            for (const std::ptrdiff_t item_off : item_offsets) {
                if (item_off < 0) {
                    continue;
                }

                const uintptr_t item_inline = attribute_base + static_cast<uintptr_t>(item_off);
                if (const uint16_t id = try_item_view(item_inline); id != 0) {
                    return id;
                }

                const uintptr_t item_ptr = mem.Read<uintptr_t>(item_inline);
                if (IsLikelyPointer(static_cast<std::uint64_t>(item_ptr))) {
                    if (const uint16_t id = try_item_view(item_ptr); id != 0) {
                        return id;
                    }
                }
            }
        }

        if (const uint16_t id = try_item_view(weapon_entity); id != 0) {
            return id;
        }

        const uintptr_t maybe_item_ptr = mem.Read<uintptr_t>(weapon_entity);
        if (IsLikelyPointer(static_cast<std::uint64_t>(maybe_item_ptr))) {
            if (const uint16_t id = try_item_view(maybe_item_ptr); id != 0) {
                return id;
            }
        }

        // Last-resort scan for shifted/variant layout builds.
        uint16_t best_inline_id = 0;
        int best_inline_hits = 0;
        const std::array<std::ptrdiff_t, 4> scan_item_offsets = { 0x48, 0x50, 0x58, 0x60 };
        const std::array<std::ptrdiff_t, 3> scan_id_offsets = { 0x1B8, 0x1BA, 0x1BC };
        for (std::ptrdiff_t attribute_off = 0x1200; attribute_off <= 0x1500; attribute_off += 0x8) {
            const uintptr_t attr_base = weapon_entity + static_cast<uintptr_t>(attribute_off);
            for (const std::ptrdiff_t item_off : scan_item_offsets) {
                const uintptr_t item_inline = attr_base + static_cast<uintptr_t>(item_off);

                const uintptr_t item_ptr = mem.Read<uintptr_t>(item_inline);
                if (IsLikelyPointer(static_cast<std::uint64_t>(item_ptr))) {
                    if (const uint16_t id = try_item_view(item_ptr); id != 0) {
                        return id;
                    }
                }

                for (const std::ptrdiff_t id_off : scan_id_offsets) {
                    const uint16_t id = NormalizeWeaponIdCandidate(
                        mem.Read<uint16_t>(item_inline + static_cast<uintptr_t>(id_off)));
                    if (id == 0) {
                        continue;
                    }
                    if (best_inline_id == 0 || best_inline_id == id) {
                        best_inline_id = id;
                        ++best_inline_hits;
                    } else {
                        --best_inline_hits;
                        if (best_inline_hits <= 0) {
                            best_inline_id = id;
                            best_inline_hits = 1;
                        }
                    }
                }
            }
        }

        if (best_inline_id != 0 && best_inline_hits >= 2) {
            return best_inline_id;
        }

        return 0;
    }

    inline uint16_t ReadWeaponIdFromPawn(
        Memory& mem,
        uintptr_t entity_list,
        std::ptrdiff_t preferred_entry_off,
        std::ptrdiff_t preferred_stride,
        uintptr_t pawn
    ) {
        if (!pawn || !entity_list) {
            return 0;
        }

        const auto resolve_entity_from_index = [&](std::uint32_t index) -> uintptr_t {
            if (index == 0u || index > 0x7FFFu) {
                return 0;
            }

            const auto try_layout = [&](std::ptrdiff_t entry_off, std::ptrdiff_t stride) -> uintptr_t {
                if (entry_off <= 0 || stride <= 0) {
                    return 0;
                }
                const uintptr_t weapon_ent = GetEntityByIndex(mem, entity_list, entry_off, stride, static_cast<int>(index));
                if (!weapon_ent) {
                    return 0;
                }
                return weapon_ent;
            };

            const std::array<EntityLayout, 7> layouts = {
                EntityLayout{ offsets::entity_list_entry, offsets::entity_list_controller_stride },
                EntityLayout{ preferred_entry_off, preferred_stride },
                EntityLayout{ 0x10, 0x78 },
                EntityLayout{ 0x10, 0x70 },
                EntityLayout{ 0x8, 0x78 },
                EntityLayout{ 0x8, 0x70 },
                EntityLayout{ 0x10, 0x80 }
            };
            for (const auto& l : layouts) {
                if (const uintptr_t ent = try_layout(l.entry_off, l.stride); ent != 0) {
                    return ent;
                }
            }

            return 0;
        };

        const auto resolve_index = [&](std::uint32_t index) -> uint16_t {
            const uintptr_t ent = resolve_entity_from_index(index);
            if (!ent) {
                return 0;
            }
            return ReadItemIdFromWeaponEntity(mem, ent);
        };

        const auto resolve_handle = [&](std::uint32_t handle) -> uint16_t {
            if (handle == 0u || handle == 0xFFFFFFFFu) {
                return 0;
            }
            return resolve_index(handle & 0x7FFFu);
        };

        const auto resolve_weapon_vector = [&](uintptr_t vector_field) -> uint16_t {
            if (!vector_field || vector_field < 0x10000ull || vector_field > 0x0000FFFFFFFFFFFFull) {
                return 0;
            }

            for (int i = 0; i < 8; ++i) {
                const uint32_t inline_handle = mem.Read<uint32_t>(vector_field + static_cast<uintptr_t>(i) * 4ull);
                if (const uint16_t id = resolve_handle(inline_handle); id != 0) {
                    return id;
                }
            }

            const uintptr_t data_ptr = mem.Read<uintptr_t>(vector_field + 0x0);
            if (!data_ptr || data_ptr < 0x10000ull || data_ptr > 0x0000FFFFFFFFFFFFull) {
                return 0;
            }

            const std::array<int, 3> count_candidates = {
                mem.Read<int>(vector_field + 0x8),
                mem.Read<int>(vector_field + 0x10),
                mem.Read<int>(vector_field + 0x18)
            };

            int count = 0;
            for (const int candidate : count_candidates) {
                if (candidate > 0 && candidate <= 64) {
                    count = candidate;
                    break;
                }
            }
            if (count <= 0) {
                return 0;
            }

            for (const uintptr_t stride : { static_cast<uintptr_t>(4), static_cast<uintptr_t>(8) }) {
                for (int i = 0; i < count; ++i) {
                    const uint32_t handle = mem.Read<uint32_t>(data_ptr + static_cast<uintptr_t>(i) * stride);
                    if (const uint16_t id = resolve_handle(handle); id != 0) {
                        return id;
                    }
                }
            }

            return 0;
        };

        const auto resolve_pointer_or_handle = [&](std::uint64_t raw_value) -> uint16_t {
            if (IsLikelyPointer(raw_value)) {
                if (const uint16_t id = ReadItemIdFromWeaponEntity(mem, static_cast<uintptr_t>(raw_value)); id != 0) {
                    return id;
                }
            }

            const uint32_t handle = static_cast<uint32_t>(raw_value);
            if (const uint16_t id = resolve_handle(handle); id != 0) {
                return id;
            }

            const uint32_t low_index = static_cast<uint32_t>(raw_value) & 0x7FFFu;
            if (low_index != 0u) {
                if (const uint16_t id = resolve_index(low_index); id != 0) {
                    return id;
                }
            }
            return 0;
        };

        const uintptr_t clipping_field = pawn + schemas::C_CSPlayerPawnBase::m_pClippingWeapon;
        const uintptr_t clipping_ptr = mem.Read<uintptr_t>(clipping_field);
        if (IsLikelyPointer(static_cast<std::uint64_t>(clipping_ptr))) {
            if (const uint16_t id = ReadItemIdFromWeaponEntity(mem, clipping_ptr); id != 0) {
                return id;
            }
        }

        const uintptr_t weapon_services = mem.Read<uintptr_t>(pawn + schemas::C_CSPlayerPawnBase::m_pWeaponServices);
        if (weapon_services && IsLikelyPointer(static_cast<std::uint64_t>(weapon_services))) {
            const std::uint32_t active_handle = mem.Read<std::uint32_t>(
                weapon_services + schemas::CPlayer_WeaponServices::m_hActiveWeapon);
            if (const uint16_t id = resolve_handle(active_handle); id != 0) {
                return id;
            }

            const std::uint64_t active_raw = mem.Read<std::uint64_t>(
                weapon_services + schemas::CPlayer_WeaponServices::m_hActiveWeapon);
            if (const uint16_t id = resolve_pointer_or_handle(active_raw); id != 0) {
                return id;
            }

            // Do not blindly take the first m_hMyWeapons entry; that often returns a sidearm.
            // Prefer matching against clipping weapon entity when available.
            const uintptr_t my_weapons_field = weapon_services + schemas::CPlayer_WeaponServices::m_hMyWeapons;
            if (IsLikelyPointer(static_cast<std::uint64_t>(clipping_ptr))) {
                for (int i = 0; i < 8; ++i) {
                    const std::uint32_t h = mem.Read<std::uint32_t>(my_weapons_field + static_cast<uintptr_t>(i) * 4ull);
                    const std::uint32_t idx = h & 0x7FFFu;
                    if (!idx) {
                        continue;
                    }
                    const uintptr_t ent = resolve_entity_from_index(idx);
                    if (!ent || ent != clipping_ptr) {
                        continue;
                    }
                    if (const uint16_t id = ReadItemIdFromWeaponEntity(mem, ent); id != 0) {
                        return id;
                    }
                }
            }

            const uintptr_t my_weapons_indirect = mem.Read<uintptr_t>(my_weapons_field);
            if (IsLikelyPointer(static_cast<std::uint64_t>(my_weapons_indirect))) {
                if (IsLikelyPointer(static_cast<std::uint64_t>(clipping_ptr))) {
                    for (int i = 0; i < 8; ++i) {
                        const std::uint32_t h = mem.Read<std::uint32_t>(my_weapons_indirect + static_cast<uintptr_t>(i) * 4ull);
                        const std::uint32_t idx = h & 0x7FFFu;
                        if (!idx) {
                            continue;
                        }
                        const uintptr_t ent = resolve_entity_from_index(idx);
                        if (!ent || ent != clipping_ptr) {
                            continue;
                        }
                        if (const uint16_t id = ReadItemIdFromWeaponEntity(mem, ent); id != 0) {
                            return id;
                        }
                    }
                }
            }
        }

        const std::uint64_t clipping_raw = mem.Read<std::uint64_t>(clipping_field);
        if (const uint16_t id = resolve_pointer_or_handle(clipping_raw); id != 0) {
            return id;
        }

        const std::uint32_t clipping_handle32 = mem.Read<std::uint32_t>(clipping_field);
        if (const uint16_t id = resolve_handle(clipping_handle32); id != 0) {
            return id;
        }

        const std::uint32_t clipping_index = clipping_handle32 & 0x7FFFu;
        if (clipping_index != 0u) {
            if (const uint16_t id = resolve_index(clipping_index); id != 0) {
                return id;
            }
        }

        // Absolute fallback only when all focused paths failed.
        if (weapon_services && IsLikelyPointer(static_cast<std::uint64_t>(weapon_services))) {
            const uintptr_t my_weapons_field = weapon_services + schemas::CPlayer_WeaponServices::m_hMyWeapons;
            if (const uint16_t id = resolve_weapon_vector(my_weapons_field); id != 0) {
                return id;
            }
            const uintptr_t my_weapons_indirect = mem.Read<uintptr_t>(my_weapons_field);
            if (IsLikelyPointer(static_cast<std::uint64_t>(my_weapons_indirect))) {
                if (const uint16_t id = resolve_weapon_vector(my_weapons_indirect); id != 0) {
                    return id;
                }
            }
        }

        return 0;
    }

    inline uint16_t ReadWeaponIdFromPawn(Memory& mem, uintptr_t entity_list, uintptr_t pawn) {
        return ReadWeaponIdFromPawn(
            mem,
            entity_list,
            offsets::entity_list_entry,
            offsets::entity_list_controller_stride,
            pawn
        );
    }

    inline uint16_t ReadLocalWeaponId(Memory& mem, uintptr_t client, uintptr_t local_pawn) {
        if (!client || !local_pawn) {
            return 0;
        }
        const uintptr_t entity_list = mem.Read<uintptr_t>(client + offsets::dwEntityList);
        if (!entity_list) {
            return 0;
        }
        return ReadWeaponIdFromPawn(mem, entity_list, local_pawn);
    }

    inline int WeaponGroupFromId(uint16_t id) {
        switch (id) {
        // Heavy pistols
        case 1:  // Desert Eagle
        case 64: // R8 Revolver
            return 6;

        // Pistols
        case 2:  // Dual Berettas
        case 3:  // Five-SeveN
        case 4:  // Glock-18
        case 30: // Tec-9
        case 32: // P2000
        case 36: // P250
        case 61: // USP-S
        case 63: // CZ75-Auto
            return 1;

        // SMGs
        case 17: // MAC-10
        case 19: // P90
        case 23: // MP5-SD
        case 24: // UMP-45
        case 26: // PP-Bizon
        case 33: // MP7
        case 34: // MP9
            return 2;

        // Rifles (+ LMGs are mapped here because the current menu has no dedicated LMG group slot)
        case 7:  // AK-47
        case 8:  // AUG
        case 10: // FAMAS
        case 13: // Galil AR
        case 16: // M4A4
        case 39: // SG 553
        case 59: // M4A1
        case 60: // M4A1-S
        case 14: // M249 (LMG)
        case 28: // Negev (LMG)
            return 3;

        // Shotguns
        case 25: // XM1014
        case 27: // MAG-7
        case 29: // Sawed-Off
        case 35: // Nova
            return 4;

        // Snipers
        case 9:  // AWP
        case 11: // G3SG1
        case 38: // SCAR-20
        case 40: // SSG 08
            return 5;
        default: return 0;
        }
    }

    inline bool ReadBone(Memory& mem, uintptr_t pawn, int idx, const Vector3& pawn_origin, Vector3& out) {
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

    inline PawnPostureInfo ReadPawnPosture(Memory& mem, uintptr_t pawn) {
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

    inline Vector3 ReadEyePosition(Memory& mem, uintptr_t pawn) {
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

    inline bool IsReasonableHitboxPoint(const Vector3& pawn_origin, int hitbox_mode, const Vector3& point, bool crouched) {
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

    inline Vector3 CalcAimAngles(const Vector3& src, const Vector3& dst) {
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

    inline bool ResolveHitboxPoint(Memory& mem, uintptr_t pawn, int hitbox_mode, Vector3& out_point) {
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

    inline int DecodeHitboxMask(int raw_mask) {
        if ((raw_mask & k_hitbox_bitmask_flag) != 0) {
            int mask = raw_mask & 0x1F;
            if (mask != 0) {
                return mask;
            }
        }
        const int idx = (std::clamp)(raw_mask, 0, k_hitbox_count - 1);
        return (1 << idx);
    }

    inline bool IsRadarSpotted(Memory& mem, uintptr_t pawn) {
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

    inline bool IsLocalPlayerFlashed(Memory& mem, uintptr_t client, uintptr_t local_pawn) {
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

    inline bool PassesMapVisibilityCheck(
        Memory& mem,
        uintptr_t client,
        const Vector3& local_eye,
        const Vector3& target_point,
        uintptr_t entity_id = 0,
        int hitbox_mode = static_cast<int>(runtime::threading::k_visibility_mode_general)
    ) {
        const std::uint8_t cache_mode = static_cast<std::uint8_t>((std::clamp)(hitbox_mode, 0, 255));
        if (entity_id != 0) {
            bool cached_visible = false;
            if (runtime::threading::TryGetVisibilityCache(static_cast<std::uint64_t>(entity_id), cache_mode, cached_visible)) {
                return cached_visible;
            }
        }

        bool visible = true;
        if (!g_Config.settings.map_vis_check) {
            visible = (entity_id != 0) ? IsRadarSpotted(mem, static_cast<uintptr_t>(entity_id)) : true;
        } else {
            if (!std::isfinite(target_point.x) || !std::isfinite(target_point.y) || !std::isfinite(target_point.z)) {
                visible = true;
            } else {
                MapVisibility::VisibilityQueryOptions q{};
                q.entity_id = static_cast<std::uint64_t>(entity_id);
                q.hitbox_mode = cache_mode;
                q.frame_id = static_cast<std::uint64_t>(GetTickCount64());
                q.process_id = mem.process_id;
                q.high_importance = true;
                q.threat = 1.0f;
                q.allow_probabilistic = false;

                MapVisibility::VisibilityQueryStats stats{};
                visible = MapVisibility::QueryLineOfSight(mem, client, local_eye, target_point, q, &stats);
                if (!visible
                    && stats.tier == MapVisibility::VisibilityTier::Fallback
                    && entity_id != 0
                    && IsRadarSpotted(mem, static_cast<uintptr_t>(entity_id))) {
                    visible = true;
                }
            }
        }

        if (entity_id != 0) {
            runtime::threading::PutVisibilityCache(static_cast<std::uint64_t>(entity_id), cache_mode, visible);
        }
        return visible;
    }
}
