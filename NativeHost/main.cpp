#include "DeviceInventory.hpp"
#include "RealtimeMonitor.hpp"
#include "../Engine/MatrixEngine.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
namespace audio = scarlett::audio;
using audio::Bus;
using audio::Command;
using audio::Source;
constexpr auto sourceNames = std::array{"Mic", "Game", "Chat", "Music",
                                         "Browser", "System", "Sampler", "Line"};
constexpr auto busNames = std::array{"Monitor", "Broadcast", "ChatMic", "Recorder"};
static_assert(sourceNames.size() == audio::N);
static_assert(busNames.size() == audio::M);

std::string jsonString(const std::string &value) {
  std::ostringstream out;
  out << '"';
  for (unsigned char c : value) {
    switch (c) {
      case '"': out << "\\\""; break;
      case '\\': out << "\\\\"; break;
      case '\b': out << "\\b"; break;
      case '\f': out << "\\f"; break;
      case '\n': out << "\\n"; break;
      case '\r': out << "\\r"; break;
      case '\t': out << "\\t"; break;
      default:
        if (c < 32) {
          out << "\\u00" << std::hex << std::setw(2) << std::setfill('0')
              << static_cast<unsigned>(c) << std::dec;
        } else {
          out << static_cast<char>(c);
        }
    }
  }
  out << '"';
  return out.str();
}

std::string devicesJson() {
  const auto devices = mixspan::enumerateAudioDevices();
  std::ostringstream out;
  out << "{\"ok\":true,\"platformAudioAvailable\":true,\"devices\":[";
  for (std::size_t i = 0; i < devices.size(); ++i) {
    if (i) out << ',';
    const auto &d = devices[i];
    out << "{\"id\":" << jsonString(d.id)
        << ",\"name\":" << jsonString(d.name)
        << ",\"backend\":" << jsonString(d.backend)
        << ",\"inputChannels\":" << d.inputChannels
        << ",\"outputChannels\":" << d.outputChannels
        << ",\"sampleRate\":" << d.nominalSampleRate
        << ",\"defaultInput\":" << (d.defaultInput ? "true" : "false")
        << ",\"defaultOutput\":" << (d.defaultOutput ? "true" : "false")
        << "}";
  }
  out << "]}";
  return out.str();
}

int locate(std::string_view name, const auto &names) {
  for (std::size_t i = 0; i < names.size(); ++i) {
    if (name == names[i]) return static_cast<int>(i);
  }
  return -1;
}

bool parseLevel(const std::string &text, float &out) {
  if (text.empty()) return false;
  char *end = nullptr;
  const float level = std::strtof(text.c_str(), &end);
  if (end == text.c_str() || *end != '\0' || !std::isfinite(level) ||
      level < 0.0f || level > 1.0f) {
    return false;
  }
  out = level;
  return true;
}

struct ControlService {
  audio::MatrixEngine engine;
  mixspan::RealtimeMonitor monitor;
  std::array<std::array<float, audio::M>, audio::N> sends{};
  std::array<float, audio::N> sourceGains{};
  std::array<float, audio::M> busGains{};
  std::array<bool, audio::N> sourceMuted{};
  std::array<bool, audio::M> busMuted{};

  ControlService() : monitor(engine) {
    sourceGains.fill(1);
    busGains.fill(1);
    for (const auto index : {1, 2, 3, 4, 5, 6}) {
      sends[index][0] = 1;
    }
    sends[0][1] = 1;
    sends[0][2] = 1;
  }

  void applyPending() {
    // This initial host has NO active audio callback. Flush the command queue
    // through a zero-frame render only while the real-time engine is stopped.
    // A future live engine must use its actual render callback instead.
    std::array<audio::Input, audio::N> inputs{};
    std::array<audio::Output, audio::M> outputs{};
    if (!monitor.active()) (void)engine.render(inputs, outputs, 0);
  }

