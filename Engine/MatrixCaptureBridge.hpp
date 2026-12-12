#pragma once
#include "MatrixEngine.hpp"
#include "CaptureTransport.hpp"

namespace scarlett::audio {
// One render producer. Consumers access their own queue only.
// Construct and destroy only while all participating threads are stopped.
template<std::size_t Capacity>
class MatrixCaptureBridge {
    static constexpr std::size_t maxFrames = 8192;
    std::array<float, maxFrames> broadcastL_{}, broadcastR_{}, chatL_{}, chatR_{};
    CaptureTransport<Capacity> transport_;
public:
    // Call only after render and both consumers have stopped.
    void resetQuiescent() noexcept {
        transport_.resetQuiescent();
        broadcastL_.fill(0); broadcastR_.fill(0);
        chatL_.fill(0); chatR_.fill(0);
    }
    CaptureTransport<Capacity>& transport() noexcept { return transport_; }
    // Owns the two capture output slots; other output slots remain caller-owned.
    bool render(MatrixEngine& engine, const std::array<Input,N>& inputs,
                std::array<Output,M> outputs, std::size_t frames) noexcept {
        if (frames > maxFrames) return false;
        outputs[id(Bus::Broadcast)] = {broadcastL_.data(), broadcastR_.data()};
        outputs[id(Bus::ChatMic)] = {chatL_.data(), chatR_.data()};
        if (!engine.render(inputs, outputs, frames)) return false;
        transport_.broadcast.publish(broadcastL_.data(), broadcastR_.data(), frames);
        transport_.chatMic.publish(chatL_.data(), chatR_.data(), frames);
        return true;
    }
};
}
