#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "frame_types.h"
#include "published_buffer.h"

namespace runtime::threading {

struct WorkerIntervals {
    std::chrono::milliseconds entity{ 8 };
    std::chrono::milliseconds esp{ 8 };
    std::chrono::milliseconds nade{ 12 };
    std::chrono::milliseconds asset{ 1000 };
};

struct RuntimeCallbacks {
    // Must be thread-safe. Called from worker threads.
    std::function<void(EntitySnapshot&, bool, bool)> collect_entities{};
    std::function<void(const EntitySnapshot&, EspFrameCache&)> build_esp{};
    std::function<void(const EntitySnapshot&, NadeHelperFrame&, float, int, int)> build_nade{};
    std::function<void()> refresh_assets_low_prio{};
};

class ThreadedRuntime {
public:
    ThreadedRuntime(RuntimeCallbacks callbacks, WorkerIntervals intervals = {})
        : callbacks_(std::move(callbacks))
        , intervals_(intervals) {
    }

    ~ThreadedRuntime() {
        request_stop();
        join();
    }

    ThreadedRuntime(const ThreadedRuntime&) = delete;
    ThreadedRuntime& operator=(const ThreadedRuntime&) = delete;

    void start(bool start_asset_thread = true) {
        bool expected = false;
        if (!running_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
            return;
        }
        stop_requested_.store(false, std::memory_order_release);

        entity_thread_ = std::thread([this]() { entity_loop_(); });
        esp_thread_ = std::thread([this]() { esp_loop_(); });
        nade_thread_ = std::thread([this]() { nade_loop_(); });
        if (start_asset_thread) {
            asset_thread_ = std::thread([this]() { asset_loop_(); });
        }
    }

    void request_stop() {
        stop_requested_.store(true, std::memory_order_release);
        wake_all_();
    }

    void join() {
        if (entity_thread_.joinable()) {
            entity_thread_.join();
        }
        if (esp_thread_.joinable()) {
            esp_thread_.join();
        }
        if (nade_thread_.joinable()) {
            nade_thread_.join();
        }
        if (asset_thread_.joinable()) {
            asset_thread_.join();
        }
        running_.store(false, std::memory_order_release);
    }

    [[nodiscard]] bool running() const noexcept {
        return running_.load(std::memory_order_acquire);
    }

    // Main-thread control knobs.
    void set_menu_open(bool v) noexcept { menu_open_.store(v, std::memory_order_release); }
    void set_active_tab(int v) noexcept { active_tab_.store(v, std::memory_order_release); }
    void set_esp_enabled(bool v) noexcept { esp_enabled_.store(v, std::memory_order_release); }
    void set_nade_enabled(bool v) noexcept { nade_enabled_.store(v, std::memory_order_release); }
    void set_overlay_esp_draw_enabled(bool v) noexcept { overlay_esp_draw_enabled_.store(v, std::memory_order_release); }
    void set_overlay_nade_draw_enabled(bool v) noexcept { overlay_nade_draw_enabled_.store(v, std::memory_order_release); }
    void set_collect_player_bones(bool v) noexcept { collect_player_bones_.store(v, std::memory_order_release); }
    void set_map_vis_check_enabled(bool v) noexcept { map_vis_check_enabled_.store(v, std::memory_order_release); }
    void set_nade_activation_distance(float v) noexcept {
        nade_activation_distance_.store((std::max)(1.0f, v), std::memory_order_release);
    }
    void set_projection_size(int width, int height) noexcept {
        projection_width_.store((std::max)(1, width), std::memory_order_release);
        projection_height_.store((std::max)(1, height), std::memory_order_release);
    }

    void notify_settings_changed() noexcept {
        settings_revision_.fetch_add(1, std::memory_order_acq_rel);
        invalidation_revision_.fetch_add(1, std::memory_order_acq_rel);
        wake_all_();
    }

    // Legacy copy-based API (kept for compatibility with existing call-sites).
    void read_render_cache(RenderFrameCache& out) const {
        out.entity_publish_count = 0;
        out.esp_publish_count = 0;
        out.nade_publish_count = 0;
        (void)read_render_cache_if_changed(out);
    }

