#include "CaptureTransport.hpp"
#include <atomic>
#include <cstdlib>
#include <thread>
#include <vector>
using namespace scarlett::audio;
static void check(bool ok) { if (!ok) std::abort(); }
// Lifecycle regression: reset only a stopped bus, leaving its peer intact.
static void checkIndependentReset() {
    CaptureTransport<4> transport;
    const float l[] = {1, 2, 3, 4}, r[] = {-1, -2, -3, -4};
    for (int round = 0; round < 100; ++round) {
        auto& reset = round % 2 ? transport.chatMic : transport.broadcast;
        auto& peer = round % 2 ? transport.broadcast : transport.chatMic;
        check(reset.publish(l, r, 4) == 3);
        check(peer.publish(r, l, 4) == 3);
        float a[4], b[4], packed[8];
        check(reset.consume(a, b, 1) == 1);
        check(peer.consume(a, b, 1) == 1);
        check(peer.publish(r + 3, l + 3, 1) == 1);
        reset.resetQuiescent();
        check(reset.dropped() == 0 && peer.dropped() == 1);
        check(reset.consumeInterleaved(packed, 4) == 0);
        for (float sample : packed) check(sample == 0);
        check(peer.consumeInterleaved(packed, 4) == 3);
        for (int i = 0; i < 3; ++i) {
            check(packed[2*i] == r[i+1] && packed[2*i+1] == l[i+1]);
        }
        check(packed[6] == 0 && packed[7] == 0);
        check(reset.publish(l + 3, r + 3, 1) == 1);
        check(reset.consume(a, b, 4) == 1 && a[0] == 4 && b[0] == -4);
        for (int i = 1; i < 4; ++i) check(a[i] == 0 && b[i] == 0);
        transport.resetQuiescent();
    }
}
int main() {
    checkIndependentReset();
    constexpr std::size_t count = 8192;
    CaptureTransport<count + 1> transport;
    std::vector<float> l(count), r(count);
    for (std::size_t i=0; i<count; ++i) { l[i]=float(i+1); r[i]=-l[i]; }
    for (int round=0; round<100; ++round) {
        check(transport.broadcast.publish(l.data(),r.data(),count)==count);
        check(transport.chatMic.publish(r.data(),l.data(),1)==1);
        std::atomic<int> ready{0};
        std::vector<float> a(count), b(count), packed(2*count);
        std::size_t n=0,m=0;
        auto start=[&] { ready.fetch_add(1); while(ready.load()!=2) std::this_thread::yield(); };
        std::thread first([&]{start(); n=transport.broadcast.consume(a.data(),b.data(),count);});
        std::thread second([&]{start(); m=transport.broadcast.consumeInterleaved(packed.data(),count);});
        float x=0,y=0;
        check(transport.chatMic.consume(&x,&y,1)==1 && x==-1 && y==1);
        first.join(); second.join();
        check(n+m==count);
        for(std::size_t i=0;i<count;++i) {
            check(a[i]==(i<n?l[i]:0) && b[i]==(i<n?r[i]:0));
            check(packed[2*i]==(i<m?l[i]:0) && packed[2*i+1]==(i<m?r[i]:0));
        }
        transport.resetQuiescent();
    }
}
