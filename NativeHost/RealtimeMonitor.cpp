#include "RealtimeMonitor.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

namespace mixspan {
namespace {
std::string maError(ma_result result) {
  return std::string(ma_result_description(result));
}
std::vector<StreamDevice> entries(const ma_device_info *items, ma_uint32 count) {
  std::vector<StreamDevice> result;
  for (ma_uint32 i = 0; i < count; ++i) {
    StreamDevice device;
    device.index = i;
    device.name = items[i].name;
    device.isDefault = items[i].isDefault != MA_FALSE;
    if (items[i].nativeDataFormatCount > 0) {
      device.nativeChannels = items[i].nativeDataFormats[0].channels;
    }
    result.push_back(std::move(device));
  }
  return result;
}
}  // namespace

RealtimeMonitor::~RealtimeMonitor() {
  stop();
  if (contextInitialized_) ma_context_uninit(&context_);
}

bool RealtimeMonitor::ensureContext(std::string &error) {
  if (contextInitialized_) return true;
  const ma_result result = ma_context_init(nullptr, 0, nullptr, &context_);
  if (result != MA_SUCCESS) {
    error = "Cannot initialize audio device backend: " + maError(result);
    return false;
  }
  contextInitialized_ = true;
  return true;
}

std::vector<StreamDevice> RealtimeMonitor::captureDevices(std::string &error) {
  if (!ensureContext(error)) return {};
  ma_device_info *playback = nullptr;
  ma_device_info *capture = nullptr;
  ma_uint32 playbackCount = 0, captureCount = 0;
  const ma_result result = ma_context_get_devices(
      &context_, &playback, &playbackCount, &capture, &captureCount);
  if (result != MA_SUCCESS) {
    error = "Cannot enumerate capture devices: " + maError(result);
    return {};
  }
  return entries(capture, captureCount);
}

std::vector<StreamDevice> RealtimeMonitor::playbackDevices(std::string &error) {
  if (!ensureContext(error)) return {};
  ma_device_info *playback = nullptr;
  ma_device_info *capture = nullptr;
  ma_uint32 playbackCount = 0, captureCount = 0;
  const ma_result result = ma_context_get_devices(
      &context_, &playback, &playbackCount, &capture, &captureCount);
  if (result != MA_SUCCESS) {
    error = "Cannot enumerate playback devices: " + maError(result);
    return {};
  }
  return entries(playback, playbackCount);
}

bool RealtimeMonitor::start(unsigned captureIndex, unsigned playbackIndex,
                            unsigned inputChannel, std::string &error) {
  if (active() || deviceInitialized_) {
    error = "Software monitoring is already active";
    return false;
  }
  if (!ensureContext(error)) return false;
  ma_device_info *playback = nullptr, *capture = nullptr;
  ma_uint32 playbackCount = 0, captureCount = 0;
  ma_result result = ma_context_get_devices(
      &context_, &playback, &playbackCount, &capture, &captureCount);
  if (result != MA_SUCCESS) {
    error = "Cannot enumerate audio devices: " + maError(result);
    return false;
  }
  if (captureIndex >= captureCount || playbackIndex >= playbackCount ||
      inputChannel >= 32) {
    error = "Invalid input/output device or input channel";
    return false;
  }

  ma_device_config config = ma_device_config_init(ma_device_type_duplex);
  config.capture.pDeviceID = &capture[captureIndex].id;
  config.playback.pDeviceID = &playback[playbackIndex].id;
  config.capture.format = ma_format_f32;
  config.capture.channels = 0;  // Native input channel count, no silent omission.
  config.playback.format = ma_format_f32;
  config.playback.channels = 2;  // Stereo Monitor bus.
  config.sampleRate = 48000;
  config.capture.shareMode = ma_share_mode_shared;
  config.playback.shareMode = ma_share_mode_shared;
  config.dataCallback = dataCallback;
  config.pUserData = this;

  result = ma_device_init(&context_, &config, &device_);
  if (result != MA_SUCCESS) {
    error = "Cannot open selected input/output: " + maError(result);
    return false;
  }
  deviceInitialized_ = true;
  if (inputChannel >= device_.capture.channels ||
      device_.playback.channels != 2) {
    error = "Chosen input channel does not exist or stereo playback is unavailable";
    ma_device_uninit(&device_);
    deviceInitialized_ = false;
    captureBridge_.resetQuiescent();
    return false;
  }
  captureBridge_.resetQuiescent();
  selectedChannel_ = inputChannel;
  result = ma_device_start(&device_);
  if (result != MA_SUCCESS) {
    error = "Cannot begin audio monitoring: " + maError(result);
    ma_device_uninit(&device_);
    deviceInitialized_ = false;
    captureBridge_.resetQuiescent();
    return false;
  }
  active_.store(true, std::memory_order_release);
  return true;
}

void RealtimeMonitor::stop() noexcept {
  active_.store(false, std::memory_order_release);
  if (!deviceInitialized_) return;
  // Called only on the serialized native control thread.
  ma_device_stop(&device_);
  ma_device_uninit(&device_);
  deviceInitialized_ = false;
  captureBridge_.resetQuiescent();
}

void RealtimeMonitor::dataCallback(ma_device *device, void *output,
                                   const void *input,
                                   ma_uint32 frames) noexcept {
  auto *monitor = static_cast<RealtimeMonitor *>(device->pUserData);
  if (!monitor || !output) return;
  monitor->process(static_cast<float *>(output),
                   static_cast<const float *>(input),
                   frames, device->capture.channels);
}

void RealtimeMonitor::process(float *output, const float *input,
                              ma_uint32 frames,
                              unsigned captureChannels) noexcept {
  ma_uint32 offset = 0;
  while (offset < frames) {
    const auto count = static_cast<std::size_t>(
        std::min<ma_uint32>(frames - offset, scratchFrames));
    for (std::size_t f = 0; f < count; ++f) {
      // 0-based mono source selection: for Scarlett Solo XLR usually index 1.
      const float signal = (input && captureChannels > selectedChannel_)
          ? input[(static_cast<std::size_t>(offset) + f) * captureChannels
                  + selectedChannel_]
          : 0.0f;
      microphoneLeft_[f] = signal;
      microphoneRight_[f] = signal;
    }
    std::array<scarlett::audio::Input, scarlett::audio::N> inputs{};
    std::array<scarlett::audio::Output, scarlett::audio::M> outputs{};
    inputs[scarlett::audio::id(scarlett::audio::Source::Mic)] =
        {microphoneLeft_.data(), microphoneRight_.data()};
    outputs[scarlett::audio::id(scarlett::audio::Bus::Monitor)] =
        {monitorLeft_.data(), monitorRight_.data()};
    if (!captureBridge_.render(engine_, inputs, outputs, count)) {
      std::fill_n(monitorLeft_.data(), count, 0.0f);
      std::fill_n(monitorRight_.data(), count, 0.0f);
    }
    for (std::size_t f = 0; f < count; ++f) {
      const std::size_t dst = (static_cast<std::size_t>(offset) + f) * 2;
      output[dst] = monitorLeft_[f];
      output[dst + 1] = monitorRight_[f];
    }
    offset += static_cast<ma_uint32>(count);
  }
}
}  // namespace mixspan
