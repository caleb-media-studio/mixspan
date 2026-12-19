#pragma once
#include <atomic>
#include <cstdint>
namespace scarlett::audio {
// One gate per bus. Serialized control thread; retain gate until callbacks join.
class CaptureGate {
    using Word = std::uint64_t;
    static_assert(std::atomic<Word>::is_always_lock_free);
    std::atomic<Word> state{4}; // closed, consumer, producer
public:
    // Capture the returned ticket at registration, never refresh in callbacks.
    Word start() noexcept {
        auto s = state.load();
        if ((s & 7) != 4 || (s >> 3) == (UINT64_MAX >> 3)) return 0;
        state.store(s + 4);
        return s + 4;
    }
    void close() noexcept { state.fetch_or(4); }
    bool drained() const noexcept { return (state.load() & 7) == 4; }
    template<bool Producer, class F>
    bool run(Word ticket, F work) noexcept {
        static_assert(noexcept(work()));
        constexpr Word bit = Producer ? 1 : 2;
        auto s = state.load();
        // Ignore only the opposite role's occupancy.
        // Even a valid ticket can fail under peer churn. Never spin in the
        // caller: drop the producer block or silence the consumer output.
        constexpr unsigned maxAttempts = 4;
        for (unsigned attempt = 0; attempt < maxAttempts; ++attempt) {
            if (!ticket || (ticket & 7) || (s & ~(3 - bit)) != ticket)
                return false;
            if (state.compare_exchange_strong(s, s | bit)) {
                work();
                state.fetch_and(~bit);
                return true;
            }
        }
        return false;
    }
};
}