  std::string state() const {
    std::ostringstream out;
    const bool audioActive = monitor.active();
    out << "{\"ok\":true,\"engine\":\"MixSpan MatrixEngine\",\"processingActive\":"
        << (audioActive ? "true" : "false")
        << ",\"audioCaptureActive\":" << (audioActive ? "true" : "false")
        << ",\"monitoring\":{\"active\":" << (audioActive ? "true" : "false")
        << ",\"sampleRate\":" << monitor.sampleRate()
        << ",\"captureChannels\":" << monitor.captureChannels()
        << ",\"inputChannel\":" << monitor.activeChannel()
        << "},\"sources\":[";
    for (std::size_t i = 0; i < audio::N; ++i) {
      if (i) out << ',';
      out << "{\"name\":" << jsonString(sourceNames[i])
          << ",\"gain\":" << sourceGains[i]
          << ",\"muted\":" << (sourceMuted[i] ? "true" : "false")
          << "}";
    }
    out << "],\"buses\":[";
    for (std::size_t b = 0; b < audio::M; ++b) {
      if (b) out << ',';
      out << "{\"name\":" << jsonString(busNames[b])
          << ",\"gain\":" << busGains[b]
          << ",\"muted\":" << (busMuted[b] ? "true" : "false")
          << ",\"peak\":" << engine.peak(static_cast<Bus>(b)) << "}";
    }
    out << "],\"sends\":[";
    for (std::size_t s = 0; s < audio::N; ++s) {
      if (s) out << ',';
      out << '[';
      for (std::size_t b = 0; b < audio::M; ++b) {
        if (b) out << ',';
        out << sends[s][b];
      }
      out << ']';
    }
    out << "]}";
    return out.str();
  }

  std::string streamDevices() {
    std::string error;
    const auto capture = monitor.captureDevices(error);
    const auto playback = monitor.playbackDevices(error);
    std::ostringstream out;
    out << "{\"ok\":true,\"capture\":[";
    for (std::size_t i = 0; i < capture.size(); ++i) {
      if (i) out << ',';
      out << "{\"index\":" << capture[i].index
          << ",\"name\":" << jsonString(capture[i].name)
          << ",\"default\":" << (capture[i].isDefault ? "true" : "false")
          << ",\"channels\":" << capture[i].nativeChannels << "}";
    }
    out << "],\"playback\":[";
    for (std::size_t i = 0; i < playback.size(); ++i) {
      if (i) out << ',';
      out << "{\"index\":" << playback[i].index
          << ",\"name\":" << jsonString(playback[i].name)
          << ",\"default\":" << (playback[i].isDefault ? "true" : "false")
          << ",\"channels\":" << playback[i].nativeChannels << "}";
    }
    out << "],\"error\":" << jsonString(error) << "}";
    return out.str();
  }

  std::string execute(const std::string &line) {
    std::istringstream words(line);
    std::string opcode, target, destination, number, unexpected;
    words >> opcode;
    if (opcode == "PING") return "{\"ok\":true,\"service\":\"mixspan-audio-host\"}";
    if (opcode == "DEVICES") return devicesJson();
    if (opcode == "STATE") return state();
    if (opcode == "STREAM_DEVICES") return streamDevices();
    if (opcode == "MONITOR_STOP") {
      monitor.stop();
      applyPending();
      return "{\"ok\":true,\"monitoring\":false}";
    }
    if (opcode == "MONITOR_START") {
      std::string captureText, playbackText, channelText;
      if (!(words >> captureText >> playbackText >> channelText) ||
          (words >> unexpected)) {
        return "{\"ok\":false,\"error\":\"Expected capture, playback and channel indices\"}";
      }
      auto parseIndex = [](const std::string &part, unsigned &number) {
        if (part.empty() || part.size() > 3) return false;
        unsigned value = 0;
        for (const char digit : part) {
          if (digit < '0' || digit > '9') return false;
          value = value * 10U + static_cast<unsigned>(digit - '0');
        }
        if (value > 255) return false;
        number = value;
        return true;
      };
      unsigned cap = 0, play = 0, channel = 0;
      if (!parseIndex(captureText, cap) || !parseIndex(playbackText, play) ||
          !parseIndex(channelText, channel) || channel >= 32) {
        return "{\"ok\":false,\"error\":\"Invalid monitor device indices\"}";
      }
      std::string error;
      if (!monitor.start(cap, play, channel, error)) {
        return "{\"ok\":false,\"error\":" + jsonString(error) + "}";
      }
      return "{\"ok\":true,\"monitoring\":true}";
    }
    if (opcode == "QUIT") {
      monitor.stop();
      return "{\"ok\":true,\"quitting\":true}";
    }
    if (!(words >> target)) return "{\"ok\":false,\"error\":\"Missing target\"}";
    if (!(words >> destination >> number) || (words >> unexpected)) {
      return "{\"ok\":false,\"error\":\"Expected operation target destination value\"}";
    }
    const auto srcIndex = locate(target, sourceNames);
    const auto busIndex = locate(destination, busNames);
    float level = 0;
    if (!parseLevel(number, level)) {
      return "{\"ok\":false,\"error\":\"Value must be finite between 0 and 1\"}";
    }
    Command cmd{};
    if (opcode == "SEND") {
      if (srcIndex < 0 || busIndex < 0) return "{\"ok\":false,\"error\":\"Invalid source or bus\"}";
      cmd = {Command::Kind::Send, static_cast<uint8_t>(srcIndex),
             static_cast<uint8_t>(busIndex), level};
    } else if (opcode == "SOURCE_GAIN" || opcode == "SOURCE_MUTE") {
      if (srcIndex < 0 || destination != "-") return "{\"ok\":false,\"error\":\"Invalid source\"}";
      cmd = {opcode == "SOURCE_GAIN" ? Command::Kind::SourceGain :
             Command::Kind::SourceMute, static_cast<uint8_t>(srcIndex), 0, level};
    } else if (opcode == "BUS_GAIN" || opcode == "BUS_MUTE") {
      if (busIndex < 0 || target != "-") return "{\"ok\":false,\"error\":\"Invalid bus\"}";
      cmd = {opcode == "BUS_GAIN" ? Command::Kind::BusGain :
             Command::Kind::BusMute, 0, static_cast<uint8_t>(busIndex), level};
    } else {
      return "{\"ok\":false,\"error\":\"Unknown operation\"}";
    }
    if (!engine.queue(cmd)) return "{\"ok\":false,\"error\":\"Unsupported or unsafe route\"}";
    applyPending();
    switch (cmd.kind) {
      case Command::Kind::Send: sends[cmd.source][cmd.bus] = level; break;
      case Command::Kind::SourceGain: sourceGains[cmd.source] = level; break;
      case Command::Kind::SourceMute: sourceMuted[cmd.source] = level != 0; break;
      case Command::Kind::BusGain: busGains[cmd.bus] = level; break;
      case Command::Kind::BusMute: busMuted[cmd.bus] = level != 0; break;
    }
    return std::string("{\"ok\":true,\"appliedToGraph\":true,\"processingActive\":") +
           (monitor.active() ? "true}" : "false}");
  }
};

