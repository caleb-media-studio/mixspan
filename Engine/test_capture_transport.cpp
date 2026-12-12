#include "CaptureTransport.hpp"
#include <cstdlib>
using namespace scarlett::audio;
static void check(bool ok) { if (!ok) std::abort(); }
int main() {
    CaptureTransport<5> transport;
    float a[]{1,2,3,4,5}, b[]{-1,-2,-3,-4,-5};
    float l[5]{}, r[5]{};
    for (int i=0; i<1000; ++i) {
        check(transport.broadcast.publish(a,b,5)==4);
        check(transport.chatMic.publish(b,a,2)==2);
        check(transport.chatMic.consume(l,r,5)==2);
        check(l[0]==-1 && r[1]==2 && l[2]==0 && r[4]==0);
        check(transport.broadcast.consume(l,r,2)==2);
        check(l[0]==1 && r[1]==-2);
        check(transport.broadcast.publish(a,b,2)==2);
        check(transport.broadcast.consume(l,r,5)==4);
        check(l[0]==3 && r[1]==-4 && l[2]==1 && r[3]==-2);
        check(l[4]==0 && r[4]==0);
        check(transport.broadcast.dropped()==static_cast<unsigned>(i+1));
        check(transport.chatMic.dropped()==0);
    }
    // Restart with unread data, wrapped positions and different drop counts.
    check(transport.broadcast.publish(a,b,5)==4);
    check(transport.broadcast.consume(l,r,2)==2);
    check(transport.broadcast.publish(a,b,2)==2);
    check(transport.chatMic.publish(b,a,5)==4);
    transport.resetQuiescent();
    check(transport.broadcast.dropped()==0 && transport.chatMic.dropped()==0);
    check(transport.broadcast.consume(l,r,5)==0);
    for(int i=0;i<5;++i) check(l[i]==0 && r[i]==0);
    check(transport.chatMic.consume(l,r,5)==0);
    for(int i=0;i<5;++i) check(l[i]==0 && r[i]==0);
    check(transport.broadcast.publish(b,a,2)==2);
    check(transport.broadcast.consume(l,r,5)==2);
    check(l[0]==-1 && r[1]==2 && l[2]==0 && r[4]==0);
    check(transport.chatMic.publish(a,b,2)==2);
    check(transport.chatMic.consume(l,r,5)==2);
    check(l[0]==1 && r[1]==-2 && l[2]==0 && r[4]==0);
    transport.resetQuiescent();
    float interleaved[12]{};
    interleaved[10]=99; interleaved[11]=98;
    for (int i=0; i<1000; ++i) {
        check(transport.broadcast.publish(a,b,4)==4);
        check(transport.chatMic.publish(b,a,2)==2);
        check(transport.broadcast.consumeInterleaved(interleaved,2)==2);
        check(interleaved[0]==1 && interleaved[1]==-1);
        check(interleaved[2]==2 && interleaved[3]==-2);
        check(transport.broadcast.publish(a,b,2)==2);
        check(transport.chatMic.consumeInterleaved(interleaved,5)==2);
        check(interleaved[0]==-1 && interleaved[1]==1);
        check(interleaved[2]==-2 && interleaved[3]==2);
        for(int j=4;j<10;++j) check(interleaved[j]==0);
        check(transport.broadcast.consumeInterleaved(interleaved,5)==4);
        check(interleaved[0]==3 && interleaved[1]==-3);
        check(interleaved[2]==4 && interleaved[3]==-4);
        check(interleaved[4]==1 && interleaved[5]==-1);
        check(interleaved[6]==2 && interleaved[7]==-2);
        check(interleaved[8]==0 && interleaved[9]==0);
        check(interleaved[10]==99 && interleaved[11]==98);
        check(transport.broadcast.consumeInterleaved(nullptr,0)==0);
    }
    transport.resetQuiescent();
}
