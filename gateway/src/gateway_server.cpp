#include "vcam/gateway_server.hpp"
#include "vcam/hud_prefs.hpp"

#include <rtc/rtc.hpp>
#include <ws2tcpip.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <format>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <variant>

namespace vcam {
namespace {

using Clock = std::chrono::steady_clock;
using IceState = rtc::PeerConnection::IceState;

std::string remoteIpFromAddress(const std::string& address) {
  if (address.starts_with('[')) {
    const auto end = address.find(']');
    return end == std::string::npos ? std::string{} : address.substr(1, end - 1);
  }
  const auto colon = address.rfind(':');
  if (colon == std::string::npos) {
    return address;
  }
  // libdatachannel also appends the numeric service to unbracketed IPv6 hosts.
  uint16_t port{};
  const auto end = address.data() + address.size();
  const auto parsed = std::from_chars(address.data() + colon + 1, end, port);
  if (parsed.ec == std::errc{} && parsed.ptr == end) {
    const auto host = address.substr(0, colon);
    const auto numericHost = host.substr(0, host.find('%'));
    IN6_ADDR buffer{};
    if (inet_pton(AF_INET6, numericHost.c_str(), &buffer) == 1 ||
        inet_pton(AF_INET, numericHost.c_str(), &buffer) == 1) {
      return host;
    }
  }
  return address;
}

bool urlHasOfferToReceiveTrue(const std::optional<std::string>& pathOpt) {
  if (!pathOpt.has_value()) {
    return false;
  }
  const std::string& path = *pathOpt;
  const size_t qPos = path.find('?');
  if (qPos == std::string::npos) {
    return false;
  }
  std::string query = path.substr(qPos + 1);
  for (char& ch : query) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }

  size_t start = 0;
  while (start < query.size()) {
    size_t amp = query.find('&', start);
    if (amp == std::string::npos) {
      amp = query.size();
    }
    if (query.compare(start, amp - start, "offertoreceive=true") == 0) {
      return true;
    }
    start = amp + 1;
  }
  return false;
}

std::unordered_map<std::string, int> parseMidMapFromSdp(const std::string& sdp) {
  std::unordered_map<std::string, int> result;
  std::istringstream iss(sdp);
  std::string line;
  int mIndex = -1;
  while (std::getline(iss, line)) {
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    if (line.rfind("m=", 0) == 0) {
      ++mIndex;
    } else if (mIndex >= 0 && line.rfind("a=mid:", 0) == 0) {
      result[line.substr(6)] = mIndex;
    }
  }
  return result;
}

} // namespace

struct GatewayServer::WebRtcHolder {
  std::unique_ptr<rtc::WebSocketServer> wsServer;
};

struct GatewayServer::PeerSession {
  uint64_t playerId{0};
  std::shared_ptr<rtc::WebSocket> ws;
  std::string remoteIp;
  std::atomic<bool> offerToReceive{false};
  std::atomic<bool> subscribed{false};
  std::atomic<bool> closed{false};

  std::mutex mutex;
  Clock::time_point connectedAt{Clock::now()}, lastActivityAt{connectedAt};
  std::optional<Clock::time_point> disconnectedSince;
  IceState iceState{IceState::New};
  uint32_t consecutiveDcSendFailures{};
  bool dcWasOpen{};
  std::shared_ptr<rtc::PeerConnection> pc;
  std::shared_ptr<rtc::Track> videoTrack;
  std::shared_ptr<rtc::RtpPacketizationConfig> rtpConfig;
  std::shared_ptr<rtc::DataChannel> dc;
  bool remoteDescSet{false};
  std::vector<IceCandidateData> pendingRemoteCandidates;
  std::unordered_map<std::string, int> midToIndex;
  std::chrono::steady_clock::time_point streamStart{};
  bool streamStartInit{false};

  // The WS message callback serializes resubscription. During retirement that
  // callback is detached first. RTC can synchronously invoke callbacks on close.
  void closeSubscription() {
    if (!pc) {
      return;
    }
    pc->resetCallbacks();
    std::shared_ptr<rtc::DataChannel> channel;
    std::shared_ptr<rtc::Track> track;
    std::shared_ptr<rtc::PeerConnection> connection;
    {
      std::lock_guard lock(mutex);
      channel = std::move(dc);
      track = std::move(videoTrack);
      connection = std::move(pc);
      dcWasOpen = false;
      consecutiveDcSendFailures = 0;
      disconnectedSince.reset();
      iceState = IceState::New;
      remoteDescSet = false;
      pendingRemoteCandidates.clear();
    }
    if (channel) {
      channel->resetCallbacks();
      channel->close();
    }
    if (track) {
      track->resetCallbacks();
      track->close();
    }
    connection->close();
  }

  bool expired(const GatewayConfig& config, Clock::time_point now) const {
    if (config.dcSendFailureThreshold > 0 && consecutiveDcSendFailures >= config.dcSendFailureThreshold) {
      return true;
    }
    if (iceState == IceState::Disconnected) {
      return config.iceDisconnectGraceMs > 0 && disconnectedSince &&
             now - *disconnectedSince >= std::chrono::milliseconds(config.iceDisconnectGraceMs);
    }
    if (iceState == IceState::Connected || iceState == IceState::Completed || (dc && dc->isOpen())) {
      return false;
    }
    const auto timeout = subscribed ? config.wsIdleTimeoutMs : config.unsubscribedTimeoutMs;
    return timeout > 0 && now - lastActivityAt >= std::chrono::milliseconds(timeout);
  }
};

GatewayServer::GatewayServer(HudRendererFactory createHudRenderer)
    : createHudRenderer_(std::move(createHudRenderer)), webrtc_(std::make_unique<WebRtcHolder>()) {}
GatewayServer::~GatewayServer() {
  stop();
}

void GatewayServer::logLine(const std::string& msg) {
  std::lock_guard lock(logMutex_);
  std::cout << msg << '\n' << std::flush;
}

void GatewayServer::startHud() {
  if (!config_.enableHud) {
    return;
  }
  namespace fs = std::filesystem;
  fs::path dir = std::u8string(config_.hudDir.begin(), config_.hudDir.end());
  if (dir.empty() && config_.hudUrl.empty()) {
    wchar_t module[32768]{};
    GetModuleFileNameW(nullptr, module, static_cast<DWORD>(std::size(module)));
    const auto exe = fs::path(module).parent_path();
    for (const auto& path : {exe / "hud", exe / "../hud/dist", exe / "../../hud/dist", fs::path("hud/dist")}) {
      std::error_code ec;
      if (fs::is_regular_file(path / "index.html", ec)) {
        dir = path;
        break;
      }
    }
  }
  std::error_code ec;
  if (config_.hudUrl.empty() && (dir.empty() || !fs::is_regular_file(dir / "index.html", ec))) {
    logLine("[HUD] HUD index.html was not found. Streaming video only.");
    return;
  }

  std::lock_guard lock(hudMutex_);
  hudBridge_ = HudBridge{};
  hudBridge_.setSessionSummary(sessionState_.summary());
  hudPrefsPath_ = config_.hudPrefsPath.empty()
      ? defaultHudPrefsPath()
      : fs::path(std::u8string(config_.hudPrefsPath.begin(), config_.hudPrefsPath.end()));
  const auto prefs = loadHudPrefs(hudPrefsPath_);
  hudBridge_.setUiScale(config_.hudScaleOverride ? *config_.hudScaleOverride : prefs.uiScale);
  hudBridge_.setLanguage(config_.hudLanguageOverride ? *config_.hudLanguageOverride : prefs.language);
  hudWidth_ = config_.width;
  hudHeight_ = config_.height;
  lastHudPose_ = {};
  hudPoseCount_ = 0;
  touchOwner_.reset();
  promptOwners_.clear();
  auto renderer = createHudRenderer_();
  if (!renderer) {
    logLine("[HUD] CEF support is unavailable in this build. Streaming video only.");
    return;
  }
  const auto utf8 = dir.u8string();
  HudRendererConfig cfg{hudWidth_,hudHeight_,config_.fps,std::string(utf8.begin(),utf8.end()),config_.hudUrl,{}};
  if (!compositor_.initialize(patternSource_.device(), patternSource_.context()) ||
      !renderer->initialize(cfg, patternSource_.device(), patternSource_.context(),
                            [this](const auto& raw) { handleHudMessage(raw); },
                            [this](const auto& line) { logLine(line); })) {
    logLine("[HUD] Offscreen rendering initialization failed. Streaming video only.");
    return;
  }
  hudRenderer_ = std::move(renderer);
}