    // Main thread can use this to avoid expensive full copies when nothing changed.
    bool read_render_cache_if_changed(RenderFrameCache& out) const {
        const std::uint64_t entity_count = entity_frames_.publish_count();
        const std::uint64_t esp_count = esp_frames_.publish_count();
        const std::uint64_t nade_count = nade_frames_.publish_count();

        bool any_changed = false;
        if (entity_count != out.entity_publish_count) {
            entity_frames_.copy_front(out.entity);
            out.entity_frame_id = out.entity.frame_id;
            out.entity_publish_count = entity_count;
            any_changed = true;
        }

        if (esp_count != out.esp_publish_count) {
            esp_frames_.copy_front(out.esp);
            out.esp_frame_id = out.esp.source_frame_id;
            out.esp_publish_count = esp_count;
            any_changed = true;
        }

        if (nade_count != out.nade_publish_count) {
            nade_frames_.copy_front(out.nade);
            out.nade_frame_id = out.nade.source_frame_id;
            out.nade_publish_count = nade_count;
            any_changed = true;
        }

        if (any_changed) {
            out.fetched_at = std::chrono::steady_clock::now();
        }
        return any_changed;
    }

    [[nodiscard]] std::uint64_t settings_revision() const noexcept {
        return settings_revision_.load(std::memory_order_acquire);
    }

    [[nodiscard]] const EntitySnapshot* acquire_entity_snapshot(std::uint64_t& out_publish_count, std::uint32_t& out_token) const noexcept {
        out_publish_count = entity_frames_.publish_count();
        return entity_frames_.acquire_front(out_token);
    }

    [[nodiscard]] const EspFrameCache* acquire_esp_frame(std::uint64_t& out_publish_count, std::uint32_t& out_token) const noexcept {
        out_publish_count = esp_frames_.publish_count();
        return esp_frames_.acquire_front(out_token);
    }

    [[nodiscard]] const NadeHelperFrame* acquire_nade_frame(std::uint64_t& out_publish_count, std::uint32_t& out_token) const noexcept {
        out_publish_count = nade_frames_.publish_count();
        return nade_frames_.acquire_front(out_token);
    }

    void release_entity_snapshot(std::uint32_t token) const noexcept { entity_frames_.release_front(token); }
    void release_esp_frame(std::uint32_t token) const noexcept { esp_frames_.release_front(token); }
    void release_nade_frame(std::uint32_t token) const noexcept { nade_frames_.release_front(token); }

private:
    RuntimeCallbacks callbacks_{};
    WorkerIntervals intervals_{};

    PublishedBuffer<EntitySnapshot> entity_frames_{};
    PublishedBuffer<EspFrameCache> esp_frames_{};
    PublishedBuffer<NadeHelperFrame> nade_frames_{};

    std::atomic<bool> running_{ false };
    std::atomic<bool> stop_requested_{ false };

    std::atomic<bool> menu_open_{ false };
    std::atomic<int> active_tab_{ 0 };
    std::atomic<bool> esp_enabled_{ true };
    std::atomic<bool> nade_enabled_{ true };
    std::atomic<bool> overlay_esp_draw_enabled_{ true };
    std::atomic<bool> overlay_nade_draw_enabled_{ true };
    std::atomic<bool> collect_player_bones_{ false };
    std::atomic<bool> map_vis_check_enabled_{ true };
    std::atomic<float> nade_activation_distance_{ 120.0f };
    std::atomic<int> projection_width_{ 1920 };
    std::atomic<int> projection_height_{ 1080 };

    std::atomic<std::uint64_t> settings_revision_{ 1 };
    std::atomic<std::uint64_t> invalidation_revision_{ 0 };

    std::thread entity_thread_{};
    std::thread esp_thread_{};
    std::thread nade_thread_{};
    std::thread asset_thread_{};

    mutable std::mutex wake_mutex_{};
    std::condition_variable wake_cv_{};
    std::atomic<std::uint64_t> wake_ticket_{ 0 };

