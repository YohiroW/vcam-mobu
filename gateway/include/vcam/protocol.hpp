#pragma once

#include "vcam/pose_math.hpp"

#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace vcam {

inline constexpr std::string_view kDiscoveryMulticastGroup = "230.0.0.3";
inline constexpr uint16_t kDiscoveryPort = 6667;
inline constexpr std::string_view kBeaconMagic = "UEVCam";

struct Guid {
  uint32_t a{};
  uint32_t b{};
  uint32_t c{};
  uint32_t d{};
};

Guid generateRandomGuid();

/// PixelStreaming / Unreal VCam DataChannel message IDs.
namespace msg_id {
// Inbound (ToStreamer / Direction 0)
inline constexpr uint8_t kIFrameRequest = 0;
inline constexpr uint8_t kRequestQualityControl = 1;
inline constexpr uint8_t kFpsRequest = 2;
inline constexpr uint8_t kAverageBitrateRequest = 3;
inline constexpr uint8_t kStartStreaming = 4;
inline constexpr uint8_t kStopStreaming = 5;
inline constexpr uint8_t kLatencyTestIn = 6;
inline constexpr uint8_t kRequestInitialSettings = 7;
inline constexpr uint8_t kTestEchoIn = 8;
inline constexpr uint8_t kUiInteraction = 50;
inline constexpr uint8_t kCommandIn = 51;
inline constexpr uint8_t kTextboxEntry = 52;
inline constexpr uint8_t kTouchStart = 80;
inline constexpr uint8_t kTouchEnd = 81;
inline constexpr uint8_t kTouchMove = 82;
inline constexpr uint8_t kArKitTransform = 100;
inline constexpr uint8_t kVCamStringPromptResponse = 101;

// Outbound (FromStreamer / Direction 1)
inline constexpr uint8_t kQualityControlOwnership = 0;
inline constexpr uint8_t kResponse = 1;
inline constexpr uint8_t kCommandOut = 2;
inline constexpr uint8_t kLatencyTestOut = 6;
inline constexpr uint8_t kInitialSettings = 7;
inline constexpr uint8_t kInputControlOwnership = 12;
inline constexpr uint8_t kProtocol = 255;
} // namespace msg_id

struct InitialSettingsConfig {
  uint32_t targetBitrateBps{10'000'000};
  uint32_t maxBitrateBps{20'000'000};
  uint32_t fps{60};
  uint32_t minWebRtcBitrateBps{100'000};
  uint32_t maxWebRtcBitrateBps{100'000'000};
  bool allowPixelStreamingCommands{false};
  bool disableLatencyTest{false};
};

struct ArKitTransformPacket {
  UeMatrix4x4 matrix;
  double timestampSec{};
};

struct ResolutionCommand {
  int width{};
  int height{};
};

struct TransformControlRequest {
  bool force{false};
};

struct StringPromptResponse {
  int16_t requestId{};
  bool cancelled{false};
  std::string text;
};

struct TouchPoint {
  uint16_t rawX{};
  uint16_t rawY{};
  float normX{};
  float normY{};
  uint8_t fingerId{};
  uint8_t rawForce{};
  float normForce{};
  bool valid{false};
};

enum class TouchEventKind : uint8_t {
  Start = msg_id::kTouchStart,
  End = msg_id::kTouchEnd,
  Move = msg_id::kTouchMove,
};

struct TouchMessage {
  TouchEventKind kind{TouchEventKind::Start};
  std::vector<TouchPoint> points;
};

struct IceCandidateData {
  std::string candidate;
  std::string sdpMid;
  int sdpMLineIndex{0};
};

// --- String encoding helpers ---

/// Encodes UTF-8 into raw UTF-16LE bytes (no BOM, no length prefix, no NUL terminator).
std::vector<uint8_t> encodeRawUtf16Le(std::string_view utf8);

/// Decodes raw UTF-16LE bytes into UTF-8. Ignores an odd trailing byte if malformed.
std::string decodeUtf16LeToUtf8(std::span<const uint8_t> bytes);

// --- UDP discovery beacon ---

bool isValidDiscoveryRequest(std::span<const uint8_t> data) noexcept;

/// Builds the little-endian discovery unicast response.
/// Requires a non-empty pure-ASCII friendlyName for Flutter Unreal VCam interoperability.
std::optional<std::vector<uint8_t>> buildDiscoveryResponse(const Guid& guid,
                                                           uint32_t wsPort,
                                                           bool isReady,
                                                           std::string_view asciiName);

// --- DataChannel outbound (FromStreamer) ---

std::vector<uint8_t> buildProtocolMessage(uint8_t direction);
std::vector<uint8_t> buildInitialSettingsMessage(const InitialSettingsConfig& cfg = {});
std::vector<uint8_t> buildInputControlOwnership(bool owned);
std::vector<uint8_t> buildQualityControlOwnership(bool owned);
std::vector<uint8_t> buildGrantTransformControlCommand(bool hasControl);
std::vector<uint8_t> buildStringPromptCommand(int16_t requestId,
                                              std::string_view promptTitle,
                                              std::string_view defaultValue = "");
std::vector<uint8_t> buildResponseArkCountMessage(uint64_t count);
std::vector<uint8_t> buildLatencyTestReply(double receiptTimeMs, double transmissionTimeMs);

// --- DataChannel inbound (ToStreamer) ---

std::optional<ArKitTransformPacket> parseArKitTransform(std::span<const uint8_t> msg) noexcept;

/// Parses ID 51 Command payload. Unconditionally skips bytes [1..2] after the ID byte
/// to accommodate both Swift 1.3 (char count) and Flutter 2.3 (overlapping big-endian header)
/// before decoding the remaining UTF-16LE JSON string.
std::optional<std::string> parseCommandMessage(std::span<const uint8_t> msg);

std::optional<ResolutionCommand> extractResolutionCommand(const nlohmann::json& j);
std::optional<TransformControlRequest> extractTransformControlRequest(const nlohmann::json& j);
std::optional<StringPromptResponse> parseStringPromptResponse(std::span<const uint8_t> msg);
std::optional<TouchMessage> parseTouchMessage(std::span<const uint8_t> msg);

// --- WebSocket signalling ICE helpers ---

std::optional<IceCandidateData> parseInboundIceCandidate(const nlohmann::json& j);
nlohmann::json buildOutboundIceCandidate(std::string_view candidate,
                                         std::string_view sdpMid,
                                         int sdpMLineIndex);

} // namespace vcam
