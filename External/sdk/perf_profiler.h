#pragma once

#include <atomic>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace perf {

    enum class Section : std::size_t {
        Frame = 0,
        Messages,
        MapDebug,
        OverlaySync,
        InputMode,
        BeginFrame,
        EspRender,
        EspCollect,
        EspVisibilityCache,
        EspTextLayout,
        EspPlayers,
        EspWorldItems,
        EspWidgets,
        EspProjectiles,
        NadeRender,
        MenuRender,
        MenuBackground,
        MenuWidgets,
        OverlaySubmit,
        Present,
        Triggerbot,
        Aimbot,
        CombatVisibilityCache,
        Misc,
        NadeLogic,
        FramePacing,
        IdleSleep,
        Count
    };

    enum class StartupStage : std::size_t {
        ConfigAutoload = 0,
        ProcessAttach,
        ClientResolve,
        MapPreload,
        OverlayWindow,
        D3DInit,
        UiInit,
        FontLoad,
        IconPreload,
        StartupSummary,
        Count
    };

    struct SectionStats {
        double last_ms{ 0.0 };
        double avg_ms{ 0.0 };
        double max_ms{ 0.0 };
        std::uint64_t hits{ 0 };
    };

    struct StartupStats {
        double last_ms{ 0.0 };
        double max_ms{ 0.0 };
        bool recorded{ false };
    };

    struct Snapshot {
        std::array<SectionStats, static_cast<std::size_t>(Section::Count)> sections{};
        std::array<StartupStats, static_cast<std::size_t>(StartupStage::Count)> startup{};
        double frame_budget_ms{ 0.0 };
        double estimated_fps{ 0.0 };
        std::uint64_t frame_index{ 0 };
    };

    inline constexpr std::array<std::string_view, static_cast<std::size_t>(Section::Count)> k_section_names{
        "frame",
        "messages",
        "map debug",
        "overlay sync",
        "input mode",
        "begin frame",
        "esp render",
        "esp collect",
        "esp visibility cache",
        "esp text layout",
        "esp players",
        "esp world items",
        "esp widgets",
        "esp projectiles",
        "nade render",
        "menu render",
        "menu background",
        "menu widgets",
        "overlay submit",
        "present",
        "triggerbot",
        "aimbot",
        "combat visibility cache",
        "misc",
        "nade logic",
        "frame pacing",
        "idle sleep"
    };

    inline constexpr std::array<std::string_view, static_cast<std::size_t>(StartupStage::Count)> k_startup_names{
        "config autoload",
        "process attach",
        "client resolve",
        "map preload",
        "overlay window",
        "d3d init",
        "ui init",
        "font load",
        "icon preload",
        "startup summary"
    };

    class Profiler {
    public:
        void add_sample(Section section, double ms) noexcept {
            AtomicSectionStats& stats = m_sections[static_cast<std::size_t>(section)];
            const std::uint64_t hits_before = stats.hits.fetch_add(1, std::memory_order_acq_rel);
            const double prev_avg = stats.avg_ms.load(std::memory_order_relaxed);
            const double next_avg = (hits_before == 0) ? ms : (prev_avg * 0.90 + ms * 0.10);
            stats.last_ms.store(ms, std::memory_order_release);
            stats.avg_ms.store(next_avg, std::memory_order_release);

            double observed_max = stats.max_ms.load(std::memory_order_acquire);
            while (ms > observed_max
                && !stats.max_ms.compare_exchange_weak(
                    observed_max,
                    ms,
                    std::memory_order_release,
                    std::memory_order_acquire)) {
            }
        }

        void mark_startup(StartupStage stage, double ms) noexcept {
            AtomicStartupStats& stats = m_startup[static_cast<std::size_t>(stage)];
            stats.last_ms.store(ms, std::memory_order_release);

            double observed_max = stats.max_ms.load(std::memory_order_acquire);
            while (ms > observed_max
                && !stats.max_ms.compare_exchange_weak(
                    observed_max,
                    ms,
                    std::memory_order_release,
                    std::memory_order_acquire)) {
            }
            stats.recorded.store(true, std::memory_order_release);
        }

        void end_frame(double frame_budget_ms) noexcept {
            m_frame_budget_ms.store(frame_budget_ms, std::memory_order_release);
            const double frame_ms = m_sections[static_cast<std::size_t>(Section::Frame)].last_ms.load(std::memory_order_acquire);
            const double estimated_fps = frame_ms > 0.0001 ? (1000.0 / frame_ms) : 0.0;
            m_estimated_fps.store(estimated_fps, std::memory_order_release);
            m_frame_index.fetch_add(1, std::memory_order_acq_rel);
        }

        [[nodiscard]] Snapshot snapshot() const noexcept {
            Snapshot out{};
            for (std::size_t i = 0; i < m_sections.size(); ++i) {
                const AtomicSectionStats& in = m_sections[i];
                SectionStats& dst = out.sections[i];
                dst.last_ms = in.last_ms.load(std::memory_order_acquire);
                dst.avg_ms = in.avg_ms.load(std::memory_order_acquire);
                dst.max_ms = in.max_ms.load(std::memory_order_acquire);
                dst.hits = in.hits.load(std::memory_order_acquire);
            }
            for (std::size_t i = 0; i < m_startup.size(); ++i) {
                const AtomicStartupStats& in = m_startup[i];
                StartupStats& dst = out.startup[i];
                dst.last_ms = in.last_ms.load(std::memory_order_acquire);
                dst.max_ms = in.max_ms.load(std::memory_order_acquire);
                dst.recorded = in.recorded.load(std::memory_order_acquire);
            }
            out.frame_budget_ms = m_frame_budget_ms.load(std::memory_order_acquire);
            out.estimated_fps = m_estimated_fps.load(std::memory_order_acquire);
            out.frame_index = m_frame_index.load(std::memory_order_acquire);
            return out;
        }

    private:
        struct AtomicSectionStats {
            std::atomic<double> last_ms{ 0.0 };
            std::atomic<double> avg_ms{ 0.0 };
            std::atomic<double> max_ms{ 0.0 };
            std::atomic<std::uint64_t> hits{ 0 };
        };

        struct AtomicStartupStats {
            std::atomic<double> last_ms{ 0.0 };
            std::atomic<double> max_ms{ 0.0 };
            std::atomic<bool> recorded{ false };
        };

        std::array<AtomicSectionStats, static_cast<std::size_t>(Section::Count)> m_sections{};
        std::array<AtomicStartupStats, static_cast<std::size_t>(StartupStage::Count)> m_startup{};
        std::atomic<double> m_frame_budget_ms{ 0.0 };
        std::atomic<double> m_estimated_fps{ 0.0 };
        std::atomic<std::uint64_t> m_frame_index{ 0 };
    };

    inline Profiler g_profiler{};

    inline Snapshot GetSnapshot() noexcept {
        return g_profiler.snapshot();
    }

    inline void AddSample(Section section, double ms) noexcept {
        g_profiler.add_sample(section, ms);
    }

    inline void MarkStartup(StartupStage stage, double ms) noexcept {
        g_profiler.mark_startup(stage, ms);
    }

    inline void EndFrame(double frame_budget_ms) noexcept {
        g_profiler.end_frame(frame_budget_ms);
    }

    class ScopeTimer {
    public:
        explicit ScopeTimer(Section section) noexcept
            : m_section(section), m_start(std::chrono::steady_clock::now()) {}

        ~ScopeTimer() {
            const auto end = std::chrono::steady_clock::now();
            const double ms = std::chrono::duration<double, std::milli>(end - m_start).count();
            AddSample(m_section, ms);
        }

    private:
        Section m_section;
        std::chrono::steady_clock::time_point m_start;
    };
}