    static constexpr int k_visuals_tab_index = 1;
    static constexpr int k_nade_tab_index = 2;

    void wake_all_() {
        wake_ticket_.fetch_add(1, std::memory_order_acq_rel);
        wake_cv_.notify_all();
    }

    bool wait_for_or_stop_(std::chrono::milliseconds duration) {
        if (stop_requested_.load(std::memory_order_acquire)) {
            return true;
        }
        const std::uint64_t observed_wake = wake_ticket_.load(std::memory_order_acquire);
        std::unique_lock<std::mutex> lock(wake_mutex_);
        wake_cv_.wait_for(lock, duration, [this, observed_wake]() {
            return stop_requested_.load(std::memory_order_acquire)
                || wake_ticket_.load(std::memory_order_acquire) != observed_wake;
        });
        return stop_requested_.load(std::memory_order_acquire);
    }

    bool should_run_esp_() const noexcept {
        if (!esp_enabled_.load(std::memory_order_acquire)) {
            return false;
        }
        if (overlay_esp_draw_enabled_.load(std::memory_order_acquire)) {
            return true;
        }
        if (!menu_open_.load(std::memory_order_acquire)) {
            return false;
        }
        return active_tab_.load(std::memory_order_acquire) == k_visuals_tab_index;
    }

    bool should_run_nade_() const noexcept {
        if (!nade_enabled_.load(std::memory_order_acquire)) {
            return false;
        }
        if (overlay_nade_draw_enabled_.load(std::memory_order_acquire)) {
            return true;
        }
        if (!menu_open_.load(std::memory_order_acquire)) {
            return false;
        }
        return active_tab_.load(std::memory_order_acquire) == k_nade_tab_index;
    }

    void entity_loop_() {
        {
            EntitySnapshot& back = entity_frames_.back_for_write();
            back.players.reserve(128);
            back.projectiles.reserve(256);
        }

        std::string last_map_name{};
        std::uint64_t local_frame_id = 0;
        std::uint64_t local_revision_seen = invalidation_revision_.load(std::memory_order_acquire);

        while (!stop_requested_.load(std::memory_order_acquire)) {
            if (callbacks_.collect_entities) {
                EntitySnapshot& local = entity_frames_.back_for_write();
                local.clear_reuse();
                const bool collect_player_bones = collect_player_bones_.load(std::memory_order_acquire);
                const bool map_vis_check_enabled = map_vis_check_enabled_.load(std::memory_order_acquire);
                callbacks_.collect_entities(local, collect_player_bones, map_vis_check_enabled);
                local.frame_id = ++local_frame_id;
                local.settings_revision = settings_revision_.load(std::memory_order_acquire);
                local.captured_at = std::chrono::steady_clock::now();

                entity_frames_.publish_back();
                wake_all_();

                // Map change or explicit setting invalidation invalidates downstream caches.
                if (local.map_name != last_map_name || local_revision_seen != invalidation_revision_.load(std::memory_order_acquire)) {
                    last_map_name = local.map_name;
                    local_revision_seen = invalidation_revision_.load(std::memory_order_acquire);
                    EspFrameCache blank_esp{};
                    NadeHelperFrame blank_nade{};
                    esp_frames_.back_for_write() = std::move(blank_esp);
                    esp_frames_.publish_back();
                    nade_frames_.back_for_write() = std::move(blank_nade);
                    nade_frames_.publish_back();
                }
            }

            std::chrono::milliseconds entity_sleep = intervals_.entity;
            std::uint32_t entity_token = 0;
            const EntitySnapshot* current = entity_frames_.acquire_front(entity_token);
            const bool in_game = current && current->in_game;
            entity_frames_.release_front(entity_token);
            if (!in_game) {
                entity_sleep = (std::max)(entity_sleep, std::chrono::milliseconds(20));
            }
            if (wait_for_or_stop_(entity_sleep)) {
                break;
            }
        }
    }