void GatewayServer::stopHud() {
  std::unique_ptr<IHudRenderer> renderer;
  {
    std::lock_guard lock(hudMutex_);
    renderer = std::move(hudRenderer_);
  }
  if (renderer) {
    renderer->shutdown();
  }
  compositor_.shutdown();
}

void GatewayServer::flushHudPatchLocked() {
  if (hudRenderer_ && hudRenderer_->isReady()) {
    auto patch = hudBridge_.takePatch();
    if (!patch.is_null()) {
      hudRenderer_->postHostMessageJson(patch.dump());
    }
  }
}

void GatewayServer::sendJoystickPoseLocked() {
  IpcPosePacket packet;
  packet.seq = ++poseSeq_;
  hudBridge_.applyJoystickOnlyPose(packet);
  poseSender_.send(packet);
}

void GatewayServer::resetInputLocked() {
  hudBridge_.resetInput();
  sendJoystickPoseLocked();
}

void GatewayServer::sendHudPrompt(const nlohmann::json& command) {
  std::lock_guard arbitrationLock(arbitrationMutex_);
  const int16_t requestId = command["requestId"];
  const auto packet = buildStringPromptCommand(requestId, command["title"].get_ref<const std::string&>(),
                                                command["defaultValue"].get_ref<const std::string&>());
  std::shared_ptr<PeerSession> peer;
  {
    std::lock_guard lock(hudMutex_);
    if (!hudRenderer_) {
      return;
    }
    auto owner = sessionState_.transformHolder();
    if (!owner) {
      owner = sessionState_.qualityOwner();
    }
    if (owner) {
      peer = findPeer(*owner);
      if (peer) {
        promptOwners_[requestId] = *owner;
      }
    }
  }
  if (peer && sendDcBinary(peer, packet)) {
    return;
  }
  std::lock_guard lock(hudMutex_);
  if (hudRenderer_ && (!peer || promptOwners_.erase(requestId))) {
    hudRenderer_->postHostMessageJson(nlohmann::json{{"type","stringPromptResult"},{"requestId",requestId},
                                                     {"cancelled",true},{"text",""}}.dump());
  }
}

void GatewayServer::handleHudMessage(const std::string& raw) {
  auto cmd = nlohmann::json::parse(raw, nullptr, false);
  if (!HudBridge::validCommand(cmd)) {
    return;
  }
  const auto& type = cmd["type"];
  if (type == "requestStringPrompt") {
    sendHudPrompt(cmd);
    return;
  }
  std::lock_guard lock(hudMutex_);
  if (!hudRenderer_) {
    return;
  }
  if (type == "hudReady" || type == "requestState") {
    hudBridge_.setSessionSummary(sessionState_.summary());
    hudRenderer_->postHostMessageJson(HudBridge::viewport(hudWidth_,hudHeight_).dump());
    hudRenderer_->postHostMessageJson(hudBridge_.snapshot().dump());
    hudBridge_.takePatch();
    if (type == "hudReady") {
      promptOwners_.clear();
      if (hudBridge_.hasActiveJoystick()) {
        resetInputLocked();
      }
      logLine("[HUD] Renderer bridge ready.");
    }
    return;
  }
  if (type == "setHudVisibility") {
    logLine(cmd["hidden"] == true ? "[HUD] Controls hidden." : "[HUD] Controls visible.");
  }
  const bool wasFlying = hudBridge_.hasActiveJoystick();
  if (auto ipc = hudBridge_.applyCommand(cmd)) {
    // Both IPC transports trigger recenter in the current plugin. Deliver the
    // edge on TCP, or on the next pose if no control channel accepted it.
    if (!controlServer_.sendJson(*ipc) && type == "setModifiers" && cmd.value("zeroOut",false)) {
      hudBridge_.queueZeroPulse();
    }
  }
  if ((type == "setUiScale" || type == "setLanguage") &&
      !saveHudPrefs(hudPrefsPath_, {hudBridge_.uiScale(), hudBridge_.language()})) {
    logLine("[HUD] Warning: Could not save the HUD preferences.");
  }
  if (wasFlying && !hudBridge_.hasActiveJoystick()) {
    sendJoystickPoseLocked();
  }
  flushHudPatchLocked();
}

void GatewayServer::releaseHudInput(uint64_t playerId) {
  std::lock_guard lock(hudMutex_);
  std::erase_if(promptOwners_, [&](const auto& pending) {
    if (pending.second != playerId) {
      return false;
    }
    if (hudRenderer_) {
      hudRenderer_->postHostMessageJson(nlohmann::json{{"type","stringPromptResult"},{"requestId",pending.first},
                                                       {"cancelled",true},{"text",""}}.dump());
    }
    return true;
  });
  if (touchOwner_ == playerId) {
    if (hudRenderer_) {
      hudRenderer_->cancelAllTouches();
    }
    resetInputLocked();
    touchOwner_.reset();
  }
}

uint16_t GatewayServer::boundWsPort() const noexcept {
  if (webrtc_ && webrtc_->wsServer) {
    return webrtc_->wsServer->port();
  }
  return config_.wsPort;
}

