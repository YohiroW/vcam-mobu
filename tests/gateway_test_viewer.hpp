#pragma once

#include "vcam/protocol.hpp"
#include <rtc/rtc.hpp>
#include <atomic>
#include <chrono>
#include <cstring>
#include <format>
#include <stdexcept>
#include <thread>

namespace gateway_test {
using namespace vcam;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

inline void require(bool ok, const char* message) {
  if (!ok) {
    throw std::runtime_error(message);
  }
}

template<class Predicate>
void waitFor(Predicate ready, const char* message, Clock::duration timeout = 5s) {
  const auto deadline = Clock::now() + timeout;
  while (!ready()) {
    require(Clock::now() < deadline, message);
    std::this_thread::sleep_for(5ms);
  }
}

// Drive signalling on the test thread. The RTC worker only publishes the incoming DC.
struct Viewer {
  rtc::WebSocket ws;
  rtc::PeerConnection pc;
  std::atomic<std::shared_ptr<rtc::DataChannel>> channel;
  explicit Viewer(uint16_t port) {
    ws.open(std::format("ws://127.0.0.1:{}/", port));
    waitFor([&] { return ws.isOpen(); }, "viewer websocket did not open");
    require(nextSignal()["type"] == "config", "missing binary config");
    ws.send(std::string(R"({"type":"listStreamers"})"));
    const auto list = nextSignal();
    require(list["type"] == "streamerList" && list["ids"] == nlohmann::json::array({"MobuVCam"}),
            "incorrect binary streamer list");
  }
  ~Viewer() {
    pc.resetCallbacks();
    pc.close();
    ws.close();
  }
  nlohmann::json nextSignal() {
    std::optional<rtc::message_variant> msg;
    waitFor([&] { msg = ws.receive(); return msg.has_value(); }, "gateway signalling timed out");
    require(std::holds_alternative<rtc::binary>(*msg), "gateway sent a text websocket frame");
    const auto& bytes = std::get<rtc::binary>(*msg);
    return nlohmann::json::parse(reinterpret_cast<const char*>(bytes.data()),
                                 reinterpret_cast<const char*>(bytes.data() + bytes.size()));
  }
  void subscribe() {
    ws.send(std::string(R"({"type":"subscribe"})"));
  }
  void negotiate() {
    pc.onDataChannel([this](auto dc) { channel.store(std::move(dc)); });
    pc.onLocalDescription([this](const rtc::Description& desc) {
      ws.send(nlohmann::json{{"type", desc.typeString()}, {"sdp", std::string(desc)}}.dump());
    });
    pc.onLocalCandidate([this](const rtc::Candidate& c) {
      ws.send(buildOutboundIceCandidate(c.candidate(), c.mid(), 0).dump());
    });
    subscribe();
    waitFor([&] {
      if (ws.availableAmount() > 0) {
        const auto msg = nextSignal();
        if (msg["type"] == "offer") {
          pc.setRemoteDescription(rtc::Description(msg.at("sdp").get<std::string>(), "offer"));
        } else if (auto ice = parseInboundIceCandidate(msg)) {
          pc.addRemoteCandidate(rtc::Candidate(ice->candidate, ice->sdpMid));
        }
      }
      const auto dc = channel.load();
      return dc && dc->isOpen();
    }, "viewer ICE/DC negotiation failed");
  }
  void sendPacket(const std::vector<uint8_t>& bytes) {
    channel.load()->send(reinterpret_cast<const rtc::byte*>(bytes.data()), bytes.size());
  }
  void sendCommand(const nlohmann::json& command) {
    auto bytes = encodeRawUtf16Le(command.dump());
    bytes.insert(bytes.begin(), {msg_id::kCommandIn, 0, 0});
    sendPacket(bytes);
  }
  void expectPacket(const std::vector<uint8_t>& expected, const std::vector<uint8_t>& forbidden = {}) {
    const auto dc = channel.load();
    waitFor([&] {
      while (auto msg = dc->receive()) {
        const auto& bytes = std::get<rtc::binary>(*msg);
        if (!forbidden.empty() && bytes.size() == forbidden.size()) {
          require(std::memcmp(bytes.data(), forbidden.data(), bytes.size()) != 0, "packet leaked to another viewer");
        }
        if (bytes.size() == expected.size() && std::memcmp(bytes.data(), expected.data(), bytes.size()) == 0) {
          return true;
        }
      }
      return false;
    }, "expected data channel packet did not arrive");
  }
  void requestTransform(bool granted, bool force = false) {
    sendCommand({{"VCamRequestTransformControl", {{"Force", force}}}});
    expectPacket(buildGrantTransformControlCommand(granted));
  }
};

} // namespace gateway_test
