#include "MatrixEngine.hpp"
#include <cstdlib>
#include <iostream>

namespace scarlett::audio {
struct MatrixCommandBatchTest {
    static void require(bool ok) { if (!ok) std::abort(); }
    static void run() {
        MatrixEngine engine;
        auto submit = [&](float gain) {
            return engine.queue({Command::Kind::SourceGain,
                static_cast<uint8_t>(id(Source::Game)), 0, gain});
        };
        // Repeat across ring wraparound, without scheduler-dependent timing.
        for (unsigned batch = 0; batch < 600; ++batch) {
            require(submit(.25f));
            const auto end = engine.write_.load(std::memory_order_acquire);
            require(submit(.75f));
            engine.applyUntil(end);
            require(engine.gains_[id(Source::Game)] == .25f);
            require(engine.read_.load(std::memory_order_relaxed) == end);
            const float in = 1.f;
            float l = 0, r = 0;
            std::array<Input,N> inputs{};
            std::array<Output,M> outputs{};
            inputs[id(Source::Game)] = {&in, &in};
            outputs[id(Bus::Monitor)] = {&l, &r};
            require(engine.render(inputs, outputs, 1));
            require(l == .75f && r == .75f);
        }
    }
};
}
int main() {
    scarlett::audio::MatrixCommandBatchTest::run();
    std::cout << "MATRIX_DEFERRAL_TEST_OK\n";
}
