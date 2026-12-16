#pragma once
// Scarlett Mixer original software audio matrix. Never vendor firmware.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
namespace scarlett::audio {
enum class Source: uint8_t {Mic,Game,Chat,Music,Browser,System,Sampler,Line,Count};
enum class Bus: uint8_t {Monitor,Broadcast,ChatMic,Recorder,Count};
constexpr size_t N=static_cast<size_t>(Source::Count), M=static_cast<size_t>(Bus::Count);
constexpr size_t id(Source x){return static_cast<size_t>(x);}
constexpr size_t id(Bus x){return static_cast<size_t>(x);}
struct Input {const float* l=nullptr;const float* r=nullptr;};
struct Output {float* l=nullptr;float* r=nullptr;};
struct Command {
    enum class Kind:uint8_t {Send,SourceGain,SourceMute,BusGain,BusMute};
    Kind kind=Kind::Send;
    uint8_t source=0,bus=0;
    float value=0;
};
class MatrixEngine final {
    static constexpr size_t Capacity=256;
    std::array<Command,Capacity> commands_{};
    alignas(64) std::atomic<size_t> read_{0};
    alignas(64) std::atomic<size_t> write_{0};
    std::array<std::array<float,M>,N> sends_{};
    std::array<float,N> gains_{};
    std::array<float,M> busGains_{};
    std::array<bool,N> mutes_{};
    std::array<bool,M> busMutes_{};
    std::array<std::atomic<float>,M> peaks_{};
public:
    MatrixEngine() noexcept {
        gains_.fill(1);
        busGains_.fill(1);
        for(auto& p:peaks_)p.store(0,std::memory_order_relaxed);
        for(auto s:{Source::Game,Source::Chat,Source::Music,
                    Source::Browser,Source::System,Source::Sampler})
            sends_[id(s)][id(Bus::Monitor)]=1;
        sends_[id(Source::Mic)][id(Bus::Broadcast)]=1;
        sends_[id(Source::Mic)][id(Bus::ChatMic)]=1;
    }
    MatrixEngine(const MatrixEngine&)=delete;
    MatrixEngine& operator=(const MatrixEngine&)=delete;
    // Single control-thread producer. Serialize all UI, automation and API
    // commands on a non-realtime controller before calling queue().
    bool queue(Command c) noexcept {
        if(c.source>=N||c.bus>=M||!std::isfinite(c.value)||
           c.value<0||c.value>1) return false;
        if(c.kind==Command::Kind::Send&&c.source==id(Source::Chat)&&
           c.bus==id(Bus::ChatMic)&&c.value>0) return false;
        const size_t w=write_.load(std::memory_order_relaxed);
        const size_t next=(w+1)%Capacity;
        if(next==read_.load(std::memory_order_acquire))return false;
        commands_[w]=c;
        write_.store(next,std::memory_order_release);
        return true;
    }
    // Only the audio render thread calls render(). No allocation, locks,
    // OS calls, virtual dispatch, or USB requests are performed here.
    bool render(const std::array<Input,N>& inputs,
                const std::array<Output,M>& outputs,
                size_t frames) noexcept {
        if(frames>8192)return false;
        for(const auto& out:outputs)
            if((out.l==nullptr)!=(out.r==nullptr))return false;
        apply();
        for(const auto& out:outputs)
            if(out.l){std::fill_n(out.l,frames,0);std::fill_n(out.r,frames,0);}
        for(size_t s=0;s<N;s++){
            if(mutes_[s]||!inputs[s].l||!inputs[s].r)continue;
            for(size_t b=0;b<M;b++){
                if(busMutes_[b]||!outputs[b].l)continue;
                const float gain=sends_[s][b]*gains_[s]*busGains_[b];
                if(gain==0)continue;
                for(size_t f=0;f<frames;f++){
                    // Ignore corrupt capture samples independently per channel.
                    // Preserve other sources rather than poisoning the bus.
                    const float l=inputs[s].l[f], r=inputs[s].r[f];
                    if(std::isfinite(l))outputs[b].l[f]+=l*gain;
                    if(std::isfinite(r))outputs[b].r[f]+=r*gain;
                }
            }
        }
        for(size_t b=0;b<M;b++){
            float peak=0;
            if(outputs[b].l){
                for(size_t f=0;f<frames;f++){
                    outputs[b].l[f]=std::clamp(outputs[b].l[f],-1.0f,1.0f);
                    outputs[b].r[f]=std::clamp(outputs[b].r[f],-1.0f,1.0f);
                    peak=std::max(peak,std::max(std::fabs(outputs[b].l[f]),
                                                std::fabs(outputs[b].r[f])));
                }
            }
            peaks_[b].store(peak,std::memory_order_release);
        }
        return true;
    }
    float peak(Bus bus)const noexcept{
        const size_t index=id(bus);
        if(index>=M)return 0.f;
        return peaks_[index].load(std::memory_order_acquire);
    }
private:
    friend struct MatrixCommandBatchTest;
    void apply() noexcept{
        // Defer commands published during this batch to the next render.
        applyUntil(write_.load(std::memory_order_acquire));
    }
    void applyUntil(size_t end) noexcept{
        size_t r=read_.load(std::memory_order_relaxed);
        while(r!=end){
            const auto& c=commands_[r];
            switch(c.kind){
            case Command::Kind::Send: sends_[c.source][c.bus]=c.value;break;
            case Command::Kind::SourceGain:gains_[c.source]=c.value;break;
            case Command::Kind::SourceMute:mutes_[c.source]=c.value!=0;break;
            case Command::Kind::BusGain:busGains_[c.bus]=c.value;break;
            case Command::Kind::BusMute:busMutes_[c.bus]=c.value!=0;break;
            }
            r=(r+1)%Capacity;
            read_.store(r,std::memory_order_release);
        }
    }
};
} // namespace scarlett::audio
