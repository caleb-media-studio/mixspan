#include "MatrixEngine.hpp"
#include <array>
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>
using namespace scarlett::audio;
using Frame=std::array<float,256>;
struct Fixture {
    MatrixEngine engine;
    std::array<Frame,N> il{},ir{};
    std::array<Frame,M> ol{},orr{};
    std::array<Input,N> inputs()const{
        std::array<Input,N> v{};
        for(size_t i=0;i<N;i++)v[i]={il[i].data(),ir[i].data()};
        return v;
    }
    std::array<Output,M> outputs(){
        std::array<Output,M> v{};
        for(size_t i=0;i<M;i++)v[i]={ol[i].data(),orr[i].data()};
        return v;
    }
    void render(){assert(engine.render(inputs(),outputs(),256));}
};
bool eq(float a,float b){return std::fabs(a-b)<0.0001f;}
int main(){
    Fixture t;
    t.il[id(Source::Game)].fill(.5f);
    t.ir[id(Source::Game)].fill(-.5f);
    t.il[id(Source::Mic)].fill(.2f);
    t.ir[id(Source::Mic)].fill(.2f);
    t.render();
    assert(eq(t.ol[id(Bus::Monitor)][0],.5f));
    assert(eq(t.ol[id(Bus::Broadcast)][0],.2f));
    assert(eq(t.ol[id(Bus::ChatMic)][0],.2f));
    assert(eq(t.ol[id(Bus::Recorder)][0],0.f));
    assert(t.engine.queue({Command::Kind::Send,static_cast<uint8_t>(id(Source::Game)),
                            static_cast<uint8_t>(id(Bus::Broadcast)),.4f}));
    t.render();
    assert(eq(t.ol[id(Bus::Broadcast)][0],.4f));
    assert(eq(t.ol[id(Bus::Monitor)][0],.5f));
    assert(!t.engine.queue({Command::Kind::Send,static_cast<uint8_t>(id(Source::Chat)),
                             static_cast<uint8_t>(id(Bus::ChatMic)),1.f}));
    assert(t.engine.queue({Command::Kind::SourceMute,
                            static_cast<uint8_t>(id(Source::Game)),0,1.f}));
    t.render();
    assert(eq(t.ol[id(Bus::Monitor)][0],0.f));
    assert(eq(t.ol[id(Bus::Broadcast)][0],.2f));
    assert(t.engine.queue({Command::Kind::BusMute,0,
                            static_cast<uint8_t>(id(Bus::Broadcast)),1.f}));
    t.render();
    assert(eq(t.ol[id(Bus::Broadcast)][0],0.f));
    assert(eq(t.ol[id(Bus::ChatMic)][0],.2f));
    assert(!t.engine.queue({Command::Kind::SourceGain,0,0,1.25f}));
    assert(!t.engine.render(t.inputs(),t.outputs(),8193));
    auto invalid=t.outputs();invalid[0].r=nullptr;
    assert(!t.engine.render(t.inputs(),invalid,256));
    for(unsigned i=0;i<256;++i){
        const auto bus=static_cast<Bus>(i);
        const float expected=i==id(Bus::ChatMic)?.2f:0.f;
        assert(eq(t.engine.peak(bus),expected));
    }
    // Fill and drain the ring repeatedly, including index wraparound.
    Fixture q;
    q.il[id(Source::Game)].fill(1.f);
    q.ir[id(Source::Game)].fill(-1.f);
    for(int cycle=0;cycle<4;cycle++){
        for(int i=0;i<255;i++){
            const float gain=static_cast<float>(i)/254.f;
            assert(q.engine.queue({Command::Kind::SourceGain,
                static_cast<uint8_t>(id(Source::Game)),0,gain}));
        }
        assert(!q.engine.queue({Command::Kind::SourceGain,
            static_cast<uint8_t>(id(Source::Game)),0,0.f}));
        q.render();
        assert(eq(q.ol[id(Bus::Monitor)][0],1.f));
        assert(eq(q.orr[id(Bus::Monitor)][0],-1.f));
        assert(q.engine.queue({Command::Kind::SourceGain,
            static_cast<uint8_t>(id(Source::Game)),0,.25f}));
        q.render();
        assert(eq(q.ol[id(Bus::Monitor)][0],.25f));
        assert(eq(q.orr[id(Bus::Monitor)][0],-.25f));
    }
    // A corrupt capture sample must not poison unrelated sources or buses.
    Fixture corrupt;
    corrupt.il[id(Source::Game)].fill(std::numeric_limits<float>::quiet_NaN());
    corrupt.ir[id(Source::Game)].fill(std::numeric_limits<float>::infinity());
    corrupt.il[id(Source::Music)].fill(.25f);
    corrupt.ir[id(Source::Music)].fill(-.25f);
    corrupt.il[id(Source::Mic)].fill(.2f);
    corrupt.ir[id(Source::Mic)].fill(.2f);
    corrupt.render();
    for(size_t f=0;f<256;f++){
        assert(eq(corrupt.ol[id(Bus::Monitor)][f],.25f));
        assert(eq(corrupt.orr[id(Bus::Monitor)][f],-.25f));
        assert(eq(corrupt.ol[id(Bus::Broadcast)][f],.2f));
    }
    assert(eq(corrupt.engine.peak(Bus::Monitor),.25f));
    assert(eq(corrupt.engine.peak(Bus::Broadcast),.2f));
    corrupt.il[id(Source::Game)].fill(.5f);
    corrupt.ir[id(Source::Game)].fill(-.5f);
    corrupt.render();
    assert(eq(corrupt.ol[id(Bus::Monitor)][0],.75f));
    assert(eq(corrupt.orr[id(Bus::Monitor)][0],-.75f));
    std::cout<<"MATRIX_ENGINE_TESTS_OK\n";
}
