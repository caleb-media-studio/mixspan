#pragma once
// Original MixSpan PCM handoff. One render producer and one consumer per bus.
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace scarlett::audio {
template<std::size_t Capacity>
class StereoCaptureQueue {
    static_assert(Capacity > 1);
    static_assert(std::atomic<std::size_t>::is_always_lock_free);
    struct Frame { float left, right; };
    std::array<Frame, Capacity> frames_{};
    alignas(64) std::atomic<std::size_t> read_{0};
    alignas(64) std::atomic<std::size_t> write_{0};
    std::atomic<std::size_t> dropped_{0};
public:
    // Capacity minus one usable frames. Drop newest frames when full.
    // All buffers must contain count valid samples.
    std::size_t publish(const float* left, const float* right,
                        std::size_t count) noexcept {
        auto w = write_.load(std::memory_order_relaxed);
        const auto r = read_.load(std::memory_order_acquire);
        std::size_t n = 0;
        for (; n < count; ++n) {
            const auto next = (w + 1) % Capacity;
            if (next == r) break;
            frames_[w] = {left[n], right[n]};
            w = next;
        }
        write_.store(w, std::memory_order_release);
        dropped_.fetch_add(count - n, std::memory_order_relaxed);
        return n;
    }
    // Return actual frames consumed; silence-fill any missing frames.
    std::size_t consume(float* left, float* right, std::size_t count) noexcept {
        auto r = read_.load(std::memory_order_relaxed);
        const auto w = write_.load(std::memory_order_acquire);
        std::size_t n = 0;
        for (; n < count && r != w; ++n) {
            left[n] = frames_[r].left;
            right[n] = frames_[r].right;
            r = (r + 1) % Capacity;
        }
        read_.store(r, std::memory_order_release);
        for (auto i = n; i < count; ++i) left[i] = right[i] = 0;
        return n;
    }
    std::size_t dropped() const noexcept {
        return dropped_.load(std::memory_order_relaxed);
    }
};
template<std::size_t Capacity>
struct CaptureTransport {
    StereoCaptureQueue<Capacity> broadcast;
    StereoCaptureQueue<Capacity> chatMic;
};
}
