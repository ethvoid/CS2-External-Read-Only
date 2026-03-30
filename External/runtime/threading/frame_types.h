#pragma once

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "../../sdk/color.h"
#include "../../sdk/structs.h"

namespace runtime::threading {

struct Vec2f {
    float x{ 0.0f };
    float y{ 0.0f };
};

struct Vec3f {
    float x{ 0.0f };
    float y{ 0.0f };
    float z{ 0.0f };
};

struct EntityPlayerState {
    std::uint64_t entity_id{ 0 };
    std::uint64_t controller_id{ 0 };
    std::uint32_t pawn_handle{ 0 };
    std::uint32_t pawn_index{ 0 };
    std::uint32_t observer_target_handle{ 0 };
    int slot{ 0 };
    int team{ 0 };
    int health{ 0 };
    bool alive{ false };
    bool observing{ false };
    int observer_mode{ 0 };
    bool skip_target{ false };
    bool visible{ false };
    bool scoped{ false };
    bool defusing{ false };
    bool flashed{ false };
    int armor{ 0 };
    int ping{ -1 };
    bool has_defuser{ false };
    bool has_helmet{ false };
    int money{ -1 };
    Vec3f origin{};
    bool origin_valid{ false };
    Vec3f head{};
    std::array<Vec3f, 32> bones{};
    std::array<std::uint8_t, 32> bone_valid{};
    std::uint16_t weapon_id{ 0 };
    std::string name{};
    std::string spectator_row{};
};

struct EntityWorldItemState {
    std::uint64_t entity_id{ 0 };
    int entity_index{ 0 };
    std::uint16_t item_id{ 0 };
    Vec3f origin{};
    bool origin_valid{ false };
    bool active{ false };
    std::string label{};
};

struct EntitySnapshot {
    std::uint64_t frame_id{ 0 };
    std::uint64_t settings_revision{ 0 };
    bool in_game{ false };
    std::uint32_t process_id{ 0 };
    std::string map_name{};
    std::uint64_t local_pawn{ 0 };
    std::uint64_t local_controller{ 0 };
    int local_team{ 0 };
    Vec3f local_eye{};
    view_matrix_t view_matrix{};
    float current_time{ 0.0f };
    Vec3f local_origin{};
    std::vector<EntityPlayerState> players{};
    std::vector<EntityWorldItemState> projectiles{};
    std::chrono::steady_clock::time_point captured_at{};

    void clear_reuse() {
        in_game = false;
        map_name.clear();
        local_pawn = 0;
        local_controller = 0;
        local_team = 0;
        current_time = 0.0f;
        players.clear();
        projectiles.clear();
    }
};

struct EspDrawItem {
    float x{ 0.0f };
    float y{ 0.0f };
    float w{ 0.0f };
    float h{ 0.0f };
    draw::rgba color{ 255, 255, 255, 255 };
    std::string name{};
    std::string weapon{};
    int health{ 0 };
};

struct EspCachedPlayer {
    int slot{ 0 };
    std::uint64_t controller{ 0 };
    std::uint64_t pawn{ 0 };
    std::uint32_t pawn_handle{ 0 };
    std::uint32_t pawn_index{ 0 };
    std::uint32_t observer_target_handle{ 0 };
    int health{ 0 };
    int team{ 0 };
    Vector3 origin{};
    bool origin_valid{ false };
    bool alive{ false };
    bool observing{ false };
    int observer_mode{ 0 };
    bool skip_target{ false };
    bool visible{ false };
    bool scoped{ false };
    bool defusing{ false };
    bool flashed{ false };
    int armor{ 0 };
    int ping{ -1 };
    bool has_defuser{ false };
    bool has_helmet{ false };
    int money{ -1 };
    std::uint16_t weapon_id{ 0 };
    std::array<Vec3f, 32> bones{};
    std::array<std::uint8_t, 32> bone_valid{};
    std::string name{};
    std::string spectator_row{};
};

struct EspScanEntry {
    int index{ 0 };
    std::uint64_t ent{ 0 };
    std::uint16_t item_id{ 0 };
    Vector3 origin{};
    bool has_origin{ false };
    std::string class_name{};
    bool has_class{ false };
};

struct SkeletonLine {
    Vec2f a{};
    Vec2f b{};
    draw::rgba color{ 255, 255, 255, 255 };
};

struct SkeletonDrawItem {
    std::uint64_t entity_id{ 0 };
    std::vector<SkeletonLine> lines{};
};

struct EspFrameCache {
    std::uint64_t source_frame_id{ 0 };
    std::uint64_t settings_revision{ 0 };
    std::vector<EspDrawItem> boxes{};
    std::vector<SkeletonDrawItem> skeletons{};
    std::vector<std::pair<Vec2f, std::string>> labels{};
    std::vector<EspCachedPlayer> players{};
    std::vector<EspScanEntry> projectile_entries{};
    std::chrono::steady_clock::time_point built_at{};

