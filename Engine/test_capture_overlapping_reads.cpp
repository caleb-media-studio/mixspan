#include "CaptureTransport.hpp"
#include <atomic>
#include <cstdlib>
#include <thread>
#include <vector>
using namespace scarlett::audio;
static void check(bool ok) { if (!ok) std::abort(); }
int main() {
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