int selfTest() {
  auto service = std::make_unique<ControlService>();
  if (service->execute("PING").find("\"ok\":true") == std::string::npos) return 1;
  if (service->execute("SEND Game Broadcast 0.5").find("\"ok\":true") ==
      std::string::npos) return 2;
  if (service->execute("SEND Chat ChatMic 1").find("\"ok\":false") ==
      std::string::npos) return 3;
  if (service->execute("SOURCE_GAIN Mic - 0.7").find("\"ok\":true") ==
      std::string::npos) return 4;
  if (service->execute("SOURCE_MUTE Mic - 1").find("\"ok\":true") ==
      std::string::npos) return 5;
  if (service->execute("BUS_GAIN - Broadcast 0.6").find("\"ok\":true") ==
      std::string::npos) return 6;
  if (service->state().find("\"processingActive\":false") == std::string::npos) return 7;
  if (service->execute("MONITOR_START 999 999 0").find(R"("ok":false)") ==
      std::string::npos) return 8;
  if (service->execute("MONITOR_STOP").find(R"("ok":true)") ==
      std::string::npos) return 9;
  std::cout << "{\"ok\":true,\"selfTest\":\"passed\",\"note\":\"No live PCM output\"}\n";
  return 0;
}
}  // namespace

int main(int argc, char **argv) {
  if (argc != 2) {
    std::cerr << "usage: mixspan-audio-host --list|--stream-devices|--serve|--self-test\n";
    return 2;
  }
  const std::string mode = argv[1];
  if (mode == "--list") {
    std::cout << devicesJson() << '\n';
    return 0;
  }
  if (mode == "--stream-devices") {
    auto service = std::make_unique<ControlService>();
    std::cout << service->streamDevices() << '\n';
    return 0;
  }
  if (mode == "--self-test") return selfTest();
  if (mode != "--serve") return 2;

  auto service = std::make_unique<ControlService>();
  std::string line;
  while (std::getline(std::cin, line)) {
    if (line.size() > 2048) {
      std::cout << "{\"ok\":false,\"error\":\"Command too long\"}" << std::endl;
      continue;
    }
    const auto reply = service->execute(line);
    std::cout << reply << std::endl;
    if (line == "QUIT") break;
  }
  return 0;
}
