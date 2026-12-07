#include "vcam/camera_modifiers.hpp"
#include "VCamLensRecorder.h"
#include "VCamPoseControls.h"
#include "vcam/ipc_protocol.hpp"
#include "vcam/shared_frame_ipc.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <iostream>
#include <mutex>
#include <numbers>
#include <source_location>
#include <stdexcept>
#include <thread>

namespace {
using namespace vcam;
using namespace std::chrono_literals;
using Microsoft::WRL::ComPtr;
constexpr double dt = 1.0 / 60;

void require(bool ok, std::string_view what, std::source_location loc = std::source_location::current()) {
  if (!ok) {
    throw std::runtime_error(std::format("line {}: {}", loc.line(), what));
  }
}

template<class F> void eventually(F condition, std::string_view what) {
  const auto until = std::chrono::steady_clock::now() + 4s;
  while (!condition()) {
    require(std::chrono::steady_clock::now() < until, what);
    std::this_thread::sleep_for(5ms);
  }
}

template<class T> bool closeEnough(const T& a, const T& b, double tolerance = 1e-5) {
  return std::ranges::equal(a, b, [=](double x, double y) { return std::abs(x - y) < tolerance; });
}

IpcPosePacket samplePose() {
  IpcPosePacket p;
  p.flags = kHasControl | kHold | kKillRoll | kZeroOutPulse | kLocalFlight;
  p.seq = 0x8877665544332211ull;
  p.timestampSec = 1.25;
  for (size_t i = 0; i < 16; ++i) {
    p.ueMatrixRowMajor[i] = static_cast<float>(i) + 0.5f;
    p.mobuOpticalColMajor[i] = -p.ueMatrixRowMajor[i];
  }
  p.axisScale = {2, -1, 0};
  p.posCutoff = 1.5f;
  p.rotCutoff = 2.25f;
  p.joystickMove = {0, 1, 0.75f};
  p.joystickLook = {-1, 0.5f};
  return p;
}

void packetCodec() {
  auto bytes = serializePosePacket(samplePose());
  require(bytes.size() == 192 && std::memcmp(bytes.data(), "VCMP\1\0\37\0", 8) == 0,
          "v1 wire header");
  require(bytes[8] == 0x11 && bytes[15] == 0x88 && bytes[23] == 0x3f &&
          bytes[27] == 0x3f && bytes[91] == 0xbf && bytes[191] == 0x3f, "fixed LE offsets");
  const auto decoded = deserializePosePacket(bytes);
  require(decoded && serializePosePacket(*decoded) == bytes, "complete packet round trip");
  require(!deserializePosePacket(std::span(bytes).first(191)), "reject truncated packet");
  std::array<uint8_t, 193> extra{};
  std::ranges::copy(bytes, extra.begin());
  require(!deserializePosePacket(extra), "reject trailing byte");
  for (size_t field : {0, 4, 7}) {
    auto corrupt = bytes;
    corrupt[field] ^= 0xff;
    require(!deserializePosePacket(corrupt), "reject invalid magic/version/flags");
  }
  auto invalid = samplePose();
  invalid.mobuOpticalColMajor[4] = std::numeric_limits<float>::quiet_NaN();
  require(!deserializePosePacket(serializePosePacket(invalid)), "reject nonfinite pose");
}

void jsonCodec() {
  ipc::MobuState state;
  state.connected = state.hold = state.killRoll = state.localFlight = state.isLooping = true;
  state.focusDistance = 475;
  state.aperture = 4.5;
  state.positionCm = {4, 7, -2};
  state.panDeg = 34;
  state.tiltDeg = 12;
  state.rollDeg = -4;
  state.axisScale = {2, 3, 4};
  state.posCutoff = 1.25;
  state.rotCutoff = 2.5;
  state.moveSpeed = 4;
  state.lookSpeed = 0.5;
  state.takes = {{"Pickup", -10, 380}};
  state.bookmarks = {{"bm-12", 12, "Close", 75, 36, 24, 425, 4, {1, 2, 3}, {0, 1, 0, 0}, {180, 0, 0}}};
  state.activeBookmarkId = "bm-12";
  require(makeIpcJson(state).get<ipc::MobuState>() == state, "complete telemetry JSON round trip");
  const auto legacy = nlohmann::json{{"type", "mobuState"}, {"connected", true},
                                     {"takeName", "Legacy"}, {"stopFrame", 48}}.get<ipc::MobuState>();
  ipc::MobuState expected;
  expected.connected = true;
  expected.takeName = "Legacy";
  expected.stopFrame = 48;
  expected.takes.push_back({"Legacy", 0, 48});
  require(legacy == expected, "partial v1 state receives defaults and its current take");
  auto check = []<class T>(const T& value) {
    const auto json = makeIpcJson(value);
    require(json.at("type") == T::type && makeIpcJson(json.template get<T>()) == json, "command JSON round trip");
  };
  check(ipc::Heartbeat{42});
  check(ipc::SetJoystickConfig{true, 2.f, 0.75f});
  check(ipc::TakeAction{"create", "Take B"});
  check(ipc::BookmarkAction{"step", "bm-2", "Wide", -1});
}

void filters() {
  OneEuroFilter3D pos;
  pos.filter({}, dt);
  const PositionCm target{100, -50, 25};
  auto step = pos.filter(target, dt);
  require(step[0] > 0 && step[0] < 100 && step[1] < 0 && step[1] > -50, "smooth position step");
  OneEuroFilter3D adaptive;
  adaptive.setParams(1, 1);
  adaptive.filter({}, dt);
  require(adaptive.filter(target, dt)[0] > step[0], "beta increases position response");
  for (int i = 0; i < 240; ++i) {
    step = pos.filter(target, dt);
  }
  require(closeEnough(step, target), "position converges");
  pos.setParams(0, 10);
  require(pos.filter({}, dt) == PositionCm{}, "position pass-through");
  pos.setParams(0.1, 0);
  pos.reset();
  require(pos.filter(target, dt) == target, "position reset");

  const double s = std::sqrt(0.5);
  const Quaternion yaw{0, s, 0, s};
  OneEuroQuatFilter rot;
  rot.filter(kIdentityQuat, dt);
  auto q = rot.filter(yaw, dt);
  require(q[1] > 0 && q[1] < s && std::abs(std::hypot(q[1], q[3]) - 1) < 1e-12, "unit SLERP step");
  for (int i = 0; i < 180; ++i) {
    q = rot.filter(yaw, dt);
  }
  require(closeEnough(q, yaw), "rotation converges");
  require(closeEnough(rot.filter({0, -s, 0, -s}, dt), q), "antipodal continuity");
  rot.setParams(0, 2);
  require(closeEnough(rot.filter(kIdentityQuat, dt), kIdentityQuat), "rotation pass-through");
  rot.reset();
  rot.setParams(1, 0);
  const double half = 179 * std::numbers::pi / 360;
  rot.filter({0, std::sin(half), 0, std::cos(half)}, dt);
  q = rot.filter({0, -std::sin(half), 0, std::cos(half)}, dt);
  require(q[1] > 0.999 && q[3] < std::cos(half), "short arc through 180 degrees");
}

void modifiers() {
  CameraModifierChain chain;
  const double s = std::sqrt(0.5);
  const Quaternion yaw{0, s, 0, s};
  const PositionCm origin{12, 3, -40};
  require(closeEnough(chain.apply(origin, yaw, dt).positionCm, origin), "absolute pose before zero");
  chain.triggerZeroOut();
  auto pose = chain.apply(origin, yaw, dt);
  require(closeEnough(pose.positionCm, PositionCm{}) && closeEnough(pose.orientation, kIdentityQuat), "zero heading and position");
  chain.params.axisScale = {2, 0.5, -1};
  pose = chain.apply({13, 5, -43}, yaw, dt);
  require(closeEnough(pose.positionCm, PositionCm{6, 1, -1}), "scale stage-relative axes");
  require(closeEnough(pose.opticalColMajor, std::array<float,16>{1,0,0,0, 0,1,0,0, 0,0,1,0, 6,1,-1,1}),
          "optical matrix columns and translation");
  const Quaternion roll{0, 0, s, s};
  chain.params.posMinCutoff = chain.params.rotMinCutoff = 0.5;
  const auto frozen = chain.apply({15, 4, -45}, roll, dt);
  chain.setHold(true);
  for (int i = 0; i < 5; ++i) {
    pose = chain.apply({55, 3, 42}, yaw, dt);
    require(pose.opticalColMajor == frozen.opticalColMajor, "clutch freezes filtered output");
  }
  chain.setHold(false);
  pose = chain.apply({90, 22, 42}, kIdentityQuat, dt);
  require(closeEnough(pose.opticalColMajor, frozen.opticalColMajor), "jump-free release with filter lag");
  pose = chain.apply({91, 23, 44}, roll, dt);
  require(!closeEnough(pose.positionCm, frozen.positionCm) && !closeEnough(pose.orientation, frozen.orientation), "clutch resumes");

  CameraModifierChain horizon;
  // yaw(45) * pitch(30) * roll(60) in optical camera space.
  const Quaternion tilted{0.39190384, 0.20056212, 0.36042341, 0.82236317};
  const auto before = horizon.apply({}, tilted, dt);
  horizon.params.killRoll = true;
  const auto after = horizon.apply({}, tilted, dt);
  for (size_t i = 8; i < 11; ++i) {
    require(std::abs(before.opticalColMajor[i] - after.opticalColMajor[i]) < 1e-5, "kill roll preserves forward");
  }
  require(std::abs(after.opticalColMajor[1]) < 1e-6 && after.opticalColMajor[5] > 0 &&
          std::abs(before.opticalColMajor[1]) > 0.1, "kill roll levels against world +Y");
}

void joystickAndRecall() {
  CameraModifierChain planar;
  const double half = std::sqrt(0.5);
  const Quaternion turnLeft{0, half, 0, half};
  const PositionCm raw{100, 50, 10};
  planar.apply(raw, turnLeft, dt);
  planar.params.joystickMove = {0.25f, 0.5f, 1};
  auto pose = planar.stepWithoutPose(1);
  require(closeEnough(pose.positionCm, PositionCm{-50, 125, -27.5}), "planar strafe, crane and forward at yaw 90");
  planar.params.joystickMove = {};
  require(closeEnough(planar.apply(raw, turnLeft, dt).positionCm, pose.positionCm), "stick release preserves position");
  planar.params.joystickLook = {1, 0};
  planar.params.lookSpeed = 2;
  pose = planar.stepWithoutPose(1);
  require(closeEnough(pose.orientation, kIdentityQuat) && closeEnough(pose.positionCm, PositionCm{-50, 125, -27.5}),
          "pan right at double speed cancels positive yaw in place");
  planar.params.joystickLook = {0, 1};
  planar.params.lookSpeed = 1;
  pose = planar.stepWithoutPose(1);
  require(std::abs(pose.opticalColMajor[9] + half) < 1e-5, "positive tilt raises the optical forward axis");
  planar.params.joystickLook = {};
  planar.params.joystickMove = {0, 0, 1};
  const auto flat = planar.stepWithoutPose(1);
  require(closeEnough(flat.positionCm, PositionCm{-50, 125, -177.5}), "planar dolly ignores tilt");
  planar.params.localFlight = true;
  planar.params.moveSpeed = 2;
  const auto flight = planar.stepWithoutPose(1);
  require(closeEnough(flight.positionCm, PositionCm{-50, 125 + 300 * half, -177.5 - 300 * half}),
          "pitched local dolly gains altitude at double speed");
  planar.setHold(true);
  require(planar.stepWithoutPose(1).opticalColMajor == flight.opticalColMajor, "held camera ignores sticks");

  CameraModifierChain horizon;
  horizon.apply({}, {0, 0, half, half}, dt);
  horizon.params.killRoll = true;
  horizon.params.joystickLook = {1, 0.25f};
  require(std::abs(horizon.stepWithoutPose(0.1).opticalColMajor[1]) < 1e-6, "kill roll levels joystick look");

  CameraModifierChain recalled;
  recalled.params.posMinCutoff = recalled.params.rotMinCutoff = 1;
  recalled.apply(raw, kIdentityQuat, dt);
  const PositionCm target{520, 40, 33};
  recalled.teleportTo(target, turnLeft);
  pose = recalled.stepWithoutPose(0);
  require(closeEnough(pose.positionCm, target) && closeEnough(pose.orientation, turnLeft),
          "bookmark snaps before any tracking sample");
  const PositionCm nextRaw{-20, -350, 500};
  pose = recalled.apply(nextRaw, kIdentityQuat, dt);
  require(closeEnough(pose.positionCm, target) && closeEnough(pose.orientation, turnLeft),
          "first raw sample re-anchors at recalled pose");
  recalled.params.posMinCutoff = 0;
  pose = recalled.apply({-20, -350, 501}, kIdentityQuat, dt);
  require(closeEnough(pose.positionCm, PositionCm{521, 40, 33}), "tracking continues in recalled coordinates");
}

void deviceModifierAuthority() {
  CameraModifierChain chain;
  CameraModifierParams artist;
  artist.axisScale = {2, 1, 1};
  IpcPosePacket stale;
  stale.axisScale = {2, 1, 1};
  stale.posCutoff = 1;
  stale.rotCutoff = 2;
  stale.flags = kHasControl | kHold | kKillRoll;
  chain.apply({}, kIdentityQuat, dt);
  applyDeviceControls(chain, artist, false, stale, true);
  const auto pose = chain.apply({1, 0, 0}, kIdentityQuat, dt);
  require(pose.positionCm[0] == 2 && !chain.params.killRoll &&
              chain.params.posMinCutoff == 0 && chain.params.rotMinCutoff == 0,
          "TCP artist settings win over stale UDP hold, roll, cutoffs and scale");
  applyDeviceControls(chain, artist, false, stale, false);
  require(chain.params.axisScale[0] == 4 && chain.params.killRoll &&
              chain.params.posMinCutoff == 1 && chain.params.rotMinCutoff == 2 &&
              chain.apply({100, 0, 0}, kIdentityQuat, dt).positionCm == pose.positionCm,
          "Legacy UDP modifiers combine with device properties");
}

void udp() {
  UdpPoseReceiver receiver;
  UdpPoseSender sender;
  require(receiver.open(0) && sender.open(receiver.port()), "open loopback UDP endpoints");
  require(!receiver.tryReceive(), "empty UDP receive is nonblocking");
  const auto pose = samplePose();
  require(sender.send(pose), "send UDP");
  std::optional<IpcPosePacket> received;
  eventually([&] { received = receiver.tryReceive(); return received.has_value(); }, "receive UDP");
  require(serializePosePacket(*received) == serializePosePacket(pose), "UDP payload");
}

struct Inbox {
  std::mutex mutex;
  std::vector<nlohmann::json> messages;
  std::atomic<int> connects{}, disconnects{};
  JsonCallbacks callbacks() {
    return {
      [this](const nlohmann::json& j) {
        std::lock_guard lock(mutex);
        messages.push_back(j);
      },
      [this](bool up) {
        if (up) {
          ++connects;
        } else {
          ++disconnects;
        }
      }
    };
  }
  bool has(const nlohmann::json& message) {
    std::lock_guard lock(mutex);
    return std::ranges::find(messages, message) != messages.end();
  }
};

void tcp() {
  Inbox gateway, dcc;
  TcpJsonServer server;
  TcpJsonClient client;
  require(server.start(0, gateway.callbacks()), "listen on ephemeral TCP port");
  const auto port = server.port();
  require(!server.sendJson(makeIpcJson(ipc::RequestState{})), "no stale queue without a client");
  require(client.start(port, dcc.callbacks()), "start reconnecting client");
  eventually([&] { return gateway.connects == 1 && dcc.connects == 1; }, "initial connection");
  MobuStatePublisher publisher;
  ipc::MobuState telemetry;
  int samples = 0;
  auto poll = [&](int ms, bool dirty = false) {
    return publisher.poll(client, MobuStatePublisher::Clock::time_point{} + std::chrono::milliseconds(ms), dirty, [&] {
      ++samples;
      return telemetry;
    });
  };
  require(poll(0), "initial telemetry");
  telemetry.positionCm[1] = 25;
  require(!poll(49) && samples == 1 && poll(50), "changed telemetry sampled and sent at 50 ms");
  telemetry.hold = true;
  require(poll(51, true), "dirty device edit bypasses throttle");
  require(!poll(101) && !poll(1001) && poll(1051), "unchanged state only heartbeats after one second");
  telemetry.isPlaying = true;
  require(poll(1101) && !poll(1150) && poll(1151), "playback reports at 20 Hz");
  telemetry.isPlaying = false;
  telemetry.isRecording = true;
  require(poll(1201) && poll(1251), "recording reports at 20 Hz");
  eventually([&] { return gateway.has(makeIpcJson(telemetry)); }, "receive throttled telemetry over TCP");
  ipc::MobuState state;
  state.cameraName = "Cámara\nB";
  state.takeName = std::string(12000, 'T');
  state.bookmarks.resize(320);
  const auto report = makeIpcJson(state);
  require(report.dump().size() > 64 * 1024, "scene bookmark snapshot spans the old message limit");
  require(client.sendJson(report), "send multi-buffer mobuState");
  const auto resolution = makeIpcJson(ipc::SetResolution{1920, 1080});
  const auto lens = makeIpcJson(ipc::SetCameraParams{35, 36, 24, 300, 2.8});
  const auto mods = makeIpcJson(ipc::SetModifiers{{2, 1, 1}, 1, 2, true, false, true});
  const auto play = makeIpcJson(ipc::Transport{"play", 42, "A"});
  require(server.sendJson(resolution) && server.sendJson(lens) && server.sendJson(mods) && server.sendJson(play),
          "send consecutive NDJSON commands");
  eventually([&] { return gateway.has(report) && dcc.has(resolution) && dcc.has(lens) &&
                          dcc.has(mods) && dcc.has(play); }, "both directions and message framing");
  server.stop();
  eventually([&] { return dcc.disconnects == 1 && gateway.disconnects == 1; }, "disconnect callbacks");
  require(!client.sendJson(report), "disconnected send");
  require(server.start(port, gateway.callbacks()), "restart listener on same port");
  eventually([&] { return gateway.connects == 2 && dcc.connects == 2; }, "automatic client reconnect");
  const auto ready = makeIpcJson(ipc::FrameReady{"Local\\test", 3});
  require(client.sendJson(ready), "send frameReady after reconnect");
  eventually([&] { return gateway.has(ready); }, "receive after reconnect");
  client.stop();
  eventually([&] { return gateway.disconnects == 2; }, "server observes DCC restart");
  require(client.start(port, dcc.callbacks()), "restart DCC");
  eventually([&] { return gateway.connects == 3; }, "server accepts replacement client");
}

struct Graphics {
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  explicit Graphics(D3D_DRIVER_TYPE driver = D3D_DRIVER_TYPE_HARDWARE) {
    require(SUCCEEDED(D3D11CreateDevice(nullptr, driver, nullptr,
                D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context)),
            "create D3D11 device");
  }
  ComPtr<ID3D11Texture2D> texture(uint32_t width, uint32_t height, bool shared) {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    if (shared) {
      desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
    }
    ComPtr<ID3D11Texture2D> result;
    require(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &result)), "create BGRA texture");
    return result;
  }
  std::vector<uint8_t> readback(const BgraFrame& frame) {
    D3D11_TEXTURE2D_DESC desc{};
    frame.gpuTexture->GetDesc(&desc);
    require(desc.MiscFlags == 0 && desc.Width == frame.width && desc.Height == frame.height, "owned texture");
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    require(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &staging)), "create readback staging");
    context->CopyResource(staging.Get(), frame.gpuTexture.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    require(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)), "map readback staging");
    const size_t stride = frame.width * 4;
    std::vector<uint8_t> bytes(stride * frame.height);
    for (size_t y = 0; y < frame.height; ++y) {
      std::memcpy(bytes.data() + y * stride, static_cast<uint8_t*>(mapped.pData) + y * mapped.RowPitch, stride);
    }
    context->Unmap(staging.Get(), 0);
    return bytes;
  }
};

