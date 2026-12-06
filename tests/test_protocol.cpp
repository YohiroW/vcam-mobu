#include "vcam/pose_math.hpp"
#include "vcam/protocol.hpp"
#include "vcam/session_state.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool cond, const char* expr, int line) {
  if (!cond) {
    std::ostringstream oss;
    oss << "Assertion failed at line " << line << ": " << expr;
    throw std::runtime_error(oss.str());
  }
}

#define CHECK(expr) require(static_cast<bool>(expr), #expr, __LINE__)

void requireNear(float a, float b, float eps, int line) {
  if (std::abs(a - b) > eps) {
    std::ostringstream oss;
    oss << "Near assertion failed at line " << line << ": " << a << " vs " << b;
    throw std::runtime_error(oss.str());
  }
}

#define CHECK_NEAR(a, b, eps) requireNear((a), (b), (eps), __LINE__)

void writeLeF32(std::vector<uint8_t>& buf, size_t offset, float v) {
  std::memcpy(buf.data() + offset, &v, sizeof(float));
}

void writeLeF64(std::vector<uint8_t>& buf, size_t offset, double v) {
  std::memcpy(buf.data() + offset, &v, sizeof(double));
}

void testDiscoveryBeacon() {
  const std::vector<uint8_t> validV0 = {'U', 'E', 'V', 'C', 'a', 'm', 0x00};
  const std::vector<uint8_t> validV5 = {'U', 'E', 'V', 'C', 'a', 'm', 0x05};
  const std::vector<uint8_t> badMagic = {'U', 'E', 'V', 'c', 'a', 'm', 0x00};
  const std::vector<uint8_t> shortReq = {'U', 'E', 'V', 'C', 'a', 'm'};
  const std::vector<uint8_t> longReq = {'U', 'E', 'V', 'C', 'a', 'm', 0x00, 0x00};

  CHECK(vcam::isValidDiscoveryRequest(validV0));
  CHECK(vcam::isValidDiscoveryRequest(validV5));
  CHECK(!vcam::isValidDiscoveryRequest(badMagic));
  CHECK(!vcam::isValidDiscoveryRequest(shortReq));
  CHECK(!vcam::isValidDiscoveryRequest(longReq));

  const vcam::Guid guid{0x11223344u, 0x55667788u, 0x99AABBCcu, 0xDDEEFF00u};
  const auto resp = vcam::buildDiscoveryResponse(guid, 8080, true, "GW");
  CHECK(resp.has_value());

  const std::vector<uint8_t> expected = {
      0x00, 0x44, 0x33, 0x22, 0x11, 0x88, 0x77, 0x66, 0x55, 0xcc,
      0xbb, 0xaa, 0x99, 0x00, 0xff, 0xee, 0xdd, 0x90, 0x1f, 0x00,
      0x00, 0x01, 0x03, 0x00, 0x00, 0x00, 0x47, 0x57, 0x00,
  };
  CHECK(*resp == expected);

  // Reject empty or non-ASCII names (incompatible with Flutter reader).
  CHECK(!vcam::buildDiscoveryResponse(guid, 8080, true, "").has_value());
  CHECK(!vcam::buildDiscoveryResponse(guid, 8080, true, "\xE4\xB8\xAD").has_value());
}

