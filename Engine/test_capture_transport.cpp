#include "CaptureTransport.hpp"
#include <cstdlib>
using namespace scarlett::audio;
static void check(bool ok) { if (!ok) std::abort(); }
static void exercise(StereoCaptureQueue<5>& full, StereoCaptureQueue<5>& peer) {
    float a[]{1,2,3,4,5}, b[]{-1,-2,-3,-4,-5};
    float l[5]{}, r[5]{};
    for (int i=0; i<1000; ++i) {
        check(full.publish(a,b,5)==4);
        check(peer.publish(b,a,2)==2);
        check(peer.consume(l,r,5)==2);
        for (int j=0; j<5; ++j) {
            check(l[j]==(j<2 ? b[j] : 0) && r[j]==(j<2 ? a[j] : 0));
        }
        check(full.consume(l,r,2)==2);
        check(l[0]==1 && r[0]==-1 && l[1]==2 && r[1]==-2);
        check(full.publish(a,b,2)==2);
        check(full.consume(l,r,5)==4);
        for (int j=0; j<4; ++j) {
            const int k = (j+2)%4;
            check(l[j]==a[k] && r[j]==b[k]);
        }
        check(l[4]==0 && r[4]==0);
        check(full.dropped()==static_cast<unsigned>(i+1));
        check(peer.dropped()==0);
    }
}

int main() {
    CaptureTransport<5> first, second;
    exercise(first.broadcast, first.chatMic);
    exercise(second.chatMic, second.broadcast);
}
