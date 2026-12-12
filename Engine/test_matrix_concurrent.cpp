#include "MatrixEngine.hpp"
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <thread>
using namespace scarlett::audio;

static void require(bool ok) {
    if (!ok) std::abort();
}

int main() {
    MatrixEngine engine;
    constexpr unsigned count = 100000;
    constexpr float scale = 1.f / count;
    const float left = 1.f, right = -1.f;
    float outL = 0, outR = 0;
    std::array<Input,N> inputs{};
    std::array<Output,M> outputs{};
    inputs[id(Source::Game)] = {&left, &right};
    outputs[id(Bus::Monitor)] = {&outL, &outR};
    std::atomic<bool> done{false};
    auto submit = [&](float gain) {
        return engine.queue({Command::Kind::SourceGain,
            static_cast<uint8_t>(id(Source::Game)), 0, gain});
    };
    require(submit(0.f));
    require(engine.render(inputs, outputs, 1));
    std::thread producer([&] {
        for (unsigned i = 1; i <= count; ++i)
            while (!submit(i * scale)) std::this_thread::yield();
        done.store(true, std::memory_order_release);
    });
    float previous = 0;
    do {
        require(engine.render(inputs, outputs, 1));
        require(outL >= previous && outL <= 1.f && outR == -outL);
        previous = outL;
    } while (!done.load(std::memory_order_acquire));
    producer.join();
    require(engine.render(inputs, outputs, 1));
    require(outL == count * scale && outR == -outL);
    require(submit(.25f));
    require(engine.render(inputs, outputs, 1));
    require(outL == .25f && outR == -.25f);
    std::cout << "MATRIX_CONCURRENT_TEST_OK\n";
}