bool GatewayServer::start(const GatewayConfig& config) {
  stop();
  {
    std::lock_guard lock(resizeMutex_);
    pendingResize_.reset();
    lastResolution_.reset();
  }
  config_ = config;
  sessionState_.setPolicy({config.controlPolicy, config.qualityPolicy, config.maxClients});
  lastSessionSummary_.reset();
  config_.width = clampEvenDimension(config_.width);
  config_.height = clampEvenDimension(config_.height);
  config_.fps = std::clamp(config_.fps, 1u, 240u);
  instanceGuid_ = generateRandomGuid();

  if (!patternSource_.initialize(config_.width, config_.height)) {
    logLine("[Gateway] Failed to initialize D3D11 test pattern source.");
    return false;
  }

  EncoderConfig encCfg{};
  encCfg.width = config_.width;
  encCfg.height = config_.height;
  encCfg.fps = config_.fps;
  encCfg.bitrateBps = config_.bitrateBps;
  encCfg.backend = config_.encoderBackend;

  if (!encoder_.initialize(encCfg, patternSource_.device())) {
    logLine(std::format("[Gateway] Failed to initialize H.264 encoder: {}", encoder_.lastError()));
    return false;
  }

  logLine(std::format("[Encoder] Active MFT: '{}' (hw={}, async={}, {}x{}@{}fps, {} bps)",
                      encoder_.selectedEncoderName(), encoder_.isHardwareAccelerated(),
                      encoder_.isAsyncMft(), encoder_.width(), encoder_.height(), encoder_.fps(),
                      config_.bitrateBps));

  rtc::InitLogger(rtc::LogLevel::Warning);
  startHud();

  JsonCallbacks callbacks;
  callbacks.onConnectionChanged = [this](bool connected) {
    {
      std::lock_guard lock(hudMutex_);
      hudBridge_.setConnected(connected);
    }
    logLine(connected ? "[IPC] DCC connected" : "[IPC] DCC disconnected");
    if (connected) {
      std::lock_guard arbitrationLock(arbitrationMutex_);
      broadcastSessionSummary(true);
      std::lock_guard lock(resizeMutex_);
      if (lastResolution_) {
        controlServer_.sendJson(makeIpcJson(*lastResolution_));
      }
      controlServer_.sendJson(makeIpcJson(ipc::RequestState{}));
    }
  };
  callbacks.onMessage = [this, lastSummary = std::string{}](const nlohmann::json& message) mutable {
    if (message.contains("type") && message["type"] == ipc::MobuState::type) {
      try {
        const auto state = message.get<ipc::MobuState>();
        {
          std::lock_guard lock(hudMutex_);
          hudBridge_.receiveMobuState(state, !state.cameraName.empty() && message.contains("positionCm"));
        }
        auto summary = std::format("[Mobu] camera='{}' take='{}' playing={} recording={} {} {}x{}",
            state.cameraName, state.takeName, state.isPlaying, state.isRecording,
            state.captureTransport, state.captureWidth, state.captureHeight);
        if (summary != lastSummary) {
          logLine(summary);
          lastSummary = std::move(summary);
        }
      } catch (const nlohmann::json::exception&) {
        logLine("[IPC] Invalid mobuState");
      }
    }
  };
  if (!poseSender_.open(config_.ipcPosePort) || !controlServer_.start(config_.ipcCtrlPort, std::move(callbacks))) {
    logLine(std::format("[IPC] Failed to open UDP {} or TCP {} on loopback", config_.ipcPosePort, config_.ipcCtrlPort));
    stop();
    return false;
  }

  try {
    rtc::WebSocketServer::Configuration wsCfg{};
    wsCfg.port = config_.wsPort;
    wsCfg.enableTls = false;
    webrtc_->wsServer = std::make_unique<rtc::WebSocketServer>(wsCfg);
  } catch (const std::exception& ex) {
    logLine(std::format("[WebSocket] Failed to start server on port {}: {}", config_.wsPort,
                        ex.what()));
    stop();
    return false;
  }

  const uint16_t actualWsPort = webrtc_->wsServer->port();
  streamReady_.store(true, std::memory_order_release);

  DiscoveryBeaconConfig beaconCfg{};
  beaconCfg.guid = instanceGuid_;
  beaconCfg.wsPort = actualWsPort;
  beaconCfg.friendlyName = config_.friendlyName;
  beaconCfg.readyFlag = &streamReady_;
  beaconCfg.logCallback = [this](const std::string& m) { logLine(m); };

  if (!discoveryBeacon_.start(beaconCfg)) {
    logLine("[Discovery] Warning: UDP 6667 discovery beacon failed to bind; manual IP:port "
            "connection still works.");
  } else {
    std::string adaptersStr;
    for (const auto& ip : discoveryBeacon_.joinedAdapters()) {
      if (!adaptersStr.empty()) {
        adaptersStr += ", ";
      }
      adaptersStr += ip;
    }
    logLine(std::format("[Discovery] Listening UDP 0.0.0.0:{} (multicast {}), adapters: [{}]",
                        kDiscoveryPort, kDiscoveryMulticastGroup, adaptersStr));
  }

  webrtc_->wsServer->onClient([this](std::shared_ptr<rtc::WebSocket> incoming) {
    if (!running_.load(std::memory_order_acquire)) {
      return;
    }
    auto holder = std::make_shared<std::shared_ptr<rtc::WebSocket>>(std::move(incoming));
    onWebSocketClient(holder);
  });

  running_.store(true, std::memory_order_release);
  videoThread_ = std::thread([this]() { videoPumpLoop(); });
  timerThread_ = std::thread([this]() { oneHzTimerLoop(); });

  logLine(std::format("[Gateway] Ready! Name='{}', StreamerId='{}', WS Port={}",
                      config_.friendlyName, config_.streamerId, actualWsPort));
  return true;
}

void GatewayServer::stop() {
  running_.store(false, std::memory_order_release);
  streamReady_.store(false, std::memory_order_release);
  if (webrtc_ && webrtc_->wsServer) {
    webrtc_->wsServer->stop();
    webrtc_->wsServer.reset();
  }
  discoveryBeacon_.stop();

  if (videoThread_.joinable()) {
    videoThread_.join();
  }
  if (timerThread_.joinable()) {
    timerThread_.join();
  }
  std::vector<uint64_t> toClose;
  {
    std::lock_guard lock(sessionsMutex_);
    for (auto& [id, sess] : sessions_) {
      toClose.push_back(id);
    }
  }
  for (const auto id : toClose) {
    cleanupPeer(id);
  }
  closeRetiredPeers();
  controlServer_.stop();
  stopHud();
  poseSender_.close();
  encoder_.shutdown();
}

void GatewayServer::onWebSocketClient(const std::shared_ptr<void>& wsVoid) {
  if (!wsVoid) {
    return;
  }
  auto wsPtr = *static_cast<const std::shared_ptr<rtc::WebSocket>*>(wsVoid.get());
  if (!wsPtr) {
    return;
  }

  const uint64_t playerId = nextPlayerId_.fetch_add(1, std::memory_order_relaxed);
  auto session = std::make_shared<PeerSession>();
  session->playerId = playerId;
  session->ws = wsPtr;
  const auto remoteAddr = wsPtr->remoteAddress().value_or("");
  session->remoteIp = remoteIpFromAddress(remoteAddr);

  std::vector<uint64_t> siblings;
  if (!session->remoteIp.empty()) {
    std::lock_guard lock(sessionsMutex_);
    for (const auto& [id, other] : sessions_) {
      if (other->remoteIp == session->remoteIp) {
        siblings.push_back(id);
      }
    }
  }
  for (const auto id : siblings) {
    cleanupPeer(id, CleanupReason::StaleSibling);
  }

  {
    std::lock_guard arbitrationLock(arbitrationMutex_);
    bool ownsQuality{};
    if (!sessionState_.tryConnectPlayer(playerId, ownsQuality)) {
      logLine(std::format("[Session] Rejecting player {}: maxClients ({}) reached", playerId, config_.maxClients));
      wsPtr->close();
      return;
    }
    {
      std::lock_guard lock(sessionsMutex_);
      sessions_[playerId] = session;
    }
    broadcastSessionSummary();
  }

  logLine(std::format("[WS] Player {} connected from {}", playerId, remoteAddr));

  std::weak_ptr<PeerSession> weakSess = session;

  auto onOpenAction = [this, weakSess]() {
    auto s = weakSess.lock();
    if (!s || !running_.load(std::memory_order_acquire)) {
      return;
    }
    s->offerToReceive = urlHasOfferToReceiveTrue(s->ws->path());
    {
      std::lock_guard lock(s->mutex);
      s->lastActivityAt = Clock::now();
    }
    logLine(std::format("[WS] Player {} handshake open (path='{}', offerToReceive={})",
                        s->playerId, s->ws->path().value_or("/"), s->offerToReceive.load()));

    nlohmann::json cfgMsg = {
        {"type", "config"},
        {"peerConnectionOptions", {{"iceServers", nlohmann::json::array()}}},
    };
    sendWsBinaryJson(s, cfgMsg);
  };

  wsPtr->onOpen(std::move(onOpenAction));
  wsPtr->onMessage([this, weakSess](rtc::message_variant data) {
    auto s = weakSess.lock();
    if (!s || !running_.load(std::memory_order_acquire)) {
      return;
    }
    std::string text;
    if (std::holds_alternative<std::string>(data)) {
      text = std::get<std::string>(data);
    } else {
      const auto& bin = std::get<rtc::binary>(data);
      text.assign(reinterpret_cast<const char*>(bin.data()), bin.size());
    }
    handleSignallingText(s, text);
  });

  wsPtr->onClosed([this, weakSess]() {
    auto s = weakSess.lock();
    if (!s) {
      return;
    }
    logLine(std::format("[WS] Player {} disconnected", s->playerId));
    cleanupPeer(s->playerId);
  });

  wsPtr->onError([this, weakSess](const std::string& err) {
    auto s = weakSess.lock();
    if (!s) {
      return;
    }
    logLine(std::format("[WS] Player {} error: {}", s->playerId, err));
    // libdatachannel reports terminal TCP, proxy, TLS and handshake failures here.
    cleanupPeer(s->playerId);
  });
}

