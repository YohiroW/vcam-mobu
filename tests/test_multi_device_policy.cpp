#include "vcam/gateway_server.hpp"
#include "gateway_test_viewer.hpp"
#include <algorithm>
#include <iostream>

namespace {
using namespace vcam;
using namespace gateway_test;
using Json = nlohmann::json;
using Grants = std::vector<TransformGrantNotification>;
using QualityUpdates = std::vector<QualityControlNotification>;

void checkState() {
  for (auto policy : {ControlPolicy::Queue, ControlPolicy::Lock, ControlPolicy::FirstOnly}) {
    require(parseControlPolicy(toString(policy)) == policy, "Control policy round trip");
  }
  for (auto policy : {QualityPolicy::FollowOperator, QualityPolicy::FirstConnected}) {
    require(parseQualityPolicy(toString(policy)) == policy, "Quality policy round trip");
  }
  require(!parseControlPolicy("first") && !parseQualityPolicy("lock"), "Reject invalid policies");
  require(SessionState{}.policy().qualityPolicy == QualityPolicy::FirstConnected &&
          GatewayConfig{}.qualityPolicy == QualityPolicy::FollowOperator, "Quality policy defaults");

  SessionState state({ControlPolicy::Queue, QualityPolicy::FollowOperator, 3});
  bool owns{};
  require(state.tryConnectPlayer(1, owns) && owns, "First quality owner");
  require(state.tryConnectPlayer(2, owns) && !owns && state.tryConnectPlayer(3, owns), "Admit viewers");
  require(!state.tryConnectPlayer(4, owns) && state.tryConnectPlayer(1, owns) && owns, "Atomic capacity");
  require(state.canControlTouch(1) && !state.canControlTouch(2) && !state.canControlTouch(4), "Primary touch");
  require(state.requestTransformControl(1, false) == Grants{{1, true}}, "Grant first request");
  for (uint64_t id : {2, 2, 3}) {
    require(state.requestTransformControl(id, false) == Grants{{id, false}}, "Queued request denied");
  }
  require(state.queuedTransformRequesters() == std::vector<uint64_t>{2, 3}, "Suppress duplicate requests");
  const auto takeover = state.requestTransformControlWithPolicy(3, true);
  require(takeover.transformNotifications == Grants{{1, false}, {3, true}} &&
          takeover.qualityNotifications == QualityUpdates{{1, false}, {3, true}}, "Force revoke then grant");
  const auto left = state.onPlayerDisconnected(3);
  require(left.promotedTransformHolder == TransformGrantNotification{2, true} &&
          left.qualityUpdates == QualityUpdates{{3, false}, {2, true}}, "FIFO promotion and quality transfer");
  require(state.summary() == SessionSummary{2, 1, 0, 2, 2, ControlPolicy::Queue, QualityPolicy::FollowOperator},
          "Promoted session summary");

  state.setPolicy({ControlPolicy::FirstOnly, QualityPolicy::FirstConnected, 0});
  for (uint64_t id = 3; id <= 12; ++id) {
    require(state.tryConnectPlayer(id, owns) && !owns, "Unlimited capacity");
  }
  require(state.ownsQualityControl(1) && !state.ownsQualityControl(2), "First-connected quality independent");
  require(state.requestTransformControl(1, true) == Grants{{1, false}} && state.summary().queuedCount == 0,
          "First-only rejects force without queuing");
  state.onPlayerDisconnected(2);
  require(!state.transformHolder() && !state.onImplicitArKitTransform(99), "First-only waits for a live claimant");
  require(state.onImplicitArKitTransform(3) && state.canControlTouch(3) && !state.canControlTouch(1),
          "Remaining viewer claims empty slot");
  require(state.onPlayerDisconnected(1).newQualityOwner == 3, "Oldest remaining peer inherits first quality");
}

struct Messages {
  std::mutex mutex;
  std::vector<Json> received;
  void add(Json message) {
    std::lock_guard lock(mutex);
    received.push_back(std::move(message));
  }
  bool has(const Json& message) {
    std::lock_guard lock(mutex);
    return std::ranges::find(received, message) != received.end();
  }
  void expect(const Json& message) {
    const auto failure = "Missing message: " + message.dump();
    waitFor([&] { return has(message); }, failure.c_str());
  }
};

// Observe the gateway's renderer boundary while driving its real signalling, DC, UDP and TCP paths.
struct RecordingHud final : IHudRenderer {
  Callback fromHud;
  Messages messages;
  std::atomic<unsigned> touches{}, cancellations{};
  bool initialize(const HudRendererConfig&, ID3D11Device*, ID3D11DeviceContext*, Callback callback, Callback) override {
    fromHud = std::move(callback);
    return true;
  }
  void postHostMessageJson(std::string_view raw) override { messages.add(Json::parse(raw)); }
  void sendTouch(const TouchMessage&) override { ++touches; }
  void cancelAllTouches() override { ++cancellations; }
  void resize(uint32_t, uint32_t) override {}
  void shutdown() override {}
  HudTextureFrame latestFrame() const override { return {}; }
  bool isReady() const noexcept override { return true; }
  void prompt(int id) {
    fromHud(Json{{"type","requestStringPrompt"},{"requestId",id},{"title","Name"},{"defaultValue",""}}.dump());
  }
  void checkReadySnapshot(ControlPolicy control) {
    fromHud(R"({"type":"hudReady","version":1})");
    std::lock_guard lock(messages.mutex);
    const auto snapshot = std::ranges::find_if(messages.received, [](const Json& msg) {
      return msg.at("type") == "stateSnapshot";
    });
    require(snapshot != messages.received.end(), "HUD ready produced no snapshot");
    const auto& connection = snapshot->at("state").at("connection");
    require(connection.at("clientCount") == 2 && connection.at("viewerCount") == 1 &&
            connection.at("hasControl") == true && connection.at("queuedCount") == 0 &&
            connection.at("controlPolicy").get<std::string>() == toString(control), "HUD ready omitted live session status");
  }
};

std::vector<uint8_t> arkit(double timestamp) {
  std::vector<uint8_t> packet(73);
  packet[0] = msg_id::kArKitTransform;
  const float one = 1.0f;
  for (size_t i = 0; i < 4; ++i) {
    std::memcpy(packet.data() + 1 + i * 5 * sizeof(float), &one, sizeof(one));
  }
  std::memcpy(packet.data() + 65, &timestamp, sizeof(timestamp));
  return packet;
}

void expectPose(UdpPoseReceiver& receiver, double timestamp) {
  waitFor([&] {
    while (auto packet = receiver.tryReceive()) {
      if (packet->timestampSec == kJoystickOnlyTimestamp) {
        continue;
      }
      require(packet->timestampSec == timestamp, "Gateway forwarded viewer ARKit pose");
      return true;
    }
    return false;
  }, "Operator pose did not arrive");
}

// SCTP is ordered. This reply establishes that the gateway processed earlier input on this channel.
void barrier(Viewer& peer, const std::vector<uint8_t>& forbidden = {}) {
  peer.sendPacket({msg_id::kRequestInitialSettings});
  InitialSettingsConfig settings;
  settings.fps = 10;
  peer.expectPacket(buildInitialSettingsMessage(settings), forbidden);
}

void checkResize(Messages& dcc, RecordingHud& hud, Viewer& owner, Viewer& viewer) {
  const ipc::SetResolution denied{640, 360}, accepted{384, 352};
  viewer.sendCommand({{"resolution", {{"width", denied.width}, {"height", denied.height}}}});
  barrier(viewer);
  owner.sendCommand({{"resolution", {{"width", accepted.width}, {"height", accepted.height}}}});
  dcc.expect(makeIpcJson(accepted));
  hud.messages.expect(HudBridge::viewport(accepted.width, accepted.height));
  require(!dcc.has(makeIpcJson(denied)), "Viewer resize reached DCC");
}

void checkGateway(ControlPolicy control, QualityPolicy quality) {
  UdpPoseReceiver poses;
  require(poses.open(0), "Open test pose receiver");
  GatewayConfig config;
  config.wsPort = config.ipcCtrlPort = 0;
  config.ipcPosePort = poses.port();
  config.source = VideoSource::Pattern;
  config.width = 320;
  config.height = 180;
  config.fps = 10;
  config.hudUrl = "about:blank";
  config.controlPolicy = control;
  config.qualityPolicy = quality;
  config.maxClients = 2;
  RecordingHud* hud{};
  GatewayServer gateway([&] {
    auto renderer = std::make_unique<RecordingHud>();
    hud = renderer.get();
    return renderer;
  });
  require(gateway.start(config) && hud, "Start gateway and recording HUD");
  Viewer a(gateway.boundWsPort());
  a.negotiate();
  a.expectPacket(buildInputControlOwnership(true));
  a.expectPacket(buildQualityControlOwnership(true));
  Viewer b(gateway.boundWsPort());
  b.negotiate();
  b.expectPacket(buildInputControlOwnership(true));
  b.expectPacket(buildQualityControlOwnership(false));

  std::atomic<bool> rejected{};
  rtc::WebSocket overflow;
  overflow.onClosed([&] { rejected = true; });
  overflow.open(std::format("ws://127.0.0.1:{}/", gateway.boundWsPort()));
  waitFor([&] { return rejected.load(); }, "Excess websocket was not closed");
  require(a.ws.isOpen() && b.ws.isOpen(), "Admission displaced a healthy same-IP peer");

  Messages dcc;
  TcpJsonClient client;
  require(client.start(gateway.boundIpcCtrlPort(), {[&](const Json& message) { dcc.add(message); }, {}}),
          "Connect late DCC");
  auto expectStatus = [&](uint32_t clients, uint32_t viewers, uint32_t queued, bool op) {
    dcc.expect(makeIpcJson(ipc::GatewayStatus{clients, viewers, queued, op, std::string(toString(control))}));
  };
  expectStatus(2, 2, 0, false);
  const std::vector<uint8_t> touch{msg_id::kTouchStart, 1, 0, 1, 0, 1, 0, 255, 1};
  b.sendPacket(touch);
  barrier(b);
  require(hud->touches == 0, "Secondary viewer touched HUD before first claim");
  a.sendPacket(touch);
  barrier(a);
  require(hud->touches == 1, "Primary peer could not touch HUD before first claim");
  hud->prompt(41);
  a.expectPacket(buildStringPromptCommand(41, "Name"));

  b.sendPacket(arkit(1));
  expectPose(poses, 1);
  expectStatus(2, 1, 0, true);
  hud->checkReadySnapshot(control);
  require(hud->cancellations == 1, "Implicit claim did not cancel primary touch");
  hud->messages.expect({{"type","stringPromptResult"},{"requestId",41},{"cancelled",true},{"text",""}});
  const bool follows = quality == QualityPolicy::FollowOperator;
  if (follows) {
    a.expectPacket(buildQualityControlOwnership(false));
    b.expectPacket(buildQualityControlOwnership(true));
    checkResize(dcc, *hud, b, a);
  } else {
    barrier(a, buildQualityControlOwnership(false));
    barrier(b, buildQualityControlOwnership(true));
    checkResize(dcc, *hud, a, b);
  }

  hud->prompt(42);
  const auto prompt = buildStringPromptCommand(42, "Name");
  b.expectPacket(prompt);
  a.sendPacket({msg_id::kVCamStringPromptResponse, 42, 0, 0, 2, 0, 'X', 0});
  a.sendPacket(touch);
  a.sendPacket(arkit(99));
  barrier(a, prompt);
  require(hud->touches == 1, "Viewer touched HUD after operator claimed it");
  b.sendPacket(arkit(2));
  expectPose(poses, 2);
  b.sendPacket({msg_id::kVCamStringPromptResponse, 42, 0, 0, 2, 0, 'B', 0});
  hud->messages.expect({{"type","stringPromptResult"},{"requestId",42},{"cancelled",false},{"text","B"}});
  require(!hud->messages.has({{"type","stringPromptResult"},{"requestId",42},{"cancelled",false},{"text","X"}}),
          "Viewer completed operator prompt");

  const bool takeover = control == ControlPolicy::Queue;
  a.requestTransform(takeover, true);
  if (takeover) {
    b.expectPacket(buildGrantTransformControlCommand(false));
    if (follows) {
      b.expectPacket(buildQualityControlOwnership(false));
      a.expectPacket(buildQualityControlOwnership(true));
    } else {
      barrier(a, buildQualityControlOwnership(true));
      barrier(b, buildQualityControlOwnership(false));
    }
    b.requestTransform(false);
    b.requestTransform(false);
    expectStatus(2, 1, 1, true);
    a.ws.send(std::string(R"({"type":"unsubscribe"})"));
    a.expectPacket(buildQualityControlOwnership(false));
    b.expectPacket(buildGrantTransformControlCommand(true));
    b.expectPacket(buildQualityControlOwnership(true));
  } else {
    const bool queued = control == ControlPolicy::Lock;
    expectStatus(2, 1, queued ? 1u : 0u, true);
    b.ws.send(std::string(R"({"type":"unsubscribe"})"));
    b.expectPacket(buildQualityControlOwnership(false));
    if (queued) {
      a.expectPacket(buildGrantTransformControlCommand(true));
    } else {
      expectStatus(1, 1, 0, false);
    }
    a.expectPacket(buildQualityControlOwnership(true));
    if (!queued) {
      a.requestTransform(true);
    }
  }
  expectStatus(1, 0, 0, true);
  gateway.stop();
  expectStatus(0, 0, 0, false);
}
} // namespace

int main() try {
  checkState();
  checkGateway(ControlPolicy::Queue, QualityPolicy::FollowOperator);
  checkGateway(ControlPolicy::Queue, QualityPolicy::FirstConnected);
  checkGateway(ControlPolicy::Lock, QualityPolicy::FollowOperator);
  checkGateway(ControlPolicy::FirstOnly, QualityPolicy::FollowOperator);
  std::cout << "PASS: multi-device admission, ownership, pose, touch, resize, prompt isolation and telemetry\n";
  return 0;
} catch (const std::exception& ex) {
  std::cerr << ex.what() << '\n';
  return 1;
}