    void esp_loop_() {
        {
            EspFrameCache& back = esp_frames_.back_for_write();
            back.boxes.reserve(256);
            back.skeletons.reserve(128);
            back.labels.reserve(384);
            back.players.reserve(128);
            back.projectile_entries.reserve(256);
        }

        std::uint64_t last_entity_count = 0;
        std::uint64_t last_revision_seen = settings_revision_.load(std::memory_order_acquire);
        while (!stop_requested_.load(std::memory_order_acquire)) {
            if (!should_run_esp_()) {
                if (wait_for_or_stop_(intervals_.esp)) {
                    break;
                }
                continue;
            }

            const std::uint64_t current_entity_count = entity_frames_.publish_count();
            const std::uint64_t current_revision = settings_revision_.load(std::memory_order_acquire);
            if (current_entity_count == last_entity_count && current_revision == last_revision_seen) {
                if (wait_for_or_stop_(intervals_.esp)) {
                    break;
                }
                continue;
            }
            last_entity_count = current_entity_count;
            last_revision_seen = current_revision;

            if (!callbacks_.build_esp) {
                if (wait_for_or_stop_(intervals_.esp)) {
                    break;
                }
                continue;
            }

            std::uint32_t entity_token = 0;
            const EntitySnapshot* front = entity_frames_.acquire_front(entity_token);
            if (!front) {
                if (wait_for_or_stop_(intervals_.esp)) {
                    break;
                }
                continue;
            }

            EspFrameCache& back = esp_frames_.back_for_write();
            back.clear_reuse();
            callbacks_.build_esp(*front, back);
            back.source_frame_id = front->frame_id;
            back.settings_revision = current_revision;
            back.built_at = std::chrono::steady_clock::now();
            esp_frames_.publish_back();
            entity_frames_.release_front(entity_token);

            if (wait_for_or_stop_(intervals_.esp)) {
                break;
            }
        }
    }

    void nade_loop_() {
        {
            NadeHelperFrame& back = nade_frames_.back_for_write();
            back.trajectory.reserve(256);
            back.markers.reserve(256);
            back.suggestions.reserve(64);
        }

        std::uint64_t last_entity_count = 0;
        std::uint64_t last_revision_seen = settings_revision_.load(std::memory_order_acquire);
        while (!stop_requested_.load(std::memory_order_acquire)) {
            if (!should_run_nade_()) {
                if (wait_for_or_stop_(intervals_.nade)) {
                    break;
                }
                continue;
            }

            const std::uint64_t current_entity_count = entity_frames_.publish_count();
            const std::uint64_t current_revision = settings_revision_.load(std::memory_order_acquire);
            if (current_entity_count == last_entity_count && current_revision == last_revision_seen) {
                if (wait_for_or_stop_(intervals_.nade)) {
                    break;
                }
                continue;
            }
            last_entity_count = current_entity_count;
            last_revision_seen = current_revision;

            if (!callbacks_.build_nade) {
                if (wait_for_or_stop_(intervals_.nade)) {
                    break;
                }
                continue;
            }

            std::uint32_t entity_token = 0;
            const EntitySnapshot* front = entity_frames_.acquire_front(entity_token);
            if (!front) {
                if (wait_for_or_stop_(intervals_.nade)) {
                    break;
                }
                continue;
            }

            NadeHelperFrame& back = nade_frames_.back_for_write();
            back.clear_reuse();
            callbacks_.build_nade(
                *front,
                back,
                nade_activation_distance_.load(std::memory_order_acquire),
                projection_width_.load(std::memory_order_acquire),
                projection_height_.load(std::memory_order_acquire));
            back.source_frame_id = front->frame_id;
            back.settings_revision = current_revision;
            back.built_at = std::chrono::steady_clock::now();
            nade_frames_.publish_back();
            entity_frames_.release_front(entity_token);

            if (wait_for_or_stop_(intervals_.nade)) {
                break;
            }
        }
    }

    void asset_loop_() {
        while (!stop_requested_.load(std::memory_order_acquire)) {
            if (callbacks_.refresh_assets_low_prio) {
                callbacks_.refresh_assets_low_prio();
            }
            if (wait_for_or_stop_(intervals_.asset)) {
                break;
            }
        }
    }
};

} // namespace runtime::threading
