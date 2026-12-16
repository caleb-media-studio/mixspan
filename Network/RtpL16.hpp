#pragma once

// Original, dependency-free RTP v2 / L16 (48 kHz dynamic PT 96) packet codec.
// All serialization uses network byte order. No sockets or system calls.
// A real AES67 engine requires SDP, PTP, clock drift control and many further
// interoperability tests. This does NOT claim Dante or AES67 certification.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>

namespace mixspan::network {

constexpr std::size_t kHeaderBytes = 12;
constexpr std::size_t kMaxPacketBytes = 1200;
constexpr std::uint8_t kDynamicL16PayloadType = 96;

inline std::uint16_t read16(const std::uint8_t *p) noexcept {
  return static_cast<std::uint16_t>((static_cast<unsigned>(p[0]) << 8) | p[1]);
}
inline std::uint32_t read32(const std::uint8_t *p) noexcept {
  return (static_cast<std::uint32_t>(p[0]) << 24) |
         (static_cast<std::uint32_t>(p[1]) << 16) |
         (static_cast<std::uint32_t>(p[2]) << 8) |
          static_cast<std::uint32_t>(p[3]);
}
inline void write16(std::uint8_t *p, std::uint16_t value) noexcept {
  p[0] = static_cast<std::uint8_t>(value >> 8);
  p[1] = static_cast<std::uint8_t>(value);
}
inline void write32(std::uint8_t *p, std::uint32_t value) noexcept {
  p[0] = static_cast<std::uint8_t>(value >> 24);
  p[1] = static_cast<std::uint8_t>(value >> 16);
  p[2] = static_cast<std::uint8_t>(value >> 8);
  p[3] = static_cast<std::uint8_t>(value);
}

struct RtpView {
  std::uint16_t sequence = 0;
  std::uint32_t timestamp = 0;
  std::uint32_t ssrc = 0;
  std::uint8_t payloadType = 0;
  bool marker = false;
  const std::uint8_t *payload = nullptr;
  std::size_t payloadBytes = 0;
  std::size_t frames = 0;
};

inline std::size_t encodeL16(std::uint8_t *out, std::size_t capacity,
                             const float *interleaved, std::size_t frames,
                             unsigned channels, std::uint16_t sequence,
                             std::uint32_t timestamp,
                             std::uint32_t ssrc) noexcept {
  if (!out || !interleaved || channels == 0 || channels > 8 || frames == 0 ||
      frames > (kMaxPacketBytes - kHeaderBytes) / (2U * channels)) {
    return 0;
  }
  const std::size_t payloadBytes = frames * channels * 2U;
  if (capacity < kHeaderBytes + payloadBytes) return 0;
  out[0] = 0x80;  // RTP v2, no padding, extension or contributing sources.
  out[1] = kDynamicL16PayloadType;
  write16(out + 2, sequence);
  write32(out + 4, timestamp);
  write32(out + 8, ssrc);
  for (std::size_t i = 0; i < frames * channels; ++i) {
    const float v = std::isfinite(interleaved[i])
        ? std::clamp(interleaved[i], -1.0f, 1.0f) : 0.0f;
    // Encode little-endian CPU floats as big-endian L16 network samples.
    const int sample = (v >= 1.0f) ? 32767 :
                       (v <= -1.0f) ? -32768 :
                       std::clamp(static_cast<int>(std::lrint(v * 32768.0f)),
                                  -32768, 32767);
    const auto bits = static_cast<std::uint16_t>(sample);
    write16(out + kHeaderBytes + i * 2U, bits);
  }
  return kHeaderBytes + payloadBytes;
}

inline std::optional<RtpView> decodeHeader(const std::uint8_t *bytes,
                                            std::size_t size,
                                            unsigned channels) noexcept {
  if (!bytes || channels == 0 || channels > 8 || size < kHeaderBytes ||
      size > kMaxPacketBytes || (bytes[0] >> 6) != 2 ||
      (bytes[0] & 0x30) != 0 ||
      (bytes[1] & 0x7fU) != kDynamicL16PayloadType) {
    return std::nullopt;
  }
  const std::size_t header = kHeaderBytes + (bytes[0] & 0x0fU) * 4U;
  if (size <= header) return std::nullopt;
  const std::size_t payloadBytes = size - header;
  if (payloadBytes % (2U * channels) != 0) return std::nullopt;
  return RtpView{
      read16(bytes + 2),read32(bytes + 4),read32(bytes + 8),
      static_cast<std::uint8_t>(bytes[1] & 0x7fU),
      (bytes[1] & 0x80U) != 0,
      bytes + header,payloadBytes,payloadBytes/(2U*channels)};
}

inline bool decodeL16(const RtpView &packet, float *out,
                       std::size_t sampleCapacity,
                       unsigned channels) noexcept {
  if (!out || !packet.payload || channels == 0 || channels > 8 ||
      packet.frames == 0 ||
      packet.frames > (kMaxPacketBytes - kHeaderBytes) / (2U * channels) ||
      packet.frames > sampleCapacity/channels ||
      packet.payloadBytes != packet.frames*channels*2U) {
    return false;
  }
  for (std::size_t i = 0; i < packet.frames*channels; ++i) {
    const int bits = static_cast<int>(read16(packet.payload + i*2U));
    const int signedSample = bits >= 32768 ? bits - 65536 : bits;
    out[i] = static_cast<float>(signedSample) / 32768.0f;
  }
  return true;
}

// This reordering structure is single-thread confined. To cross from a
// UDP receive thread to an audio callback, use SpscPacketQueue first and
// call BOTH push and pop only on the callback thread. Not a socket transport.
class JitterBuffer {
 public:
  static constexpr std::size_t capacity = 64;
  JitterBuffer(unsigned channels, std::size_t framesPerPacket,
               unsigned preloadPackets = 3) noexcept
      : channels_(channels),frames_(framesPerPacket),preload_(preloadPackets) {
    valid_ = channels >= 1 && channels <= 8 && framesPerPacket > 0 &&
             framesPerPacket <= (kMaxPacketBytes-kHeaderBytes)/(2U*channels) &&
             preloadPackets >= 1 && preloadPackets < capacity;
  }