void GatewayServer::sendWsBinaryJson(const std::shared_ptr<PeerSession>& session,
                                     const nlohmann::json& j) {
  if (!session || session->closed || !session->ws || !session->ws->isOpen()) {
    return;
  }
  const std::string utf8 = j.dump();
  try {
    // CRITICAL: Flutter Unreal VCam expects server->phone signalling JSON in binary WebSocket frames (opcode 0x2).
    session->ws->send(reinterpret_cast<const rtc::byte*>(utf8.data()), utf8.size());
  } catch (const std::exception& ex) {
    logLine(std::format("[WS] Send failed for player {}: {}", session->playerId, ex.what()));
  }
}

bool GatewayServer::sendDcBinary(const std::shared_ptr<PeerSession>& session,
                                 const std::vector<uint8_t>& bytes) {
  std::shared_ptr<rtc::DataChannel> dc;
  {
    std::lock_guard lock(session->mutex);
    if (session->closed) {
      return false;
    }
    dc = session->dc;
  }
  const bool open = dc && dc->isOpen();
  bool sent = false;
  if (open) {
    try {
      // A false return means SCTP buffered the message; it was still accepted.
      dc->send(reinterpret_cast<const rtc::byte*>(bytes.data()), bytes.size());
      sent = true;
    } catch (const std::exception&) {
    }
  }
  {
    std::lock_guard lock(session->mutex);
    if (!session->closed && session->dc == dc) {
      // Latch a failed channel for the watchdog. Retiring it inline could interrupt
      // an ownership transition halfway through sending its revoke/grant pair.
      const auto threshold = config_.dcSendFailureThreshold;
      if (threshold && session->consecutiveDcSendFailures >= threshold) {
        return sent;
      }
      if (sent) {
        session->consecutiveDcSendFailures = 0;
      } else if (open || session->dcWasOpen) {
        ++session->consecutiveDcSendFailures;
      }
    }
  }
  return sent;
}

void GatewayServer::handleSignallingText(const std::shared_ptr<PeerSession>& session,
                                         const std::string& text) {
  {
    std::lock_guard lock(session->mutex);
    if (session->closed) {
      return;
    }
    session->lastActivityAt = Clock::now();
  }
  nlohmann::json msg;
  try {
    msg = nlohmann::json::parse(text);
  } catch (...) {
    logLine(std::format("[WS] Player {} sent invalid JSON: {}", session->playerId, text));
    return;
  }

  if (!msg.is_object() || !msg.contains("type") || !msg.at("type").is_string()) {
    return;
  }

  const std::string type = msg.at("type").get<std::string>();

  if (type == "listStreamers") {
    nlohmann::json reply = {
        {"type", "streamerList"},
        {"ids", nlohmann::json::array({config_.streamerId})},
    };
    sendWsBinaryJson(session, reply);
    return;
  }

  if (type == "ping") {
    const auto nowSec = std::chrono::duration_cast<std::chrono::seconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
    sendWsBinaryJson(session, nlohmann::json{{"type", "pong"}, {"time", nowSec}});
    return;
  }

  if (type == "subscribe") {
    const std::string requestedId = msg.value("streamerId", std::string{});
    if (!requestedId.empty() && requestedId != config_.streamerId) {
      logLine(std::format("[WS] Player {} subscribed to unknown streamer '{}', ignoring",
                          session->playerId, requestedId));
      return;
    }
    logLine(std::format("[WS] Player {} subscribed to '{}'", session->playerId,
                        config_.streamerId));
    startPeerSubscription(session);
    return;
  }

  if (type == "unsubscribe") {
    logLine(std::format("[WS] Player {} unsubscribed", session->playerId));
    cleanupPeer(session->playerId);
    return;
  }

  if (type == "answer" || type == "offer") {
    const std::string sdp = msg.value("sdp", std::string{});
    if (sdp.empty()) {
      return;
    }
    std::shared_ptr<rtc::PeerConnection> pc;
    std::vector<IceCandidateData> queued;
    std::unordered_map<std::string, int> midMap;
    {
      std::lock_guard lock(session->mutex);
      pc = session->pc;
    }
    if (!pc) {
      return;
    }
    try {
      const rtc::Description::Type descType =
          (type == "offer") ? rtc::Description::Type::Offer : rtc::Description::Type::Answer;
      pc->setRemoteDescription(rtc::Description(sdp, descType));
      if (type == "offer" && session->offerToReceive) {
        pc->setLocalDescription(rtc::Description::Type::Answer);
      }

      std::lock_guard lock(session->mutex);
      session->remoteDescSet = true;
      queued = std::move(session->pendingRemoteCandidates);
      session->pendingRemoteCandidates.clear();
      midMap = session->midToIndex;
    } catch (const std::exception& ex) {
      logLine(std::format("[WebRTC] Player {} setRemoteDescription failed: {}", session->playerId,
                          ex.what()));
      return;
    }

    for (const auto& c : queued) {
      try {
        std::string mid = c.sdpMid;
        if (mid.empty()) {
          for (const auto& [k, idx] : midMap) {
            if (idx == c.sdpMLineIndex) {
              mid = k;
              break;
            }
          }
        }
        if (mid.empty()) {
          pc->addRemoteCandidate(rtc::Candidate(c.candidate));
        } else {
          pc->addRemoteCandidate(rtc::Candidate(c.candidate, mid));
        }
      } catch (...) {
      }
    }
    return;
  }

  if (type == "iceCandidate") {
    const auto candOpt = parseInboundIceCandidate(msg);
    if (!candOpt.has_value()) {
      return;
    }
    std::shared_ptr<rtc::PeerConnection> pc;
    bool ready = false;
    std::unordered_map<std::string, int> midMap;
    {
      std::lock_guard lock(session->mutex);
      pc = session->pc;
      ready = session->remoteDescSet;
      if (!ready) {
        session->pendingRemoteCandidates.push_back(*candOpt);
        return;
      }
      midMap = session->midToIndex;
    }
    if (pc) {
      try {
        std::string mid = candOpt->sdpMid;
        if (mid.empty()) {
          for (const auto& [k, idx] : midMap) {
            if (idx == candOpt->sdpMLineIndex) {
              mid = k;
              break;
            }
          }
        }
        if (mid.empty()) {
          pc->addRemoteCandidate(rtc::Candidate(candOpt->candidate));
        } else {
          pc->addRemoteCandidate(rtc::Candidate(candOpt->candidate, mid));
        }
      } catch (...) {
      }
    }
  }
}