std::vector<uint8_t> pattern(uint32_t width, uint32_t height, int frame) {
  std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
  for (size_t i = 0; i < pixels.size(); ++i) {
    pixels[i] = static_cast<uint8_t>(17 * i + i / 31 + frame * 51);
  }
  return pixels;
}

void sharedFrames() {
  Graphics producer, consumer;
  const std::string name = std::format("Local\\VCamTest_{}_{}", GetCurrentProcessId(), GetTickCount64());
  SharedFrameReader reader(name);
  Graphics otherAdapter(D3D_DRIVER_TYPE_WARP);
  SharedFrameReader otherReader(name);
  auto poll = [&] { return reader.poll(consumer.device.Get(), consumer.context.Get()); };
  require(poll() == FrameStatus::Absent, "reader can start before producer");
  SharedFrameWriter writer, duplicate;
  require(writer.open(name) && !duplicate.open(name), "single frame producer");
  uint32_t generation = writer.generation();
  for (uint32_t width : {37u, 81u}) {
    const uint32_t height = width + 2;
    auto slot0 = producer.texture(width, height, true);
    auto slot1 = producer.texture(width, height, true);
    auto slot2 = producer.texture(width, height, true);
    auto src = producer.texture(width, height, false);
    std::array slots{slot0.Get(), slot1.Get(), slot2.Get()};
    require(writer.configureDxgi(slots) && writer.generation() > generation, "DXGI generation");
    generation = writer.generation();
    require(poll() == FrameStatus::Absent, "configured ring waits for its first publish");
    for (int i = 0; i < 5; ++i) {
      const auto pixels = pattern(width, height, i);
      producer.context->UpdateSubresource(src.Get(), 0, nullptr, pixels.data(), width * 4, 0);
      require(writer.publishDxgi(producer.context.Get(), src.Get(), i * 100), "publish GPU frame");
      require(poll() == FrameStatus::Fresh && reader.generation() == generation &&
              reader.transport() == FrameTransport::DxgiSharedHandle, "open/read DXGI generation");
      require(!reader.frame().cpuBgraData && reader.timestampHns() == i * 100 &&
              reader.frame().frameIndex == static_cast<uint64_t>(i + 1), "DXGI metadata");
      require(consumer.readback(reader.frame()) == pixels, "cross-device GPU copy matches all pixels");
      require(poll() == FrameStatus::Unchanged, "duplicate sequence");
    }
  }
  for (uint32_t width : {65u, 99u}) {
    if (width == 65) {
      const auto status = otherReader.poll(otherAdapter.device.Get(), otherAdapter.context.Get());
      require(status == FrameStatus::DxgiUnavailable || status == FrameStatus::Fresh,
              "different adapter reports DXGI interoperability");
    }
    const uint32_t height = width + 1;
    const size_t rowBytes = width * 4;
    const uint32_t stride = width * 4 + 12;
    for (int i = 0; i < 4; ++i) {
      const auto pixels = pattern(width, height, i);
      std::vector<uint8_t> padded(static_cast<size_t>(height) * stride);
      for (size_t y = 0; y < height; ++y) {
        std::memcpy(padded.data() + y * stride, pixels.data() + y * rowBytes, rowBytes);
      }
      require(writer.publishBgra(width, height, stride, padded, i * 100), "publish padded SHM frame");
      require(poll() == FrameStatus::Fresh && reader.transport() == FrameTransport::ShmBgraRing,
              "SHM transport switch/read");
      if (i == 0) {
        require(writer.generation() > generation, "SHM resize generation");
        generation = writer.generation();
      }
      const auto& frame = reader.frame();
      require(reader.generation() == generation && frame.cpuStrideBytes == rowBytes &&
              frame.cpuBgraData && std::memcmp(frame.cpuBgraData, pixels.data(), pixels.size()) == 0,
              "SHM CPU view matches all pixels");
      require(consumer.readback(frame) == pixels, "SHM GPU upload matches all pixels");
      require(otherReader.poll(otherAdapter.device.Get(), otherAdapter.context.Get()) == FrameStatus::Fresh &&
              otherAdapter.readback(otherReader.frame()) == pixels, "SHM fallback works on the other adapter");
    }
  }
  require(!writer.publishBgra(99, 100, 396, {}, 0), "short SHM payload rejected");
  require(poll() == FrameStatus::Unchanged, "failed publish preserves previous frame");
  std::this_thread::sleep_for(std::chrono::milliseconds(kStaleFrameMs + 50));
  require(poll() == FrameStatus::Stale, "unchanged sequence becomes stale");
  writer.close();
  require(poll() == FrameStatus::Absent, "producer shutdown");
  require(writer.open(name) && writer.publishBgra(4, 4, 16, pattern(4, 4, 1), 99), "restart producer");
  require(poll() == FrameStatus::Fresh && reader.generation() > generation && reader.timestampHns() == 99,
          "reader recovers across producer restart");
}