  bool push(const std::uint8_t *data, std::size_t bytes) noexcept {
    if (!valid_) return false;
    const auto packet = decodeHeader(data, bytes, channels_);
    if (!packet || packet->frames != frames_) return false;
    if (ssrcSet_ && packet->ssrc != ssrc_) return false;
    if (!ssrcSet_) {ssrc_ = packet->ssrc;ssrcSet_=true;}
    const auto seq = packet->sequence;
    // Keep all queued sequences within one ring window, including at wrap.
    if (initialized_) {
      const auto delta = static_cast<std::uint16_t>(seq - expected_);
      if (delta >= 0x8000U) {
        if (started_) { ++latePackets_; return false; }
        for (const auto &queued : slots_) {
          if (queued.occupied &&
              static_cast<std::uint16_t>(queued.sequence - seq) >= capacity) {
            ++overflowPackets_; return false;
          }
        }
      } else if (delta >= capacity) {
        ++overflowPackets_; return false;
      }
    }
    const auto slotId = seq % capacity;
    auto &slot = slots_[slotId];
    if (slot.occupied) {
      if (slot.sequence == seq) ++duplicates_;
      else ++overflowPackets_;
      return false;
    }
    slot.occupied = true;
    slot.sequence = seq;
    slot.size = bytes;
    std::memcpy(slot.data.data(), data, bytes);
    ++buffered_;
    if (!initialized_) {expected_=seq;initialized_=true;}
    else if (!started_ && static_cast<std::uint16_t>(seq - expected_) >= 0x8000U) {
      expected_=seq;
    }
    return true;
  }

  // Always overwrites output, including when waiting for preload or a
  // packet was lost. Misses are filled with silence, not stale samples.
  bool pop(float *output, std::size_t sampleCapacity) noexcept {
    if (!valid_ || !output || sampleCapacity < frames_*channels_)return false;
    std::fill_n(output, frames_*channels_, 0.0f);
    if (!started_) {
      if (!initialized_ || buffered_ < preload_)return false;
      started_=true;
    }
    auto &slot = slots_[expected_ % capacity];
    bool received=false;
    if (slot.occupied && slot.sequence == expected_) {
      const auto packet=decodeHeader(slot.data.data(),slot.size,channels_);
      received=packet && decodeL16(*packet,output,sampleCapacity,channels_);
      slot.occupied=false;
      if (buffered_ > 0)--buffered_;
    }
    if (!received)++underflows_;
    ++expected_;
    return received;
  }

  std::size_t queued() const noexcept{return buffered_;}
  std::uint64_t underflows() const noexcept{return underflows_;}
  std::uint64_t duplicates() const noexcept{return duplicates_;}
  std::uint64_t latePackets() const noexcept{return latePackets_;}
  std::uint64_t overflows() const noexcept{return overflowPackets_;}

 private:
  struct Slot {
    std::array<std::uint8_t,kMaxPacketBytes> data{};
    std::size_t size=0;
    std::uint16_t sequence=0;
    bool occupied=false;
  };
  std::array<Slot,capacity> slots_{};
  unsigned channels_=0;
  std::size_t frames_=0;
  unsigned preload_=0;
  bool valid_=false;
  bool initialized_=false;
  bool started_=false;
  bool ssrcSet_=false;
  std::uint32_t ssrc_=0;
  std::uint16_t expected_=0;
  std::size_t buffered_=0;
  std::uint64_t underflows_=0;
  std::uint64_t duplicates_=0;
  std::uint64_t latePackets_=0;
  std::uint64_t overflowPackets_=0;
};
}  // namespace mixspan::network