void GatewayServer::startPeerSubscription(const std::shared_ptr<PeerSession>& session) {
  if (session->subscribed) {
    session->closeSubscription();
    releaseHudInput(session->playerId);
  }
  {
    std::lock_guard lock(session->mutex);
    if (session->closed) {
      return;
    }
    session->subscribed = true;
  }
  refreshPeerStream();

  rtc::Configuration pcConfig{};
  pcConfig.disableAutoNegotiation = true;

  auto pc = std::make_shared<rtc::PeerConnection>(pcConfig);

  // Add H.264 SendOnly video track
  const uint32_t ssrc = static_cast<uint32_t>(0x41564300u + (session->playerId & 0xFFu));
  rtc::Description::Video video("video", rtc::Description::Direction::SendOnly);
  constexpr int kH264PayloadType = 96;
  video.addH264Codec(kH264PayloadType);
  video.addSSRC(ssrc, "vcam", "pixelstreaming_video_track_label",
                "pixelstreaming_video_track_label");
  auto track = pc->addTrack(video);

  auto rtpConfig = std::make_shared<rtc::RtpPacketizationConfig>(
      ssrc, "vcam", static_cast<uint8_t>(kH264PayloadType), rtc::H264RtpPacketizer::ClockRate);
  auto packetizer = std::make_shared<rtc::H264RtpPacketizer>(
      rtc::NalUnit::Separator::StartSequence, rtpConfig);
  auto srReporter = std::make_shared<rtc::RtcpSrReporter>(rtpConfig);
  auto nackResponder = std::make_shared<rtc::RtcpNackResponder>();
  auto pliHandler = std::make_shared<rtc::PliHandler>([this, weak = std::weak_ptr(session)]() {
    if (auto s = weak.lock()) {
      std::lock_guard lock(s->mutex);
      if (!s->closed) {
        logLine(std::format("[WebRTC] Player {} PLI/FIR received -> forcing IDR", s->playerId));
        requestKeyFrame();
      }
    }
  });

  packetizer->addToChain(srReporter);
  packetizer->addToChain(nackResponder);
  packetizer->addToChain(pliHandler);
  track->setMediaHandler(packetizer);

  {
    std::lock_guard lock(session->mutex);
    session->pc = pc;
    session->videoTrack = track;
    session->rtpConfig = rtpConfig;
    session->streamStart = std::chrono::steady_clock::now();
    session->streamStartInit = true;
  }

  setupPeerCallbacks(session);

  if (!session->offerToReceive) {
    rtc::DataChannelInit dcInit{};
    dcInit.negotiated = false;
    auto dc = pc->createDataChannel("datachannel", dcInit);
    {
      std::lock_guard lock(session->mutex);
      session->dc = dc;
    }
    setupDataChannelCallbacks(session);
    pc->setLocalDescription(rtc::Description::Type::Offer);
  } else {
    std::weak_ptr<PeerSession> weakSess = session;
    pc->onDataChannel([this, weakSess](std::shared_ptr<rtc::DataChannel> dc) {
      auto s = weakSess.lock();
      if (!s) {
        return;
      }
      std::shared_ptr<rtc::DataChannel> previous;
      {
        std::lock_guard lock(s->mutex);
        if (s->closed) {
          return;
        }
        previous = s->dc;
      }
      if (previous) {
        previous->resetCallbacks();
        previous->close();
        releaseHudInput(s->playerId);
      }
      {
        std::lock_guard lock(s->mutex);
        s->dc = std::move(dc);
        s->dcWasOpen = false;
        s->consecutiveDcSendFailures = 0;
      }
      setupDataChannelCallbacks(s);
    });
  }
}

void GatewayServer::setupPeerCallbacks(const std::shared_ptr<PeerSession>& session) {
  std::weak_ptr<PeerSession> weakSess = session;
  std::shared_ptr<rtc::PeerConnection> pc;
  std::shared_ptr<rtc::Track> track;
  {
    std::lock_guard lock(session->mutex);
    pc = session->pc;
    track = session->videoTrack;
  }

  pc->onLocalDescription([this, weakSess](rtc::Description desc) {
    auto s = weakSess.lock();
    if (!s || !running_.load(std::memory_order_acquire)) {
      return;
    }
    const std::string sdpStr = std::string(desc);
    {
      std::lock_guard lock(s->mutex);
      s->midToIndex = parseMidMapFromSdp(sdpStr);
    }
    nlohmann::json msg = {
        {"type", desc.typeString()},
        {"sdp", sdpStr},
    };
    sendWsBinaryJson(s, msg);
  });

  pc->onLocalCandidate([this, weakSess](rtc::Candidate cand) {
    auto s = weakSess.lock();
    if (!s || !running_.load(std::memory_order_acquire)) {
      return;
    }
    int mLineIndex = 0;
    const std::string mid = cand.mid();
    {
      std::lock_guard lock(s->mutex);
      if (auto it = s->midToIndex.find(mid); it != s->midToIndex.end()) {
        mLineIndex = it->second;
      }
    }
    sendWsBinaryJson(s, buildOutboundIceCandidate(cand.candidate(), mid, mLineIndex));
  });

  pc->onIceStateChange([this, weakSess](rtc::PeerConnection::IceState state) {
    auto s = weakSess.lock();
    if (!s) {
      return;
    }
    {
      std::lock_guard lock(s->mutex);
      if (s->closed) {
        return;
      }
      if (state == IceState::Disconnected && s->iceState != state) {
        s->disconnectedSince = Clock::now();
      } else if (state == IceState::Connected || state == IceState::Completed) {
        s->disconnectedSince.reset();
      }
      s->iceState = state;
    }
    std::ostringstream oss;
    oss << state;
    logLine(std::format("[WebRTC] Player {} ICE state -> {}", s->playerId, oss.str()));
    if (state == IceState::Connected || state == IceState::Completed) {
      refreshPeerStream();
    } else if (state == IceState::Failed || state == IceState::Closed) {
      cleanupPeer(s->playerId);
    }
  });

  pc->onStateChange([this, weakSess](rtc::PeerConnection::State state) {
    auto s = weakSess.lock();
    if (!s) {
      return;
    }
    std::ostringstream oss;
    oss << state;
    logLine(std::format("[WebRTC] Player {} Peer state -> {}", s->playerId, oss.str()));
    if (state == rtc::PeerConnection::State::Failed ||
        state == rtc::PeerConnection::State::Closed) {
      cleanupPeer(s->playerId);
    }
  });

  if (track) {
    track->onOpen([this, weakSess]() {
      auto s = weakSess.lock();
      if (!s) {
        return;
      }
      logLine(std::format("[WebRTC] Player {} video track open -> forcing IDR", s->playerId));
      requestKeyFrame();
    });
  }
}