void testProtocolAndOutboundMessages() {
  // Direction 0 (ToStreamer)
  const auto p0 = vcam::buildProtocolMessage(0);
  CHECK(!p0.empty());
  CHECK(p0[0] == 0xFF);
  CHECK(((p0.size() - 1) % 2) == 0);
  // Must have no BOM and no trailing NUL
  CHECK(!(p0.size() >= 3 && p0[1] == 0xFF && p0[2] == 0xFE));
  CHECK(!(p0.size() >= 3 && p0[p0.size() - 2] == 0x00 && p0[p0.size() - 1] == 0x00));

  const std::string p0Str = vcam::decodeUtf16LeToUtf8(std::span<const uint8_t>(p0).subspan(1));
  const auto p0Json = nlohmann::json::parse(p0Str);
  CHECK(p0Json.at("Direction") == 0);
  CHECK(p0Json.at("IFrameRequest").at("id") == 0);
  CHECK(p0Json.at("IFrameRequest").at("structure").is_array());
  CHECK(p0Json.at("IFrameRequest").at("structure").empty());
  CHECK(p0Json.at("GamepadButtonReleased").at("id") == 91);
  CHECK(p0Json.at("GamepadButtonReleased").at("structure").size() == 3);
  CHECK(p0Json.at("ARKitTransform").at("id") == 100);
  CHECK(p0Json.at("ARKitTransform").at("structure").size() == 17);
  CHECK(p0Json.at("ARKitTransform").at("structure").at(0) == "float");
  CHECK(p0Json.at("ARKitTransform").at("structure").at(15) == "float");
  CHECK(p0Json.at("ARKitTransform").at("structure").at(16) == "double");
  CHECK(p0Json.at("VCamStringPromptResponse").at("id") == 101);
  CHECK(p0Json.at("VCamStringPromptResponse").at("structure") ==
        nlohmann::json::array({"int16", "uint8", "string"}));

  // Direction 1 (FromStreamer)
  const auto p1 = vcam::buildProtocolMessage(1);
  CHECK(p1[0] == 0xFF);
  const auto p1Json =
      nlohmann::json::parse(vcam::decodeUtf16LeToUtf8(std::span<const uint8_t>(p1).subspan(1)));
  CHECK(p1Json.at("Direction") == 1);
  const char* dir1Names[] = {
      "QualityControlOwnership", "Response",         "Command",         "FreezeFrame",
      "UnfreezeFrame",           "VideoEncoderAvgQP", "LatencyTest",     "InitialSettings",
      "FileExtension",           "FileMimeType",     "FileContents",    "TestEcho",
      "InputControlOwnership",   "GamepadResponse",  "Protocol",
  };
  for (const char* name : dir1Names) {
    CHECK(p1Json.contains(name));
    CHECK(p1Json.at(name).at("structure").is_array());
    CHECK(p1Json.at(name).at("structure").empty());
  }
  CHECK(p1Json.at("Protocol").at("id") == 255);

  // InitialSettings (ID 7)
  const auto initBytes = vcam::buildInitialSettingsMessage();
  CHECK(initBytes[0] == 0x07);
  const auto initJson = nlohmann::json::parse(
      vcam::decodeUtf16LeToUtf8(std::span<const uint8_t>(initBytes).subspan(1)));
  CHECK(initJson.at("Encoder").at("FillerData") == 1);
  CHECK(initJson.at("PixelStreaming").at("AllowPixelStreamingCommands") == false);
  CHECK(initJson.at("WebRTC").at("FPS") == 60);

  // Response (ID 1): 15 -> 01 31 00 35 00
  const auto resp15 = vcam::buildResponseArkCountMessage(15);
  const std::vector<uint8_t> expectedResp15 = {0x01, 0x31, 0x00, 0x35, 0x00};
  CHECK(resp15 == expectedResp15);

  // Ownership bytes
  CHECK((vcam::buildInputControlOwnership(true) == std::vector<uint8_t>{0x0C, 0x01}));
  CHECK((vcam::buildQualityControlOwnership(true) == std::vector<uint8_t>{0x00, 0x01}));
  CHECK((vcam::buildQualityControlOwnership(false) == std::vector<uint8_t>{0x00, 0x00}));

  // Outbound Command (ID 2)
  const auto grant = vcam::buildGrantTransformControlCommand(true);
  CHECK(grant[0] == 0x02);
  const auto grantJson =
      nlohmann::json::parse(vcam::decodeUtf16LeToUtf8(std::span<const uint8_t>(grant).subspan(1)));
  CHECK(grantJson.at("command") == "VCamGrantTransformControl");
  CHECK(grantJson.at("hasControl") == true);
}

