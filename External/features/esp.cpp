#include "esp.h"
#include "combat_utils.h"
#include "map_visibility.h"
#include "../sdk/config.h"
#include "../sdk/cs2_math.h"
#include "../sdk/offsets.h"
#include "../sdk/perf_profiler.h"
#include "../runtime/threading/frame_types.h"
#include "../thirdparty/nlohmann/json.hpp"
#define NANOSVG_IMPLEMENTATION
#include "../thirdparty/nanosvg/nanosvg.h"
#define NANOSVGRAST_IMPLEMENTATION
#include "../thirdparty/nanosvg/nanosvgrast.h"
#include "../ui/imgui_layer.h"


#include <algorithm>
#include <array>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <ctime>
#include <chrono>
#include <sstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include <windows.h>

static uintptr_t ResolveEntityFromHandle(
    Memory& mem,
    uintptr_t entity_list,
    std::ptrdiff_t entry_off,
    std::ptrdiff_t stride,
    uint32_t handle
) {
    if (!entity_list || !handle) return 0;
    const uint32_t index = handle & 0x7FFF;
    if (!index) return 0;

    const uintptr_t bucket_offset = static_cast<uintptr_t>(index >> 9) * sizeof(uintptr_t);
    const uintptr_t list_entry = mem.Read<uintptr_t>(entity_list + static_cast<uintptr_t>(entry_off) + bucket_offset);
    if (!list_entry) return 0;

    const uintptr_t slot_offset = static_cast<uintptr_t>(index & 0x1FF) * static_cast<uintptr_t>(stride);
    return mem.Read<uintptr_t>(list_entry + slot_offset);
}

static uint32_t ReadObserverTargetHandle(Memory& mem, uintptr_t pawn) {
    if (!pawn) {
        return 0;
    }

    const int health = mem.Read<int>(pawn + schemas::C_BaseEntity::m_iHealth);
    if (health > 0) {
        return 0;
    }

    const uintptr_t observer_services = mem.Read<uintptr_t>(pawn + schemas::C_CSPlayerPawnBase::m_pObserverServices);
    if (!observer_services) {
        return 0;
    }

    return mem.Read<uint32_t>(observer_services + schemas::CPlayer_ObserverServices::m_hObserverTarget);
}

static const char* ObserverModeToText(int mode) {
    switch (mode) {
    case 1: return "deathcam";
    case 2: return "freezecam";
    case 3: return "fixed";
    case 4: return "first";
    case 5: return "third";
    case 6: return "free";
    default: return "spec";
    }
}

static uintptr_t GetEntityByIndex(
    Memory& mem,
    uintptr_t entity_list,
    std::ptrdiff_t entry_off,
    std::ptrdiff_t stride,
    int index
);
static bool ReadBone(Memory& mem, uintptr_t pawn, int idx, Vector3& out);
static const char* WeaponIdToName(uint16_t id);

static draw::font* g_flag_font_normal = nullptr;
static draw::font* g_flag_font_small = nullptr;
static draw::font* g_esp_font = nullptr;
static draw::font* g_watermark_font = nullptr;

namespace {
    constexpr float k_weapon_icon_scale_multiplier = 21.0f;
    constexpr float k_weapon_icon_slot_size_px = 16.0f * k_weapon_icon_scale_multiplier;
}


// Split implementation units to keep esp.cpp maintainable while preserving behavior and link boundaries.
#include "esp/esp_assets_and_icons.inl"
#include "esp/esp_widgets_and_scaling.inl"
#include "esp/esp_entity_and_visibility.inl"
#include "esp/esp_api_and_render.inl"