    void clear_reuse() {
        boxes.clear();
        skeletons.clear();
        labels.clear();
        players.clear();
        projectile_entries.clear();
    }
};

struct NadePathPoint {
    Vec3f world{};
    Vec2f screen{};
    bool on_screen{ false };
};

struct NadeMarker {
    Vec3f world{};
    Vec2f screen{};
    draw::rgba color{ 255, 255, 255, 255 };
    std::string text{};
    bool on_screen{ false };
};

struct NadeThrowSuggestion {
    int lineup_index{ -1 };
    std::string name{};
    std::string grenade_type{};
    float score{ 0.0f };
    float distance_m{ 0.0f };
    Vec3f target{};
};

struct NadeHelperFrame {
    std::uint64_t source_frame_id{ 0 };
    std::uint64_t settings_revision{ 0 };
    std::vector<NadePathPoint> trajectory{};
    std::vector<NadeMarker> markers{};
    std::vector<NadeThrowSuggestion> suggestions{};
    bool has_active_lineup{ false };
    std::chrono::steady_clock::time_point built_at{};

    void clear_reuse() {
        trajectory.clear();
        markers.clear();
        suggestions.clear();
        has_active_lineup = false;
    }
};

inline constexpr std::uint8_t k_visibility_mode_general = 0xFFu;

struct VisibilityFrameCache {
    static constexpr std::size_t k_capacity = 512;
    static constexpr std::size_t k_probe_limit = 16;