void testArKitTransformAndPoseMath() {
  std::vector<uint8_t> pkt(73, 0);
  pkt[0] = 100; // 0x64
  // Identity 4x4 row-major FMatrix with origin (100, 20, 30) at indices 12, 13, 14 (offsets 49, 53, 57)
  writeLeF32(pkt, 1 + 4 * 0, 1.0f);
  writeLeF32(pkt, 1 + 4 * 5, 1.0f);
  writeLeF32(pkt, 1 + 4 * 10, 1.0f);
  writeLeF32(pkt, 49, 100.0f);
  writeLeF32(pkt, 53, 20.0f);
  writeLeF32(pkt, 57, 30.0f);
  writeLeF32(pkt, 1 + 4 * 15, 1.0f);
  writeLeF64(pkt, 65, 12.5);

  const auto parsed = vcam::parseArKitTransform(pkt);
  CHECK(parsed.has_value());
  CHECK_NEAR(static_cast<float>(parsed->timestampSec), 12.5f, 1e-6f);

  const vcam::MobuCameraPose mobu = vcam::convertUePoseToMobu(parsed->matrix);
  CHECK_NEAR(mobu.positionCm[0], 20.0f, 1e-5f);
  CHECK_NEAR(mobu.positionCm[1], 30.0f, 1e-5f);
  CHECK_NEAR(mobu.positionCm[2], -100.0f, 1e-5f);

  // Optical matrix should be identity rotation with translation (20, 30, -100)
  const float expectedOptical[16] = {
      1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 20, 30, -100, 1,
  };
  for (int i = 0; i < 16; ++i) {
    CHECK_NEAR(mobu.opticalColMajor[i], expectedOptical[i], 1e-5f);
  }
  CHECK_NEAR(mobu.eulerDegXYZ[0], 0.0f, 1e-4f);
  CHECK_NEAR(mobu.eulerDegXYZ[1], 0.0f, 1e-4f);
  CHECK_NEAR(mobu.eulerDegXYZ[2], 0.0f, 1e-4f);

  // FBX node matrix looks down +X: columns [F=(0,0,-1), U=(0,1,0), R=(1,0,0), P=(20,30,-100)]
  const float expectedFbx[16] = {
      0, 0, -1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 20, 30, -100, 1,
  };
  for (int i = 0; i < 16; ++i) {
    CHECK_NEAR(mobu.fbxNodeColMajor[i], expectedFbx[i], 1e-5f);
  }

  // Test 90-degree yaw right in UE: camera forward = UE +Y (0,1,0), right = UE -X (-1,0,0), up = UE +Z (0,0,1)
  vcam::UeMatrix4x4 yawRight{};
  yawRight.m[0] = {0.0f, 1.0f, 0.0f, 0.0f};
  yawRight.m[1] = {-1.0f, 0.0f, 0.0f, 0.0f};
  yawRight.m[2] = {0.0f, 0.0f, 1.0f, 0.0f};
  yawRight.m[3] = {0.0f, 0.0f, 0.0f, 1.0f};
  const auto mobuYaw = vcam::convertUePoseToMobu(yawRight);
  // Look direction (-col2) should point along Mobu +X = (1, 0, 0)
  CHECK_NEAR(-mobuYaw.opticalColMajor[8], 1.0f, 1e-5f);
  CHECK_NEAR(-mobuYaw.opticalColMajor[9], 0.0f, 1e-5f);
  CHECK_NEAR(-mobuYaw.opticalColMajor[10], 0.0f, 1e-5f);
  CHECK_NEAR(mobuYaw.eulerDegXYZ[1], -90.0f, 1e-3f);
}

