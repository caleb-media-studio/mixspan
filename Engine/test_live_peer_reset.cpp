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

int main() {
    scarlett::audio::CaptureTransport<8> buses;
    exercise(buses.broadcast, buses.chatMic);
    exercise(buses.chatMic, buses.broadcast);
}