void GatewayServer::setupDataChannelCallbacks(const std::shared_ptr<PeerSession>& session) {
  std::weak_ptr<PeerSession> weakSess = session;
  std::shared_ptr<rtc::DataChannel> dc;
  {
    std::lock_guard lock(session->mutex);
    dc = session->dc;
  }
  if (!dc) {
    return;
  }

  auto sendHandshake = [this, weakSess]() {
    auto s = weakSess.lock();
    if (!s || !running_.load(std::memory_order_acquire)) {
      return;
    }
    std::lock_guard arbitrationLock(arbitrationMutex_);
    {
      std::lock_guard lock(s->mutex);
      if (s->closed || s->dcWasOpen) {
        return;
      }
      s->dcWasOpen = true;
      s->lastActivityAt = Clock::now();
      s->consecutiveDcSendFailures = 0;
    }
    logLine(std::format("[DataChannel] Player {} channel open -> sending UE VCam handshake",
                        s->playerId));

    // Exact UE Streamer.cpp handshake sequence
    sendDcBinary(s, buildProtocolMessage(0));
    sendDcBinary(s, buildProtocolMessage(1));

    InitialSettingsConfig initCfg{};
    initCfg.targetBitrateBps = config_.bitrateBps;
    initCfg.fps = config_.fps;
    sendDcBinary(s, buildInitialSettingsMessage(initCfg));

    sendDcBinary(s, buildInputControlOwnership(true));
    sendDcBinary(s, buildQualityControlOwnership(sessionState_.ownsQualityControl(s->playerId)));
    refreshPeerStream();
  };

  dc->onMessage([this, weakSess](rtc::message_variant data) {
    auto s = weakSess.lock();
    if (!s || !running_.load(std::memory_order_acquire)) {
      return;
    }
    if (std::holds_alternative<rtc::binary>(data)) {
      const auto& bin = std::get<rtc::binary>(data);
      const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(bin.data()),
                                           bin.size());
      handleDataChannelBinary(s, bytes);
    }
  });

  dc->onClosed([this, weakSess]() {
    auto s = weakSess.lock();
    if (!s) {
      return;
    }
    logLine(std::format("[DataChannel] Player {} channel closed", s->playerId));
    releaseHudInput(s->playerId);
  });

  dc->onOpen(sendHandshake);
  if (dc->isOpen()) {
    sendHandshake();
  }
}

void GatewayServer::handleDataChannelBinary(const std::shared_ptr<PeerSession>& session,
                                            std::span<const uint8_t> bytes) {
  std::lock_guard arbitrationLock(arbitrationMutex_);
  {
    std::lock_guard lock(session->mutex);
    if (session->closed) {
      return;
    }
    session->lastActivityAt = Clock::now();
  }
  if (bytes.empty()) {
    return;
  }

  const uint8_t id = bytes[0];

  if (id == msg_id::kArKitTransform) {
    sessionState_.recordArKitEvent();
    const auto pkt = parseArKitTransform(bytes);
    if (!pkt.has_value()) {
      return;
    }

    const auto result = sessionState_.onImplicitArKitTransformWithPolicy(session->playerId);
    if (!result.hasControl) {
      return;
    }
    if (result.claimed) {
      applyQualityNotifications(result.qualityNotifications);
      broadcastSessionSummary();
    }

    const MobuCameraPose mobu = convertUePoseToMobu(pkt->matrix);
    IpcPosePacket ipcPose;
    ipcPose.flags = kHasControl;
    ipcPose.timestampSec = pkt->timestampSec;
    for (size_t row = 0; row < 4; ++row) {
      std::ranges::copy(pkt->matrix.m[row], ipcPose.ueMatrixRowMajor.begin() + row * 4);
    }
    ipcPose.mobuOpticalColMajor = mobu.opticalColMajor;
    {
      std::lock_guard lock(hudMutex_);
      if (session->closed) {
        return;
      }
      if (hudRenderer_) {
        hudBridge_.applyPose(ipcPose, mobu);
        ++hudPoseCount_;
        lastHudPose_ = std::chrono::steady_clock::now();
      }
      ipcPose.seq = ++poseSeq_;
      poseSender_.send(ipcPose);
    }

    const double nowSec = std::chrono::duration<double>(
                              std::chrono::steady_clock::now().time_since_epoch())
                              .count();
    std::optional<std::string> logText;
    {
      std::lock_guard lock(telemetryMutex_);
      ++arkitFramesSinceLog_;
      if (nowSec - lastArKitLogSec_ >= 0.5) {
        const double hz =
            (lastArKitLogSec_ > 0.0)
                ? (static_cast<double>(arkitFramesSinceLog_) / (nowSec - lastArKitLogSec_))
                : 0.0;
        lastArKitLogSec_ = nowSec;
        arkitFramesSinceLog_ = 0;
        logText = std::format(
            "[ARKit P{}] {:.1f}Hz ts={:.3f}s | UE=({:.1f},{:.1f},{:.1f})cm | "
            "Mobu=({:.1f},{:.1f},{:.1f})cm Rot=({:.1f},{:.1f},{:.1f})deg",
            session->playerId, hz, pkt->timestampSec, pkt->matrix.m[3][0], pkt->matrix.m[3][1],
            pkt->matrix.m[3][2], mobu.positionCm[0], mobu.positionCm[1], mobu.positionCm[2],
            mobu.eulerDegXYZ[0], mobu.eulerDegXYZ[1], mobu.eulerDegXYZ[2]);
      }
    }
    if (logText.has_value()) {
      logLine(*logText);
    }
    return;
  }

  if (id == msg_id::kCommandIn) {
    const auto jsonStr = parseCommandMessage(bytes);
    if (!jsonStr.has_value()) {
      return;
    }
    nlohmann::json cmd;
    try {
      cmd = nlohmann::json::parse(*jsonStr);
    } catch (...) {
      logLine(std::format("[Command] Player {} non-JSON command: {}", session->playerId, *jsonStr));
      return;
    }

    if (const auto res = extractResolutionCommand(cmd); res.has_value()) {
      if (sessionState_.ownsQualityControl(session->playerId)) {
        logLine(std::format("[Command] Player {} requested resize {}x{}", session->playerId, res->width, res->height));
        requestResolutionChange(static_cast<uint32_t>(res->width), static_cast<uint32_t>(res->height));
      } else {
        logLine(std::format("[Command] Player {} resize ignored (no quality ownership)", session->playerId));
      }
    }

    if (const auto ctrl = extractTransformControlRequest(cmd); ctrl.has_value()) {
      const auto result = sessionState_.requestTransformControlWithPolicy(session->playerId, ctrl->force);
      for (const auto& note : result.transformNotifications) {
        if (!note.hasControl) {
          releaseHudInput(note.playerId);
        }
        if (auto target = findPeer(note.playerId)) {
          sendDcBinary(target, buildGrantTransformControlCommand(note.hasControl));
          logLine(std::format("[Control] Player {} -> VCamGrantTransformControl({})",
                              note.playerId, note.hasControl));
        }
      }
      applyQualityNotifications(result.qualityNotifications);
      broadcastSessionSummary();
    }
    return;
  }

  if (id == msg_id::kTouchStart || id == msg_id::kTouchEnd || id == msg_id::kTouchMove) {
    if (!sessionState_.canControlTouch(session->playerId)) {
      return;
    }
    const auto touch = parseTouchMessage(bytes);
    if (!touch.has_value()) {
      return;
    }
    {
      std::lock_guard lock(hudMutex_);
      if (session->closed) {
        return;
      }
      if (hudRenderer_) {
        touchOwner_ = session->playerId;
        hudRenderer_->sendTouch(*touch);
      }
    }
    if (id != msg_id::kTouchMove) {
      for (const auto& pt : touch->points) {
        logLine(std::format("[Touch] Player {} {} finger={} pos=({:.3f},{:.3f}) force={:.2f} "
                            "valid={}",
                            session->playerId,
                            (id == msg_id::kTouchStart) ? "START" : "END",
                            pt.fingerId, pt.normX, pt.normY, pt.normForce, pt.valid));
      }
    }
    return;
  }

  if (id == msg_id::kIFrameRequest) {
    logLine(std::format("[DataChannel] Player {} requested IFrame (ID 0)", session->playerId));
    requestKeyFrame();
    return;
  }

  if (id == msg_id::kRequestInitialSettings) {
    InitialSettingsConfig initCfg{};
    initCfg.targetBitrateBps = config_.bitrateBps;
    initCfg.fps = config_.fps;
    sendDcBinary(session, buildInitialSettingsMessage(initCfg));
    return;
  }

  if (id == msg_id::kRequestQualityControl) {
    // Report the policy's current owner. Repeated UE requests never transfer it.
    const bool owns = sessionState_.ownsQualityControl(session->playerId);
    sendDcBinary(session, buildQualityControlOwnership(owns));
    return;
  }

  if (id == msg_id::kLatencyTestIn) {
    const double nowMs = std::chrono::duration<double, std::milli>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count();
    sendDcBinary(session, buildLatencyTestReply(nowMs, nowMs));
    return;
  }

  if (id == msg_id::kVCamStringPromptResponse) {
    if (const auto resp = parseStringPromptResponse(bytes); resp.has_value()) {
      std::lock_guard lock(hudMutex_);
      auto owner = promptOwners_.find(resp->requestId);
      if (hudRenderer_ && owner != promptOwners_.end() && owner->second == session->playerId) {
        promptOwners_.erase(owner);
        const nlohmann::json result{{"type","stringPromptResult"},{"requestId",resp->requestId},
                                    {"cancelled",resp->cancelled},{"text",resp->text}};
        hudRenderer_->postHostMessageJson(result.dump());
      }
      logLine(std::format("[Prompt] Player {} id={} cancelled={} text='{}'", session->playerId,
                          resp->requestId, resp->cancelled, resp->text));
    }
    return;
  }
}

