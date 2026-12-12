#pragma once

#include "../Engine/MatrixCaptureBridge.hpp"
#include "miniaudio.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace mixspan {
struct StreamDevice {
  unsigned index = 0;
  std::string name;
  bool isDefault = false;
  unsigned nativeChannels = 0;
};
class RealtimeMonitor {
 public:
  explicit RealtimeMonitor(scarlett::audio::MatrixEngine &engine) noexcept
      : engine_(engine) {}
  ~RealtimeMonitor();
  RealtimeMonitor(const RealtimeMonitor &) = delete;
  RealtimeMonitor &operator=(const RealtimeMonitor &) = delete;

  std::vector<StreamDevice> captureDevices(std::string &error);
  std::vector<StreamDevice> playbackDevices(std::string &error);

  // Never starts automatically. Explicit opt-in is mandatory because sending
  // a microphone to speakers can cause feedback and privacy implications.
  bool start(unsigned captureIndex, unsigned playbackIndex,
             unsigned inputChannel, std::string &error);
  void stop() noexcept;
  bool active() const noexcept { return active_.load(std::memory_order_acquire); }
  unsigned sampleRate() const noexcept { return active() ? device_.sampleRate : 0; }
  unsigned captureChannels() const noexcept {
    return active() ? device_.capture.channels : 0;
  }
  unsigned activeChannel() const noexcept { return selectedChannel_; }

 private:
  static void dataCallback(ma_device *device, void *output, const void *input,
                           ma_uint32 frames) noexcept;
  void process(float *output, const float *input, ma_uint32 frames,
               unsigned captureChannels) noexcept;
  bool ensureContext(std::string &error);

  scarlett::audio::MatrixEngine &engine_;
  ma_context context_{};
  ma_device device_{};
  bool contextInitialized_ = false;
  bool deviceInitialized_ = false;
  unsigned selectedChannel_ = 0;
  std::atomic<bool> active_{false};

  // Fixed-capacity scratch arrays are allocated with the monitor object, not
  // on the real-time audio thread. Callback never allocates, locks or logs.
  static constexpr std::size_t scratchFrames = 8192;
  // One reserved ring slot; consumers are not exposed by this host yet.
  scarlett::audio::MatrixCaptureBridge<scratchFrames + 1> captureBridge_;
  std::array<float, scratchFrames> microphoneLeft_{};
  std::array<float, scratchFrames> microphoneRight_{};
  std::array<float, scratchFrames> monitorLeft_{};
  std::array<float, scratchFrames> monitorRight_{};
};
}  // namespace mixspan