    std::uint32_t process_id{ 0 };
    std::uint64_t frame_id{ 0 };
    Vector3 local_origin{};
    Vector3 view_angles{};
    bool active{ false };
    std::array<std::uint64_t, k_capacity> keys{};
    std::array<std::uint8_t, k_capacity> values{};
    std::array<std::uint16_t, k_capacity> stamps{};
    std::uint16_t epoch{ 1 };
};

inline VisibilityFrameCache& GetVisibilityFrameCache() {
    static thread_local VisibilityFrameCache cache{};
    return cache;
}

inline float NormalizeVisibilityYawDelta(float yaw) {
    while (yaw > 180.0f) yaw -= 360.0f;
    while (yaw < -180.0f) yaw += 360.0f;
    return yaw;
}

inline std::uint64_t MakeVisibilityCacheKey(std::uint64_t entity_id, std::uint8_t hitbox_mode) {
    return ((entity_id & 0x00FFFFFFFFFFFFFFull) << 8) | static_cast<std::uint64_t>(hitbox_mode);
}

inline std::size_t HashVisibilityCacheKey(std::uint64_t key) {
    // SplitMix-style finalizer; deterministic and fast for open addressing.
    key ^= key >> 30;
    key *= 0xbf58476d1ce4e5b9ull;
    key ^= key >> 27;
    key *= 0x94d049bb133111ebull;
    key ^= key >> 31;
    return static_cast<std::size_t>(key);
}

inline void InvalidateVisibilityEntries(VisibilityFrameCache& cache) {
    ++cache.epoch;
    if (cache.epoch == 0) {
        cache.epoch = 1;
        cache.stamps.fill(0);
    }
}

inline void BeginVisibilityCacheFrame(
    std::uint64_t frame_id,
    std::uint32_t process_id,
    const Vector3& local_origin,
    const Vector3& view_angles
) {
    auto& cache = GetVisibilityFrameCache();
    const bool process_changed = !cache.active || cache.process_id != process_id;
    const bool frame_changed = !cache.active || cache.frame_id != frame_id;

    const float ox = local_origin.x - cache.local_origin.x;
    const float oy = local_origin.y - cache.local_origin.y;
    const float oz = local_origin.z - cache.local_origin.z;
    const float origin_delta_sq = ox * ox + oy * oy + oz * oz;
    const bool moved_significantly = cache.active
        && std::isfinite(origin_delta_sq)
        && origin_delta_sq > (40.0f * 40.0f);

    const float yaw_delta = std::fabs(NormalizeVisibilityYawDelta(view_angles.y - cache.view_angles.y));
    const float pitch_delta = std::fabs(view_angles.x - cache.view_angles.x);
    const bool view_changed_significantly = cache.active
        && ((std::isfinite(yaw_delta) && yaw_delta > 2.8f)
            || (std::isfinite(pitch_delta) && pitch_delta > 2.2f));

    if (process_changed || frame_changed || moved_significantly || view_changed_significantly) {
        InvalidateVisibilityEntries(cache);
    }

    cache.process_id = process_id;
    cache.frame_id = frame_id;
    cache.local_origin = local_origin;
    cache.view_angles = view_angles;
    cache.active = true;
}

inline bool TryGetVisibilityCache(
    std::uint64_t entity_id,
    std::uint8_t hitbox_mode,
    bool& out_visible
) {
    const auto& cache = GetVisibilityFrameCache();
    if (!cache.active) {
        return false;
    }

    const std::uint64_t key = MakeVisibilityCacheKey(entity_id, hitbox_mode);
    const std::size_t mask = VisibilityFrameCache::k_capacity - 1u;
    std::size_t idx = HashVisibilityCacheKey(key) & mask;

    for (std::size_t probe = 0; probe < VisibilityFrameCache::k_probe_limit; ++probe) {
        if (cache.stamps[idx] != cache.epoch) {
            return false;
        }
        if (cache.keys[idx] == key) {
            out_visible = cache.values[idx] != 0u;
            return true;
        }
        idx = (idx + 1u) & mask;
    }
    return false;
}

inline void PutVisibilityCache(
    std::uint64_t entity_id,
    std::uint8_t hitbox_mode,
    bool visible
) {
    auto& cache = GetVisibilityFrameCache();
    if (!cache.active) {
        return;
    }
    const std::uint64_t key = MakeVisibilityCacheKey(entity_id, hitbox_mode);
    const std::size_t mask = VisibilityFrameCache::k_capacity - 1u;
    std::size_t idx = HashVisibilityCacheKey(key) & mask;

    for (std::size_t probe = 0; probe < VisibilityFrameCache::k_probe_limit; ++probe) {
        if (cache.stamps[idx] != cache.epoch || cache.keys[idx] == key) {
            cache.keys[idx] = key;
            cache.values[idx] = visible ? 1u : 0u;
            cache.stamps[idx] = cache.epoch;
            return;
        }
        idx = (idx + 1u) & mask;
    }

    // Deterministic fallback replacement in heavily contended buckets.
    cache.keys[idx] = key;
    cache.values[idx] = visible ? 1u : 0u;
    cache.stamps[idx] = cache.epoch;
}

struct RenderFrameCache {
    std::uint64_t entity_frame_id{ 0 };
    std::uint64_t esp_frame_id{ 0 };
    std::uint64_t nade_frame_id{ 0 };
    std::uint64_t entity_publish_count{ 0 };
    std::uint64_t esp_publish_count{ 0 };
    std::uint64_t nade_publish_count{ 0 };
    EntitySnapshot entity{};
    EspFrameCache esp{};
    NadeHelperFrame nade{};
    std::chrono::steady_clock::time_point fetched_at{};
};

} // namespace runtime::threading
