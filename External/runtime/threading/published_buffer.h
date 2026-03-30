#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <thread>

namespace runtime::threading {

// Single-writer / single-reader triple buffer with optional borrowed-front access.
// Writer mutates the current back buffer and publishes atomically.
// Reader may either copy front data or borrow a stable pointer for the duration of a render pass.
template <typename T>
class PublishedBuffer {
public:
    PublishedBuffer() = default;
    ~PublishedBuffer() = default;

    PublishedBuffer(const PublishedBuffer&) = delete;
    PublishedBuffer& operator=(const PublishedBuffer&) = delete;

    T& back_for_write() noexcept {
        return frames_[back_index_];
    }

    void publish_back() noexcept {
        const std::uint32_t new_front = back_index_;
        front_index_.store(new_front, std::memory_order_release);
        publish_count_.fetch_add(1, std::memory_order_acq_rel);

        const std::uint32_t reader = reader_index_.load(std::memory_order_acquire);
        std::uint32_t next_back = k_no_reader;
        for (std::uint32_t idx = 0; idx < static_cast<std::uint32_t>(frames_.size()); ++idx) {
            if (idx == new_front || idx == reader) {
                continue;
            }
            next_back = idx;
            break;
        }
        if (next_back == k_no_reader) {
            for (std::uint32_t idx = 0; idx < static_cast<std::uint32_t>(frames_.size()); ++idx) {
                if (idx != new_front) {
                    next_back = idx;
                    break;
                }
            }
        }
        back_index_ = next_back;
    }

    void copy_front(T& out) const noexcept {
        const std::uint32_t front = front_index_.load(std::memory_order_acquire);
        out = frames_[front];
    }

    [[nodiscard]] std::uint64_t publish_count() const noexcept {
        return publish_count_.load(std::memory_order_acquire);
    }

    [[nodiscard]] const T* acquire_front(std::uint32_t& out_token) const noexcept {
        while (true) {
            const std::uint32_t front = front_index_.load(std::memory_order_acquire);
            reader_index_.store(front, std::memory_order_release);
            if (front_index_.load(std::memory_order_acquire) == front) {
                out_token = front;
                return &frames_[front];
            }
            std::this_thread::yield();
        }
    }

    void release_front(std::uint32_t token) const noexcept {
        if (reader_index_.load(std::memory_order_acquire) == token) {
            reader_index_.store(k_no_reader, std::memory_order_release);
        }
    }

private:
    static constexpr std::uint32_t k_no_reader = 0xFFFFFFFFu;
    std::array<T, 3> frames_{};
    std::atomic<std::uint32_t> front_index_{ 0 };
    std::uint32_t back_index_{ 1 };
    mutable std::atomic<std::uint32_t> reader_index_{ k_no_reader };
    std::atomic<std::uint64_t> publish_count_{ 0 };
};

} // namespace runtime::threading