void GatewayServer::cleanupPeer(uint64_t playerId, CleanupReason reason) {
  std::lock_guard arbitrationLock(arbitrationMutex_);
  const auto sess = findPeer(playerId);
  if (!sess) {
    return;
  }
  {
    std::lock_guard peerLock(sess->mutex);
    if (reason == CleanupReason::Watchdog && !sess->expired(config_, Clock::now())) {
      return;
    }
    if (reason == CleanupReason::StaleSibling) {
      const auto wsState = sess->ws->readyState();
      const bool stale = sess->iceState == IceState::Disconnected ||
                         wsState == rtc::WebSocket::State::Closing || wsState == rtc::WebSocket::State::Closed ||
                         (sess->dcWasOpen && (!sess->dc || !sess->dc->isOpen()));
      if (!stale) {
        return;
      }
    }
  }
  const auto effects = sessionState_.onPlayerDisconnected(playerId);
  releaseHudInput(playerId);
  if (effects.promotedTransformHolder.has_value()) {
    if (auto target = findPeer(effects.promotedTransformHolder->playerId)) {
      sendDcBinary(target, buildGrantTransformControlCommand(true));
      logLine(std::format("[Control] Promoted queued player {} -> VCamGrantTransformControl(true)",
                          effects.promotedTransformHolder->playerId));
    }
  }
  // Unsubscribe can leave the data channel open. Deliver the final quality
  // revocation before retiring that channel and releasing the arbitration lock.
  applyQualityNotifications(effects.qualityUpdates);
  {
    std::lock_guard lock(sessionsMutex_);
    std::lock_guard peerLock(sess->mutex);
    sess->closed = true;
    sess->subscribed = false;
    retiredPeers_.push_back(sess);
    sessions_.erase(playerId);
  }
  broadcastSessionSummary();
}

std::shared_ptr<GatewayServer::PeerSession> GatewayServer::findPeer(uint64_t playerId) {
  std::lock_guard lock(sessionsMutex_);
  const auto it = sessions_.find(playerId);
  return it == sessions_.end() ? nullptr : it->second;
}

void GatewayServer::applyQualityNotifications(const std::vector<QualityControlNotification>& notifications) {
  for (const auto& note : notifications) {
    if (auto peer = findPeer(note.playerId)) {
      if (sendDcBinary(peer, buildQualityControlOwnership(note.hasQuality))) {
        logLine(std::format("[Quality] Player {} -> QualityControlOwnership({})", note.playerId, note.hasQuality));
      }
    }
  }
}

void GatewayServer::broadcastSessionSummary(bool force) {
  const auto summary = sessionState_.summary();
  if (!force && summary == lastSessionSummary_) {
    return;
  }
  // Before the first pose or explicit claim, the primary peer can have active
  // touches and outstanding prompts even though there is no transform holder.
  if (lastSessionSummary_ && !lastSessionSummary_->operatorId && lastSessionSummary_->qualityOwnerId &&
      !sessionState_.canControlTouch(*lastSessionSummary_->qualityOwnerId)) {
    releaseHudInput(*lastSessionSummary_->qualityOwnerId);
  }
  lastSessionSummary_ = summary;
  logLine(std::format("[Session] Clients={} Viewers={} Operator={}", summary.connectedClients,
                      summary.viewerCount, summary.operatorId.has_value()));
  {
    std::lock_guard lock(hudMutex_);
    hudBridge_.setSessionSummary(summary);
    flushHudPatchLocked();
  }
  controlServer_.sendJson(makeIpcJson(ipc::GatewayStatus{summary.connectedClients, summary.viewerCount,
      summary.queuedCount, summary.operatorId.has_value(), std::string(toString(summary.controlPolicy))}));
}

void GatewayServer::closeRetiredPeers() {
  std::vector<std::shared_ptr<PeerSession>> retired;
  {
    std::lock_guard lock(sessionsMutex_);
    retired.swap(retiredPeers_);
  }
  // Detach and drain callbacks off their RTC threads and outside application locks.
  for (const auto& session : retired) {
    session->ws->resetCallbacks();
    session->closeSubscription();
    session->ws->close();
  }
}

void GatewayServer::requestKeyFrame() noexcept {
  forceKeyFrame_.store(true, std::memory_order_release);
}

void GatewayServer::refreshPeerStream() {
  requestKeyFrame();
  controlServer_.sendJson(makeIpcJson(ipc::RequestState{}));
}

void GatewayServer::requestResolutionChange(uint32_t width, uint32_t height) {
  std::lock_guard lock(resizeMutex_);
  pendingResize_ = ResolutionCommand{
      static_cast<int>(clampEvenDimension(width)),
      static_cast<int>(clampEvenDimension(height)),
  };
  lastResolution_ = ipc::SetResolution{clampEvenDimension(width), clampEvenDimension(height)};
  controlServer_.sendJson(makeIpcJson(*lastResolution_));
}

