#include "CaptureGate.hpp"
#include "CaptureTransport.hpp"
#include <barrier>
#include <cstdlib>
#include <thread>

static void check(bool ok) {
    if (!ok) std::abort();
}

using Queue = scarlett::audio::StereoCaptureQueue<8>;

static void exercise(Queue& idle, Queue& live) {
    std::barrier sync(2);
    constexpr int rounds = 4096;
    std::thread reader([&] {
        for (int i = 1; i <= rounds; ++i) {
            sync.arrive_and_wait();
            float out[2]{};
            check(live.consumeInterleaved(out, 1) == 1);
            check(out[0] == i && out[1] == -i);
            sync.arrive_and_wait();
            // This sentinel must survive reset regardless of thread scheduling.
            check(live.consumeInterleaved(out, 1) == 1);
            check(out[0] == -i && out[1] == i);
        }
    });
    for (int i = 1; i <= rounds; ++i) {
        float l = float(i), r = -l;
        check(live.publish(&l, &r, 1) == 1);
        check(live.publish(&r, &l, 1) == 1);
        check(idle.publish(&r, &l, 1) == 1);
        sync.arrive_and_wait();
        idle.resetQuiescent();
        sync.arrive_and_wait();
        check(idle.consume(&l, &r, 1) == 0);
        check(l == 0 && r == 0);
    }
    reader.join();
}

static void retirement(Queue& bus, Queue& peer) {
    scarlett::audio::CaptureGate gate;
    const auto old = gate.start();
    std::barrier phase(2);
    auto noop = []() noexcept {};
    std::thread reader([&] {
        check(gate.run<false>(old, [&]() noexcept {
            phase.arrive_and_wait();
            phase.arrive_and_wait();
            float out[2]{};
            check(bus.consumeInterleaved(out, 1) == 1);
            check(out[0] == 3 && out[1] == -3);
        }));
    });
    phase.arrive_and_wait();
    float l = 3, r = -3;
    check(!gate.run<false>(old, noop));
    check(gate.run<true>(old, [&]() noexcept {
        check(bus.publish(&l, &r, 1) == 1);
    }));
    gate.close();
    check(!gate.drained() && !gate.start());
    check(!gate.run<true>(old, noop));
    check(peer.publish(&r, &l, 1) == 1);
    float out[2]{};
    check(peer.consumeInterleaved(out, 1) == 1);
    check(out[0] == -3 && out[1] == 3);
    phase.arrive_and_wait();
    reader.join();
    check(gate.drained());
    bus.resetQuiescent();
    const auto current = gate.start();
    check(!gate.run<false>(old, noop));
    check(gate.run<false>(current, noop));
    gate.close();
}

static void ticketIsolation() {
    scarlett::audio::CaptureGate a, b;
    for (int session = 0; session < 2; ++session) {
        const auto x = a.start(), y = b.start();
        int calls = 0;
        auto count = [&]() noexcept { ++calls; };
        check(!a.run<true>(y, count));
        check(!a.run<false>(y, count));
        check(!b.run<true>(x, count));
        check(!b.run<false>(x, count));
        check(calls == 0);
        check(a.run<true>(x, count) && a.run<false>(x, count));
        check(b.run<true>(y, count) && b.run<false>(y, count));
        check(calls == 4);
        a.close();
        b.close();
        check(a.drained() && b.drained());
    }
}

static void borrowedCallback() {
    struct Probe {
        Probe() = default;
        Probe(const Probe&) = delete;
        int calls = 0;
        void operator()() & noexcept { ++calls; }
    } probe;
    scarlett::audio::CaptureGate gate;
    auto ticket = gate.start();
    check(gate.run<true>(ticket, probe));
    check(gate.run<false>(ticket, probe));
    check(probe.calls == 2);
    gate.close();
    check(!gate.run<true>(ticket, probe));
    check(probe.calls == 2 && gate.drained());
}

// Deterministic overlap: releasing the peer must not release the outer role.
template<bool Outer>
static void nestedOwnership() {
    scarlett::audio::CaptureGate gate;
    const auto ticket = gate.start();
    auto forbidden = []() noexcept { std::abort(); };
    unsigned visits = 0;
    check(gate.run<Outer>(ticket, [&]() noexcept {
        check(gate.run<!Outer>(ticket, [&]() noexcept {
            ++visits;
            check(!gate.run<Outer>(ticket, forbidden));
            check(!gate.run<!Outer>(ticket, forbidden));
        }));
        check(!gate.run<Outer>(ticket, forbidden));
        gate.close();
        check(!gate.drained());
        check(!gate.start());
    }));
    check(visits == 1 && gate.drained());
    const auto next = gate.start();
    check(gate.run<Outer>(next, [&]() noexcept { ++visits; }));
    check(visits == 2);
    gate.close();
    check(gate.drained());
}

namespace scarlett::audio {
struct CaptureGateProbe {
    template<bool P> static bool restartDuringAdmission(unsigned at) {
        CaptureGate gate;
        auto old = gate.start();
        CaptureGate::Ticket fresh;
        unsigned attempts = 0, ran = 0;
        auto work = [&]() noexcept { ++ran; };
        auto cas = [&](auto& state, auto& expected, auto desired) noexcept {
            if (++attempts < at) {
                // Force a real mismatch, then retire the simulated peer.
                constexpr unsigned peer = P ? 2 : 1;
                // Odd attempts observe entry, even attempts observe departure.
                // Keep the failed CAS snapshot intact across retries.
                if (attempts % 2) state.fetch_or(peer);
                bool acquired = state.compare_exchange_strong(expected, desired);
                state.fetch_and(~std::uint64_t(peer));
                return acquired;
            }
            gate.close();
            fresh = gate.start();
            return state.compare_exchange_strong(expected, desired);
        };
        if (gate.admit<P>(old, work, cas) || attempts != at || ran || !fresh)
            return false;
        if (!gate.run<P>(fresh, work) || ran != 1) return false;
        gate.close();
        return gate.drained();
    }

    template<bool P> static bool check(unsigned flips) {
        CaptureGate gate;
        auto ticket = gate.start();
        unsigned calls = 0, ran = 0;
        auto work = [&]() noexcept { ++ran; };
        auto cas = [&](auto& state, auto& expected, auto desired) noexcept {
            // Toggle only the peer's occupancy immediately before the real CAS.
            if (++calls <= flips) state.fetch_xor(P ? 2 : 1);
            return state.compare_exchange_strong(expected, desired);
        };
        bool ok = gate.admit<P>(ticket, work, cas);
        if (calls != 4 || ok != (flips == 3) || ran != unsigned(ok)) return false;
        if (!gate.run<P>(ticket, work) || ran != unsigned(ok) + 1) return false;
        gate.close();
        return gate.drained() == (flips == 4);
    }
};
}

int main() {
    using Probe = scarlett::audio::CaptureGateProbe;
    for (unsigned at = 1; at <= 4; ++at) {
        check(Probe::restartDuringAdmission<true>(at));
        check(Probe::restartDuringAdmission<false>(at));
    }
    check(Probe::check<true>(3));
    check(Probe::check<false>(3));
    check(Probe::check<true>(4));
    check(Probe::check<false>(4));
    nestedOwnership<true>();
    nestedOwnership<false>();
    borrowedCallback();
    ticketIsolation();
    scarlett::audio::CaptureTransport<8> buses;
    retirement(buses.broadcast, buses.chatMic);
    exercise(buses.broadcast, buses.chatMic);
    exercise(buses.chatMic, buses.broadcast);
}