void testInboundCommandsAndPrompts() {
  // Swift ID 51 (char count prefix)
  const std::vector<uint8_t> swiftEmpty = {0x33, 0x02, 0x00, 0x7B, 0x00, 0x7D, 0x00};
  const auto s1 = vcam::parseCommandMessage(swiftEmpty);
  CHECK(s1.has_value() && *s1 == "{}");

  // Flutter 2.3 ID 51 overlapping big-endian writer bug prefix (00 00)
  const std::vector<uint8_t> flutterEmpty = {0x33, 0x00, 0x00, 0x7B, 0x00, 0x7D, 0x00};
  const auto s2 = vcam::parseCommandMessage(flutterEmpty);
  CHECK(s2.has_value() && *s2 == "{}");

  // Flutter nested lowercase resolution JSON
  const auto jNested = nlohmann::json::parse(R"({"resolution":{"width":1920,"height":1080}})");
  const auto res1 = vcam::extractResolutionCommand(jNested);
  CHECK(res1.has_value() && res1->width == 1920 && res1->height == 1080);

  // UE/dotted resolution JSON
  const auto jDotted = nlohmann::json::parse(R"({"Resolution.Width":1280,"Resolution.Height":720})");
  const auto res2 = vcam::extractResolutionCommand(jDotted);
  CHECK(res2.has_value() && res2->width == 1280 && res2->height == 720);

  // Transform control requests (nested and dotted string)
  const auto t1 = vcam::extractTransformControlRequest(
      nlohmann::json::parse(R"({"VCamRequestTransformControl":{"Force":true}})"));
  CHECK(t1.has_value() && t1->force == true);

  const auto t2 = vcam::extractTransformControlRequest(
      nlohmann::json::parse(R"({"VCamRequestTransformControl.Force":"false"})"));
  CHECK(t2.has_value() && t2->force == false);

  // VCamStringPromptResponse ID 101: 65 2a 00 00 02 00 41 00 -> req 42, not cancelled, "A"
  const std::vector<uint8_t> promptBytes = {0x65, 0x2A, 0x00, 0x00, 0x02, 0x00, 0x41, 0x00};
  const auto promptResp = vcam::parseStringPromptResponse(promptBytes);
  CHECK(promptResp.has_value());
  CHECK(promptResp->requestId == 42);
  CHECK(promptResp->cancelled == false);
  CHECK(promptResp->text == "A");
}

void testTouchAndIce() {
  // TouchStart (80), count=2:
  // Finger 0 at (65535, 32768), force 255, valid 1
  // Finger 1 at (0, 65535), force 128, valid 0
  const std::vector<uint8_t> touchPkt = {
      80,   2,
      0xFF, 0xFF, 0x00, 0x80, 0, 255, 1,
      0x00, 0x00, 0xFF, 0xFF, 1, 128, 0,
  };
  const auto touch = vcam::parseTouchMessage(touchPkt);
  CHECK(touch.has_value());
  CHECK(touch->kind == vcam::TouchEventKind::Start);
  CHECK(touch->points.size() == 2);
  CHECK_NEAR(touch->points[0].normX, 1.0f, 1e-5f);
  CHECK_NEAR(touch->points[0].normY, 32768.0f / 65535.0f, 1e-5f);
  CHECK_NEAR(touch->points[0].normForce, 1.0f, 1e-5f);
  CHECK(touch->points[0].fingerId == 0);
  CHECK(touch->points[0].valid == true);
  CHECK(touch->points[1].fingerId == 1);
  CHECK(touch->points[1].valid == false);

  // Inbound ICE candidate with lowercase-l Flutter quirk (sdpMlineIndex)
  const auto iceFlutter = nlohmann::json::parse(
      R"({"type":"iceCandidate","candidate":{"candidate":"candidate:1 1 udp 1 192.168.2.10 50000 typ host","sdpMid":"0","sdpMlineIndex":0}})");
  const auto c1 = vcam::parseInboundIceCandidate(iceFlutter);
  CHECK(c1.has_value());
  CHECK(c1->sdpMLineIndex == 0);
  CHECK(c1->sdpMid == "0");

  // Inbound ICE candidate with standard camelCase (sdpMLineIndex)
  const auto iceStd = nlohmann::json::parse(
      R"({"type":"iceCandidate","candidate":{"candidate":"candidate:2 1 udp 1 192.168.2.10 50001 typ host","sdpMid":"1","sdpMLineIndex":1}})");
  const auto c2 = vcam::parseInboundIceCandidate(iceStd);
  CHECK(c2.has_value());
  CHECK(c2->sdpMLineIndex == 1);

  const auto outIce = vcam::buildOutboundIceCandidate("candidate:abc", "video", 0);
  CHECK(outIce.at("candidate").contains("sdpMLineIndex"));
  CHECK(outIce.at("candidate").at("sdpMLineIndex") == 0);
}