void GatewayServer::videoPumpLoop() {
  using clock = std::chrono::steady_clock;
  const auto startTime = clock::now();
  const uint32_t fps = std::max(1u, config_.fps);
  const auto frameInterval = std::chrono::microseconds(1'000'000 / fps);
  auto nextFrameTime = clock::now();
  SharedFrameReader reader(config_.frameShm);
  std::string_view lastSource;
  uint32_t lastGeneration = 0;
  bool dxgiUnavailable = false;
  bool encoderReady = true;
  auto nextControlTick = startTime;
  auto nextHudPatch = startTime;
  auto rateStart = startTime;
  uint32_t deliveredFrames = 0;
  double streamFps = 0, poseHz = 0;

  while (running_.load(std::memory_order_acquire)) {
    const auto tick = clock::now();
    if (tick >= nextControlTick) {
      constexpr auto interval = std::chrono::microseconds(1'000'000 / 60);
      nextControlTick += interval;
      if (nextControlTick <= tick) {
        nextControlTick = tick + interval;
      }
      std::lock_guard lock(hudMutex_);
      if (hudRenderer_) {
        if (hudBridge_.hasActiveJoystick() && tick - lastHudPose_ > std::chrono::milliseconds(20)) {
          sendJoystickPoseLocked();
        }
        if (tick >= nextHudPatch) {
          const double seconds = std::chrono::duration<double>(tick - rateStart).count();
          if (seconds >= 0.5) {
            streamFps = deliveredFrames / seconds;
            poseHz = hudPoseCount_ / seconds;
            deliveredFrames = hudPoseCount_ = 0;
            rateStart = tick;
          }
          const bool tracking = tick - lastHudPose_ < std::chrono::seconds(1);
          hudBridge_.updateRates(streamFps, tracking ? poseHz : 0, tracking);
          flushHudPatchLocked();
          nextHudPatch = tick + std::chrono::milliseconds(33);
        }
      }
    }
    if (tick < nextFrameTime) {
      std::this_thread::sleep_until(std::min(nextControlTick, nextFrameTime));
      continue;
    }
    std::optional<ResolutionCommand> resizeReq;
    {
      std::lock_guard lock(resizeMutex_);
      if (pendingResize_.has_value()) {
        resizeReq = pendingResize_;
        pendingResize_.reset();
      }
    }

    if (resizeReq.has_value()) {
      const uint32_t w = static_cast<uint32_t>(resizeReq->width);
      const uint32_t h = static_cast<uint32_t>(resizeReq->height);
      if (w != patternSource_.width() || h != patternSource_.height()) {
        if (!patternSource_.resize(w, h)) {
          logLine(std::format("[Video] Failed to resize pattern to {}x{}", w, h));
        }
      }
    }

    const BgraFrame* live = nullptr;
    if (config_.source != VideoSource::Pattern) {
      const auto status = reader.poll(patternSource_.device(), patternSource_.context());
      if (status == FrameStatus::Fresh || status == FrameStatus::Unchanged) {
        live = &reader.frame();
      }
      if (status == FrameStatus::DxgiUnavailable && !dxgiUnavailable) {
        logLine("[IPC] Cannot open or copy Mobu DXGI frame on this adapter. Publish a BGRA SHM ring.");
      }
      dxgiUnavailable = status == FrameStatus::DxgiUnavailable;
    }
    std::string_view source = "Pattern";
    if (live) {
      source = reader.transport() == FrameTransport::DxgiSharedHandle ? "Mobu DXGI" : "Mobu SHM";
    } else if (config_.source == VideoSource::Mobu) {
      source = "Waiting for Mobu";
    }
    if (source != lastSource || (live && reader.generation() != lastGeneration)) {
      logLine(std::format("[Video] Source: {}", source));
      lastSource = source;
      lastGeneration = reader.generation();
      requestKeyFrame();
    }
    const uint32_t width = live ? clampEvenDimension(live->width) : patternSource_.width();
    const uint32_t height = live ? clampEvenDimension(live->height) : patternSource_.height();
    if (hudRenderer_) {
      std::lock_guard lock(hudMutex_);
      if (width != hudWidth_ || height != hudHeight_) {
        hudWidth_ = width;
        hudHeight_ = height;
        hudRenderer_->resize(width,height);
        hudRenderer_->postHostMessageJson(HudBridge::viewport(width,height).dump());
      }
    }
    if (!encoderReady || encoder_.width() != width || encoder_.height() != height) {
      const bool wasReady = encoderReady;
      encoderReady = encoder_.reconfigure(width, height, config_.fps, config_.bitrateBps);
      if (encoderReady) {
        requestKeyFrame();
        logLine(std::format("[Video] Reconfigured stream to {}x{}@{}fps", width, height, config_.fps));
      } else if (wasReady) {
        logLine(std::format("[Video] Failed to configure {}x{}: {}", width, height, encoder_.lastError()));
      }
    }

    std::vector<std::shared_ptr<PeerSession>> activePeers;
    {
      std::lock_guard lock(sessionsMutex_);
      for (const auto& [id, sess] : sessions_) {
        if (sess->subscribed) {
          activePeers.push_back(sess);
        }
      }
    }

    if (!activePeers.empty() && encoderReady && (live || config_.source != VideoSource::Mobu)) {
      const auto now = clock::now();
      const int64_t elapsedUs =
          std::chrono::duration_cast<std::chrono::microseconds>(now - startTime).count();
      const int64_t ptsHns = elapsedUs * 10;
      const bool forceIdr = forceKeyFrame_.exchange(false, std::memory_order_acq_rel);

      BgraFrame frame = live ? *live : patternSource_.nextFrame();
      if (hudRenderer_) {
        const auto hud = hudRenderer_->latestFrame();
        if (hud.gpuTexture) {
          if (auto composed = compositor_.composite(frame, hud.gpuTexture.Get(), width, height)) {
            frame = std::move(*composed);
          }
        }
      }
      const auto au = encoder_.encodeFrame(frame, ptsHns, forceIdr);
      if (au.has_value() && !au->annexBData.empty()) {
        bool delivered = false;
        for (const auto& sess : activePeers) {
          std::shared_ptr<rtc::Track> track;
          std::shared_ptr<rtc::RtpPacketizationConfig> rtpCfg;
          std::chrono::steady_clock::time_point peerStart;
          {
            std::lock_guard lock(sess->mutex);
            if (!sess->closed && sess->videoTrack && sess->videoTrack->isOpen()) {
              track = sess->videoTrack;
              rtpCfg = sess->rtpConfig;
              peerStart = sess->streamStart;
            }
          }
          if (track && rtpCfg) {
            const double sec = std::chrono::duration<double>(now - peerStart).count();
            rtpCfg->timestamp = rtpCfg->startTimestamp + rtpCfg->secondsToTimestamp(sec);
            try {
              track->send(reinterpret_cast<const rtc::byte*>(au->annexBData.data()),
                          au->annexBData.size());
              delivered = true;
            } catch (...) {
            }
          }
        }
        if (delivered) {
          ++deliveredFrames;
        }
      }
    }

    nextFrameTime += frameInterval;
    const auto now = clock::now();
    if (nextFrameTime > now) {
      std::this_thread::sleep_until(std::min(nextControlTick, nextFrameTime));
    } else if (now - nextFrameTime > frameInterval * 4) {
      nextFrameTime = now;
    }
  }
}

void GatewayServer::oneHzTimerLoop() {
  using clock = std::chrono::steady_clock;
  using namespace std::chrono_literals;
  auto nextSweep = clock::now() + 500ms;
  auto nextResponse = nextSweep + 500ms;

  while (running_.load(std::memory_order_acquire)) {
    std::this_thread::sleep_until(nextSweep);
    if (!running_.load(std::memory_order_acquire)) {
      break;
    }
    const auto now = clock::now();
    nextSweep += 500ms;
    if (nextSweep <= now) {
      nextSweep = now + 500ms;
    }

    std::vector<std::shared_ptr<PeerSession>> targets;
    {
      std::lock_guard lock(sessionsMutex_);
      for (const auto& [id, sess] : sessions_) {
        targets.push_back(sess);
      }
    }
    if (now >= nextResponse) {
      const auto packet = buildResponseArkCountMessage(sessionState_.takeArKitEventCountAndReset());
      for (const auto& sess : targets) {
        sendDcBinary(sess, packet);
      }
      nextResponse += 1s;
      if (nextResponse <= now) {
        nextResponse = now + 1s;
      }
    }
    for (const auto& sess : targets) {
      cleanupPeer(sess->playerId, CleanupReason::Watchdog);
    }
    closeRetiredPeers();
  }
}

} // namespace vcam
