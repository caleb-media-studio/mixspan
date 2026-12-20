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
    // Tickets must not outlive their gate, including across address reuse.
    class Ticket {
        friend class CaptureGate;
        const CaptureGate* owner;
        Word generation;
        Ticket(const CaptureGate* gate, Word value) noexcept
            : owner(gate), generation(value) {}
    public:
        Ticket() noexcept : owner(nullptr), generation(0) {}
        explicit operator bool() const noexcept { return owner != nullptr; }
    };
    // Capture the returned ticket at registration, never refresh in callbacks.
    Ticket start() noexcept {
        auto s = state.load();
        if ((s & 7) != 4 || (s >> 3) == (UINT64_MAX >> 3)) return {};
        state.store(s + 4);
        return Ticket(this, s + 4);
    }
    void close() noexcept { state.fetch_or(4); }
    bool drained() const noexcept { return (state.load() & 7) == 4; }
    template<bool Producer, class F>
    bool run(Ticket ticket, F&& work) noexcept {
        return admit<Producer>(ticket, work, [](auto& a, Word& expected, Word desired) noexcept {
            return a.compare_exchange_strong(expected, desired);
        });
    }
private:
    friend struct CaptureGateProbe;
    template<bool Producer, class F, class Cas>
    bool admit(Ticket ticket, F& work, Cas cas) noexcept {
        if (ticket.owner != this) return false;
        static_assert(noexcept(work()));
        constexpr Word bit = Producer ? 1 : 2;
        auto s = state.load();
        // Ignore only the opposite role's occupancy.
        // Even a valid ticket can fail under peer churn. Never spin in the
        // caller: drop the producer block or silence the consumer output.
        constexpr unsigned maxAttempts = 4;
        for (unsigned attempt = 0; attempt < maxAttempts; ++attempt) {
            if ((s & ~(3 - bit)) != ticket.generation)
                return false;
            if (cas(state, s, s | bit)) {
                work();
                state.fetch_and(~bit);
                return true;
            }
        }
        return false;
    }
};
}