void testSessionState() {
  vcam::SessionState st;

  // Quality ownership: first player wins, second does not steal
  CHECK(st.onPlayerConnected(1) == true);
  CHECK(st.onPlayerConnected(2) == false);
  CHECK(st.ownsQualityControl(1) == true);
  CHECK(st.ownsQualityControl(2) == false);

  // Transform ownership: grant -> queue -> duplicate queue suppressed -> force takeover -> disconnect promotion
  const auto g1 = st.requestTransformControl(1, false);
  CHECK(g1.size() == 1 && g1[0].playerId == 1 && g1[0].hasControl == true);

  const auto g2 = st.requestTransformControl(2, false);
  CHECK(g2.size() == 1 && g2[0].playerId == 2 && g2[0].hasControl == false);
  const auto g2dup = st.requestTransformControl(2, false);
  CHECK(g2dup.size() == 1 && g2dup[0].hasControl == false);
  CHECK(st.queuedTransformRequesters().size() == 1);

  // Forced takeover by player 2 revokes player 1
  const auto gForce = st.requestTransformControl(2, true);
  CHECK(gForce.size() == 2);
  CHECK(gForce[0].playerId == 1 && gForce[0].hasControl == false);
  CHECK(gForce[1].playerId == 2 && gForce[1].hasControl == true);
  CHECK(st.transformHolder() == 2);

  // Player 1 requests non-force (now queued behind 2)
  const auto g1q = st.requestTransformControl(1, false);
  CHECK(g1q.size() == 1 && g1q[0].playerId == 1 && g1q[0].hasControl == false);

  // Player 2 disconnects -> player 1 promoted to transform holder; player 1 becomes quality owner if 1 disconnected earlier?
  // First test quality handover when 1 disconnects, wait: currently 2 holds transform and 1 holds quality!
  const auto eff2 = st.onPlayerDisconnected(2);
  CHECK(eff2.promotedTransformHolder.has_value());
  CHECK(eff2.promotedTransformHolder->playerId == 1);
  CHECK(eff2.promotedTransformHolder->hasControl == true);
  CHECK(!eff2.newQualityOwner.has_value());

  // Reconnect 2, disconnect 1 -> 2 becomes quality owner and no transform holder
  CHECK(st.onPlayerConnected(2) == false);
  const auto eff1 = st.onPlayerDisconnected(1);
  CHECK(eff1.newQualityOwner == 2);
  CHECK(!st.transformHolder().has_value());

  // 1Hz counter
  st.recordArKitEvent();
  st.recordArKitEvent();
  CHECK(st.takeArKitEventCountAndReset() == 2);
  CHECK(st.takeArKitEventCountAndReset() == 0);
}

} // namespace

int main() {
  try {
    testDiscoveryBeacon();
    testProtocolAndOutboundMessages();
    testArKitTransformAndPoseMath();
    testInboundCommandsAndPrompts();
    testTouchAndIce();
    testSessionState();
    std::cout << "All protocol, pose math, and session state tests PASSED.\n";
    return 0;
  } catch (const std::exception& ex) {
    std::cerr << "TEST FAILURE: " << ex.what() << "\n";
    return 1;
  }
}
