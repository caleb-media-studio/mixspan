#include "CaptureTransport.hpp"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>

using namespace scarlett::audio;
static void check(bool ok) { if (!ok) std::abort(); }
constexpr std::size_t batches = 20000;
constexpr std::size_t block = 11;
static void run(bool broadcastInterleaved, bool chatInterleaved) {
    CaptureTransport<17> transport;
    std::atomic<bool> done{false};
    std::size_t accepted[2]{}, received[2]{};
    auto reader = [&](auto& queue, int sign, std::size_t& total, bool interleaved) {
        float l[7], r[7], packed[16];
        float last = 0;
        auto drain = [&] {
            std::size_t n;
            if (interleaved) {
                for (auto& sample : packed) sample = 1234567;
                n = queue.consumeInterleaved(packed + 1, 7);
                check(packed[0] == 1234567 && packed[15] == 1234567);
                for (std::size_t i = 0; i < 7; ++i) {
                    l[i] = packed[2*i+1];
                    r[i] = packed[2*i+2];
                }
            } else {
                n = queue.consume(l, r, 7);
            }
            check(n <= 7);
            for (std::size_t i = 0; i < n; ++i) {
                check(l[i] * sign > last && r[i] == -l[i]);
                last = l[i] * sign;
            }
            for (auto i = n; i < 7; ++i) check(l[i] == 0 && r[i] == 0);
            total += n;
            return n;
        };
        while (!done.load(std::memory_order_acquire)) {
            if (!drain()) std::this_thread::yield();
        }
        while (drain()) {}
    };
    // Force initial overflow independently of scheduler timing.
    float l[block], r[block];
    auto publish = [&](std::size_t batch) {
        for (std::size_t i = 0; i < block; ++i) {
            l[i] = static_cast<float>(batch * block + i + 1);
            r[i] = -l[i];
        }
        accepted[0] += transport.broadcast.publish(l, r, block);
        accepted[1] += transport.chatMic.publish(r, l, block);
    };
    publish(0);
    publish(1);
    std::thread a([&] { reader(transport.broadcast, 1, received[0], broadcastInterleaved); });
    std::thread b([&] { reader(transport.chatMic, -1, received[1], chatInterleaved); });
    for (std::size_t i = 2; i < batches; ++i) {
        publish(i);
        if (i % 8 == 0) std::this_thread::yield();
    }
    done.store(true, std::memory_order_release);
    a.join();
    b.join();
    check(received[0] == accepted[0] && received[1] == accepted[1]);
    check(accepted[0] + transport.broadcast.dropped() == batches * block);
    check(accepted[1] + transport.chatMic.dropped() == batches * block);
    check(transport.broadcast.dropped() >= 6 && transport.chatMic.dropped() >= 6);
    std::printf("%s/%s: Broadcast received %zu; Chat Mic received %zu; attempted %zu each\n",
                broadcastInterleaved ? "interleaved" : "planar",
                chatInterleaved ? "interleaved" : "planar",
                received[0], received[1], batches * block);
}

int main() {
    run(false, false);
    run(true, true);
    run(true, false);
    run(false, true);
}
