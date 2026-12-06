#include <winsock2.h>
#include "vcam/camera_modifiers.hpp"
#include "vcam/gateway_server.hpp"
#include <rtc/rtc.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <future>
#include <iostream>
#include <stdexcept>

namespace {
using namespace vcam;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

void require(bool ok, const char* message) {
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

void poseResume() {
  CameraModifierChain chain;
  chain.params.posMinCutoff = chain.params.rotMinCutoff = 0.5;
  constexpr double dt = 1.0 / 60;
  chain.apply({100, 10, -70}, kIdentityQuat, dt);
  const double half = std::sqrt(0.5);
  const auto tracked = chain.apply({150, 20, -40}, {0, half, 0, half}, dt);
  chain.triggerZeroOut();
  chain.onStreamResumed();
  const auto resumed = chain.apply({}, kIdentityQuat, dt);
  for (size_t i = 0; i < tracked.opticalColMajor.size(); ++i) {
    require(std::abs(resumed.opticalColMajor[i] - tracked.opticalColMajor[i]) < 1e-4,
            "first new-origin sample jumped in position or rotation");
  }
  const auto next = chain.apply({0, 1, 0}, {0, half, 0, half}, dt);
  require(next.positionCm[1] > resumed.positionCm[1] && next.positionCm[1] < resumed.positionCm[1] + 1 &&
          next.orientation[1] > resumed.orientation[1], "relative filtered tracking did not resume");

  chain.apply({0, 80, -200}, kIdentityQuat, dt);
  const auto beforeStick = chain.apply({90, 30, 100}, {0, half, 0, half}, dt);
  chain.onStreamResumed();
  chain.params.joystickMove = {0, 1, 0};
  const auto flown = chain.stepWithoutPose(dt);
  require(std::abs(flown.positionCm[0] - beforeStick.positionCm[0]) < 1e-4 &&
          std::abs(flown.positionCm[1] - beforeStick.positionCm[1] - 150 * dt) < 1e-4 &&
          std::abs(flown.positionCm[2] - beforeStick.positionCm[2]) < 1e-4 &&
          std::abs(flown.orientation[1] - beforeStick.orientation[1]) < 1e-4,
          "joystick-only reconnect jumped to the unfiltered tracking pose");
  chain.params.joystickMove = {};
  const auto anchored = chain.apply({}, kIdentityQuat, dt);
  for (size_t i = 0; i < flown.opticalColMajor.size(); ++i) {
    require(std::abs(anchored.opticalColMajor[i] - flown.opticalColMajor[i]) < 1e-4,
            "tracking lost the resumed joystick offset");
  }
}

// A silent socket models a stalled DCC process without an automatic client reconnect.
struct SilentClient {
  SOCKET socketHandle{INVALID_SOCKET};
  explicit SilentClient(uint16_t port) {
    socketHandle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    require(connect(socketHandle, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0, "TCP connect failed");
  }
  ~SilentClient() { closesocket(socketHandle); }
};

void heartbeatExpiry() {
  std::atomic<unsigned> disconnected{};
  TcpJsonServer server;
  require(server.start(0, {{}, [&](bool online) {
    if (!online) {
      ++disconnected;
    }
  }}), "heartbeat listener failed");
  SilentClient silent(server.port());
  const DWORD timeout = 4000;
  setsockopt(silent.socketHandle, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
  std::string line;
  while (line.find('\n') == std::string::npos) {
    char chunk[128];
    const int n = recv(silent.socketHandle, chunk, sizeof(chunk), 0);
    require(n > 0, "server did not send its heartbeat");
    line.append(chunk, n);
  }
  require(nlohmann::json::parse(line.substr(0, line.find('\n'))) == makeIpcJson(ipc::Heartbeat{1}),
          "unexpected first heartbeat");
  waitFor([&] { return disconnected == 1; }, "silent peer exceeded receive-idle deadline", 6s);
}

void controlTakeover() {
  std::mutex mutex;
  std::vector<bool> transitions;
  std::vector<nlohmann::json> received;
  TcpJsonServer server;
  require(server.start(0, {
    [&](const auto& msg) {
      std::lock_guard lock(mutex);
      received.push_back(msg);
    },
    [&](bool online) {
      std::lock_guard lock(mutex);
      transitions.push_back(online);
    }
  }), "takeover listener failed");
  SilentClient old(server.port());
  require(send(old.socketHandle, "{", 1, 0) == 1, "partial JSON from first DCC failed");
  waitFor([&] {
    std::lock_guard lock(mutex);
    return transitions == std::vector<bool>{true};
  }, "first DCC was not accepted");

  TcpJsonClient replacement;
  require(replacement.start(server.port()), "replacement DCC failed to start");
  waitFor([&] {
    std::lock_guard lock(mutex);
    return transitions == std::vector<bool>{true, false, true};
  }, "live listener did not replace silent peer before heartbeat expiry", 2s);

  MobuStatePublisher publisher;
  ipc::MobuState snapshot;
  snapshot.takes.push_back({"Main", 0, 120});
  snapshot.bookmarks.emplace_back().id = "saved";
  snapshot.focalLengthMm = 65;
  snapshot.hold = true;
  const auto now = Clock::now();
  auto publish = [&] { return publisher.poll(replacement, now, false, [&] { return snapshot; }); };
  require(replacement.sendJson(makeIpcJson(ipc::Heartbeat{19})), "replacement heartbeat failed");
  require(publish() && !publish(), "initial publication or sampling throttle failed");
  publisher.reset();
  require(publish(), "unchanged full snapshot was suppressed after reset");
  const std::vector expected{makeIpcJson(snapshot), makeIpcJson(snapshot)};
  waitFor([&] {
    std::lock_guard lock(mutex);
    return received == expected;
  }, "replacement framing, heartbeat filtering or snapshot contents failed");
}

void frameRestart() {
  Microsoft::WRL::ComPtr<ID3D11Device> device;
  Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
  require(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
      D3D11_SDK_VERSION, &device, nullptr, &context)), "WARP device failed");
  const auto name = std::format("Local\\VCamRestart_{}", GetCurrentProcessId());
  SharedFrameReader reader(name);
  auto poll = [&] { return reader.poll(device.Get(), context.Get()); };
  for (uint8_t value : {uint8_t{11}, uint8_t{73}}) {
    SharedFrameWriter writer;
    std::vector<uint8_t> pixels(64, value);
    require(writer.open(name) && writer.publishBgra(4, 4, 16, pixels, value), "SHM publication failed");
    require(poll() == FrameStatus::Fresh && reader.timestampHns() == value &&
            std::memcmp(reader.frame().cpuBgraData, pixels.data(), pixels.size()) == 0,
            "reader reused the previous writer's frame");
    writer.close();
    require(poll() == FrameStatus::Absent && !reader.frame().gpuTexture, "closed frame was still retained");
    HANDLE mapping = OpenFileMappingA(FILE_MAP_READ, FALSE, name.c_str());
    require(mapping == nullptr, "reader kept closed producer's named mapping alive");
    HANDLE mutex = OpenMutexA(SYNCHRONIZE, FALSE, (name + "_Mutex").c_str());
    require(mutex == nullptr, "reader kept closed producer's named mutex alive");
  }

  SharedFrameWriter crashed;
  std::vector<uint8_t> pixels(64, 9);
  require(crashed.open(name) && crashed.publishBgra(4, 4, 16, pixels, 1) && poll() == FrameStatus::Fresh,
          "abandonment fixture failed to publish");
  HANDLE writerMutex = OpenMutexA(SYNCHRONIZE, FALSE, (name + "_Mutex").c_str());
  require(writerMutex != nullptr, "writer mutex did not exist");
  DWORD acquired{};
  std::thread([&] { acquired = WaitForSingleObject(writerMutex, 1000); }).join();
  CloseHandle(writerMutex);
  require(acquired == WAIT_OBJECT_0 && poll() == FrameStatus::Invalid && !reader.frame().gpuTexture,
          "reader did not discard abandoned generation");
  require(poll() == FrameStatus::Invalid, "reader reused an abandoned generation");
  crashed.close();
  SharedFrameWriter recovered;
  require(recovered.open(name) && recovered.publishBgra(4, 4, 16, pixels, 2) &&
          poll() == FrameStatus::Fresh && reader.timestampHns() == 2, "abandoned mapping blocked new writer");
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
  void expectPacket(const std::vector<uint8_t>& expected) {
    const auto dc = channel.load();
    waitFor([&] {
      while (auto msg = dc->receive()) {
        const auto& bytes = std::get<rtc::binary>(*msg);
        if (bytes.size() == expected.size() && std::memcmp(bytes.data(), expected.data(), bytes.size()) == 0) {
          return true;
        }
      }
      return false;
    }, "expected data channel packet did not arrive");
  }
  void requestTransform(bool granted) {
    constexpr std::u16string_view command = uR"({"VCamRequestTransformControl":{"Force":false}})";
    std::vector<uint8_t> packet{msg_id::kCommandIn, 0, 0};
    const auto* body = reinterpret_cast<const uint8_t*>(command.data());
    packet.insert(packet.end(), body, body + command.size() * sizeof(char16_t));
    channel.load()->send(reinterpret_cast<const rtc::byte*>(packet.data()), packet.size());
    expectPacket(buildGrantTransformControlCommand(granted));
  }
};

void gatewayReconnect() {
  GatewayConfig config;
  config.wsPort = config.ipcCtrlPort = 0;
  config.enableHud = false;
  config.source = VideoSource::Pattern;
  config.width = 320;
  config.height = 180;
  config.fps = 10;
  config.unsubscribedTimeoutMs = config.iceDisconnectGraceMs = 200;
  config.wsIdleTimeoutMs = 1500;
  config.dcSendFailureThreshold = 1;
  GatewayServer gateway;
  require(gateway.start(config), "gateway did not start");
  const auto port = gateway.boundWsPort();
  Viewer idle(port);
  waitFor([&] { return idle.ws.isClosed(); }, "idle unsubscribed viewer was not reaped", 2s);
  Viewer stalled(port);
  stalled.subscribe();
  require(stalled.nextSignal()["type"] == "offer", "stalled viewer received no offer");
  waitFor([&] { return stalled.ws.isClosed(); }, "stalled negotiation was not reaped", 3s);

  Viewer operatorA(port);
  operatorA.negotiate();
  operatorA.expectPacket(buildInputControlOwnership(true));
  operatorA.expectPacket(buildQualityControlOwnership(true));
  operatorA.requestTransform(true);
  Viewer viewer(port);
  viewer.negotiate();
  viewer.expectPacket(buildQualityControlOwnership(false));
  viewer.requestTransform(false);
  // Keep both same-IP connections quiet for longer than the negotiation timeout.
  for (int i = 0; i < 3; ++i) {
    viewer.expectPacket(buildResponseArkCountMessage(0));
  }
  require(operatorA.ws.isOpen() && viewer.ws.isOpen(), "watchdog reaped a healthy same-IP viewer");
  operatorA.ws.send(std::string(R"({"type":"unsubscribe"})"));
  viewer.expectPacket(buildGrantTransformControlCommand(true));
  viewer.expectPacket(buildQualityControlOwnership(true));
  waitFor([&] { return operatorA.ws.isClosed(); }, "unsubscribe left the old socket alive");
  viewer.channel.load()->close();
  waitFor([&] { return viewer.ws.isClosed(); }, "closed DC send failure did not reap the viewer", 3s);

  Viewer resumed(port);
  resumed.negotiate();
  resumed.expectPacket(buildInputControlOwnership(true));
  resumed.expectPacket(buildQualityControlOwnership(true));
  resumed.requestTransform(true);
  gateway.stop();
  waitFor([&] { return resumed.ws.isClosed(); }, "gateway shutdown left a viewer connected");
}
} // namespace

int main() {
  try {
    auto expiry = std::async(std::launch::async, heartbeatExpiry);
    poseResume();
    controlTakeover();
    frameRestart();
    gatewayReconnect();
    expiry.get();
    std::cout << "PASS: pose continuity, TCP heartbeat/takeover, full state resend, SHM restart and WebRTC reconnect\n";
    return 0;
  } catch (const std::exception& ex) {
    std::cerr << ex.what() << '\n';
    return 1;
  }
}