void lensRecorder() {
  LensRecorder rec;
  std::vector<LensKeyWrite> writes;
  rec.begin(0, {35.0, 250.0, 2.8}, {false, false, false});
  require(rec.active(), "lens recorder active after begin");
  require(!rec.isChannelRecording(LensChannel::FocalLength) &&
              !rec.isChannelRecording(LensChannel::FocusDistance) &&
              !rec.isChannelRecording(LensChannel::Aperture),
          "unanimated channels stay inactive at start");

  rec.recordTick(0, writes);
  rec.recordTick(100, writes);
  rec.recordTick(200, writes);
  require(writes.empty(), "advancing ticks emits no lens keys before a parameter changes");

  // HudBridge repeats unchanged focus/aperture values alongside a focal length edit.
  rec.applyParams(300, {50.0, 250.0, 2.8}, writes);
  require(rec.isChannelRecording(LensChannel::FocalLength), "focal channel activates on change");
  require(!rec.isChannelRecording(LensChannel::FocusDistance) && !rec.isChannelRecording(LensChannel::Aperture),
          "unchanged repeated focus and aperture remain inactive");
  require(writes.size() == 3, "focal edit backfills start and last tick before writing current key");
  require(writes[0].channel == LensChannel::FocalLength && writes[0].timeTick == 0 &&
              writes[0].value == 35.0 && !writes[0].clearBefore,
          "backfill key at startTick holds prior baseline");
  require(writes[1].channel == LensChannel::FocalLength && writes[1].timeTick == 200 &&
              writes[1].value == 35.0 && writes[1].clearBefore && writes[1].clearAfterTick == 0,
          "backfill key at lastTick holds prior baseline and clears intermediate range");
  require(writes[2].channel == LensChannel::FocalLength && writes[2].timeTick == 300 &&
              writes[2].value == 50.0 && writes[2].clearBefore && writes[2].clearAfterTick == 200,
          "current focal key writes new value and clears from lastTick");

  writes.clear();
  rec.recordTick(400, writes);
  rec.recordTick(500, writes);
  require(writes.size() == 2, "subsequent forward ticks emit active channel keys");
  require(writes[0].timeTick == 400 && writes[0].value == 50.0 && writes[0].clearBefore &&
              writes[0].clearAfterTick == 300,
          "forward tick 400 clears after 300");
  require(writes[1].timeTick == 500 && writes[1].value == 50.0 && writes[1].clearBefore &&
              writes[1].clearAfterTick == 400,
          "forward tick 500 clears after 400");

  writes.clear();
  rec.recordTick(500, writes);
  rec.applyParams(500, {50.0, 250.0, 2.8}, writes);
  require(writes.empty(), "stationary duplicate tick/value writes are suppressed");

  // Loop wrap-around clears forward protection at wrap, then resumes clearing on forward progression.
  rec.recordTick(0, writes);
  rec.recordTick(100, writes);
  require(writes.size() == 2, "loop wrap emits wrap key and forward key");
  require(writes[0].timeTick == 0 && writes[0].value == 50.0 && !writes[0].clearBefore,
          "loop wrap back to t=0 does not clear forward keys");
  require(writes[1].timeTick == 100 && writes[1].value == 50.0 && writes[1].clearBefore &&
              writes[1].clearAfterTick == 0,
          "forward tick after loop wrap clears between 0 and 100");

  // Independent late activation of focus and aperture backfills from startTick=0 and lastTick=100,
  // alongside the already-active focal channel advancing to t=250.
  writes.clear();
  rec.applyParams(250, {50.0, 400.0, 4.0}, writes);
  require(rec.isChannelRecording(LensChannel::FocusDistance) &&
              rec.isChannelRecording(LensChannel::Aperture),
          "focus and aperture activate independently on change");
  require(writes.size() == 7, "active focal writes t=250 and newly activated channels emit start, last, and current keys");
  require(writes[0].channel == LensChannel::FocalLength && writes[0].timeTick == 250 &&
              writes[0].value == 50.0 && writes[0].clearBefore && writes[0].clearAfterTick == 100,
          "already-active focal channel advances to t=250");
  require(writes[1].channel == LensChannel::FocusDistance && writes[1].timeTick == 0 &&
              writes[1].value == 250.0 && !writes[1].clearBefore &&
              writes[2].timeTick == 100 && writes[2].value == 250.0 && writes[2].clearBefore &&
              writes[3].timeTick == 250 && writes[3].value == 400.0 && writes[3].clearBefore,
          "focus backfill and edit keys match expected sequence");
  require(writes[4].channel == LensChannel::Aperture && writes[4].timeTick == 0 &&
              writes[4].value == 2.8 && !writes[4].clearBefore &&
              writes[5].timeTick == 100 && writes[5].value == 2.8 && writes[5].clearBefore &&
              writes[6].timeTick == 250 && writes[6].value == 4.0 && writes[6].clearBefore,
          "aperture backfill and edit keys match expected sequence");

  rec.end();
  require(!rec.active(), "end resets lens recorder active state");

  // Pre-animated focal channel records immediately from tick 0 and keeps baseline on refreshIdleBaseline.
  writes.clear();
  rec.begin(10, {24.0, 250.0, 2.8}, {true, false, false});
  rec.refreshIdleBaseline(10, {85.0, 600.0, 5.6}, {true, false, false});
  require(rec.channelValue(LensChannel::FocalLength) == 24.0,
          "refreshIdleBaseline does not clobber already-recording focal channel");
  require(rec.channelValue(LensChannel::FocusDistance) == 600.0 &&
              rec.channelValue(LensChannel::Aperture) == 5.6,
          "refreshIdleBaseline updates un-recorded channels while stationary at startTick");
  rec.recordTick(10, writes);
  rec.recordTick(20, writes);
  require(writes.size() == 2 && writes[0].channel == LensChannel::FocalLength &&
              writes[0].timeTick == 10 && writes[0].value == 24.0 && !writes[0].clearBefore &&
              writes[1].timeTick == 20 && writes[1].value == 24.0 && writes[1].clearBefore &&
              writes[1].clearAfterTick == 10,
          "pre-animated channel emits keys from the first tick");
  rec.end();

  // Same-tick applyParams after recordTick(300) still backfills hold at prevTick=200.
  writes.clear();
  rec.begin(0, {35.0, 250.0, 2.8}, {false, false, false});
  rec.recordTick(0, writes);
  rec.recordTick(100, writes);
  rec.recordTick(200, writes);
  rec.recordTick(300, writes);
  require(writes.empty(), "no keys before parameter change even at tick 300");
  rec.applyParams(300, {85.0, 250.0, 2.8}, writes);
  require(writes.size() == 3 &&
              writes[0].channel == LensChannel::FocalLength && writes[0].timeTick == 0 &&
              writes[0].value == 35.0 && !writes[0].clearBefore &&
              writes[1].channel == LensChannel::FocalLength && writes[1].timeTick == 200 &&
              writes[1].value == 35.0 && writes[1].clearBefore && writes[1].clearAfterTick == 0 &&
              writes[2].channel == LensChannel::FocalLength && writes[2].timeTick == 300 &&
              writes[2].value == 85.0 && writes[2].clearBefore && writes[2].clearAfterTick == 200,
          "same-tick applyParams backfills prior hold at prevTick");
}
} // namespace

int main() {
  try {
    packetCodec();
    jsonCodec();
    filters();
    modifiers();
    joystickAndRecall();
    deviceModifierAuthority();
    udp();
    tcp();
    sharedFrames();
    lensRecorder();
    std::cout << "PASS: pose wire, filters, modifiers, lens recorder, UDP, TCP reconnect, DXGI and SHM frames\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
