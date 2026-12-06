#include "vcam/protocol.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <random>

namespace vcam {
namespace {

void appendU16Le(std::vector<uint8_t>& out, uint16_t v) {
  out.push_back(static_cast<uint8_t>(v & 0xFFu));
  out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void appendU32Le(std::vector<uint8_t>& out, uint32_t v) {
  out.push_back(static_cast<uint8_t>(v & 0xFFu));
  out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
  out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
  out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void appendI32Le(std::vector<uint8_t>& out, int32_t v) {
  uint32_t u = 0;
  std::memcpy(&u, &v, sizeof(u));
  appendU32Le(out, u);
}

template <typename T>
T readLe(std::span<const uint8_t> bytes, size_t offset) noexcept {
  T val{};
  std::memcpy(&val, bytes.data() + offset, sizeof(T));
  return val;
}

std::vector<uint8_t> buildRawUtf16Packet(uint8_t msgId, std::string_view utf8Payload) {
  std::vector<uint8_t> out;
  out.reserve(1 + utf8Payload.size() * 2);
  out.push_back(msgId);
  auto utf16 = encodeRawUtf16Le(utf8Payload);
  out.insert(out.end(), utf16.begin(), utf16.end());
  return out;
}

bool equalsIgnoreCase(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) {
    return false;
  }
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

const nlohmann::json* findKeyIgnoreCase(const nlohmann::json& obj, std::string_view key) noexcept {
  if (!obj.is_object()) {
    return nullptr;
  }
  for (auto it = obj.begin(); it != obj.end(); ++it) {
    if (equalsIgnoreCase(it.key(), key)) {
      return &it.value();
    }
  }
  return nullptr;
}

const nlohmann::json* findJsonPathCaseInsensitive(
    const nlohmann::json& root,
    std::initializer_list<std::string_view> path) {
  if (!root.is_object() || path.size() == 0) {
    return nullptr;
  }

  // First check literal dotted key (e.g., "Resolution.Width").
  std::string dotted;
  for (std::string_view seg : path) {
    if (!dotted.empty()) {
      dotted.push_back('.');
    }
    dotted.append(seg);
  }
  if (const auto* direct = findKeyIgnoreCase(root, dotted)) {
    return direct;
  }

  // Fall back to nested object traversal (e.g., {"resolution":{"width":...}}).
  const nlohmann::json* cur = &root;
  for (std::string_view seg : path) {
    cur = findKeyIgnoreCase(*cur, seg);
    if (cur == nullptr) {
      return nullptr;
    }
  }
  return cur;
}

std::optional<int> jsonToInt(const nlohmann::json* v) noexcept {
  if (v == nullptr) {
    return std::nullopt;
  }
  if (v->is_number_integer()) {
    const int64_t val = v->get<int64_t>();
    if (val >= std::numeric_limits<int>::min() && val <= std::numeric_limits<int>::max()) {
      return static_cast<int>(val);
    }
    return std::nullopt;
  }
  if (v->is_number_float()) {
    const double d = v->get<double>();
    if (d >= static_cast<double>(std::numeric_limits<int>::min()) &&
        d <= static_cast<double>(std::numeric_limits<int>::max())) {
      return static_cast<int>(d);
    }
    return std::nullopt;
  }
  if (v->is_string()) {
    const std::string& s = v->get_ref<const std::string&>();
    if (s.empty()) {
      return std::nullopt;
    }
    try {
      size_t idx = 0;
      const int val = std::stoi(s, &idx);
      if (idx == s.size()) {
        return val;
      }
    } catch (...) {
      return std::nullopt;
    }
  }
  return std::nullopt;
}

std::optional<bool> jsonToBool(const nlohmann::json* v) noexcept {
  if (v == nullptr) {
    return std::nullopt;
  }
  if (v->is_boolean()) {
    return v->get<bool>();
  }
  if (v->is_number_integer()) {
    return v->get<int64_t>() != 0;
  }
  if (v->is_string()) {
    const std::string& s = v->get_ref<const std::string&>();
    if (equalsIgnoreCase(s, "true") || s == "1") {
      return true;
    }
    if (equalsIgnoreCase(s, "false") || s == "0") {
      return false;
    }
  }
  return std::nullopt;
}

nlohmann::json makeProtoEntry(uint8_t id, std::initializer_list<const char*> structure = {}) {
  nlohmann::json arr = nlohmann::json::array();
  for (const char* field : structure) {
    arr.push_back(field);
  }
  return nlohmann::json{{"id", id}, {"structure", std::move(arr)}};
}

void appendRepeatedField(nlohmann::json& arr, const char* typeName, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    arr.push_back(typeName);
  }
}

void appendUtf8CodePoint(std::string& out, uint32_t cp) {
  if (cp <= 0x7Fu) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7FFu) {
    out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
  } else if (cp <= 0xFFFFu) {
    out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
  } else if (cp <= 0x10FFFFu) {
    out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
  }
}

} // namespace

Guid generateRandomGuid() {
  std::random_device rd;
  std::mt19937 gen(rd());
  std::uniform_int_distribution<uint32_t> dist;
  return Guid{dist(gen), dist(gen), dist(gen), dist(gen)};
}

std::vector<uint8_t> encodeRawUtf16Le(std::string_view utf8) {
  std::vector<uint8_t> out;
  out.reserve(utf8.size() * 2);

  size_t i = 0;
  while (i < utf8.size()) {
    const uint8_t b0 = static_cast<uint8_t>(utf8[i]);
    uint32_t cp = 0xFFFDu;

    if (b0 < 0x80u) {
      cp = b0;
      ++i;
    } else if ((b0 & 0xE0u) == 0xC0u && i + 1 < utf8.size()) {
      const uint8_t b1 = static_cast<uint8_t>(utf8[i + 1]);
      if ((b1 & 0xC0u) == 0x80u) {
        cp = ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
        if (cp < 0x80u) {
          cp = 0xFFFDu;
        }
        i += 2;
      } else {
        ++i;
      }
    } else if ((b0 & 0xF0u) == 0xE0u && i + 2 < utf8.size()) {
      const uint8_t b1 = static_cast<uint8_t>(utf8[i + 1]);
      const uint8_t b2 = static_cast<uint8_t>(utf8[i + 2]);
      if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u) {
        cp = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
        if (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu)) {
          cp = 0xFFFDu;
        }
        i += 3;
      } else {
        ++i;
      }
    } else if ((b0 & 0xF8u) == 0xF0u && i + 3 < utf8.size()) {
      const uint8_t b1 = static_cast<uint8_t>(utf8[i + 1]);
      const uint8_t b2 = static_cast<uint8_t>(utf8[i + 2]);
      const uint8_t b3 = static_cast<uint8_t>(utf8[i + 3]);
      if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u) {
        cp = ((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) | ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
        if (cp < 0x10000u || cp > 0x10FFFFu) {
          cp = 0xFFFDu;
        }
        i += 4;
      } else {
        ++i;
      }
    } else {
      ++i;
    }

    if (cp <= 0xFFFFu) {
      appendU16Le(out, static_cast<uint16_t>(cp));
    } else {
      cp -= 0x10000u;
      appendU16Le(out, static_cast<uint16_t>(0xD800u | (cp >> 10)));
      appendU16Le(out, static_cast<uint16_t>(0xDC00u | (cp & 0x3FFu)));
    }
  }
  return out;
}

std::string decodeUtf16LeToUtf8(std::span<const uint8_t> bytes) {
  const size_t unitCount = bytes.size() / 2;
  std::string out;
  out.reserve(unitCount);

  for (size_t i = 0; i < unitCount; ++i) {
    const uint16_t unit = static_cast<uint16_t>(bytes[2 * i]) |
                          (static_cast<uint16_t>(bytes[2 * i + 1]) << 8);
    if (unit >= 0xD800u && unit <= 0xDBFFu) {
      if (i + 1 < unitCount) {
        const uint16_t low = static_cast<uint16_t>(bytes[2 * (i + 1)]) |
                             (static_cast<uint16_t>(bytes[2 * (i + 1) + 1]) << 8);
        if (low >= 0xDC00u && low <= 0xDFFFu) {
          const uint32_t cp =
              0x10000u + (((static_cast<uint32_t>(unit) - 0xD800u) << 10) |
                          (static_cast<uint32_t>(low) - 0xDC00u));
          appendUtf8CodePoint(out, cp);
          ++i;
          continue;
        }
      }
      appendUtf8CodePoint(out, 0xFFFDu);
    } else if (unit >= 0xDC00u && unit <= 0xDFFFu) {
      appendUtf8CodePoint(out, 0xFFFDu);
    } else {
      appendUtf8CodePoint(out, unit);
    }
  }
  return out;
}

bool isValidDiscoveryRequest(std::span<const uint8_t> data) noexcept {
  return data.size() == 7 && std::memcmp(data.data(), kBeaconMagic.data(), kBeaconMagic.size()) == 0;
}

std::optional<std::vector<uint8_t>> buildDiscoveryResponse(const Guid& guid,
                                                           uint32_t wsPort,
                                                           bool isReady,
                                                           std::string_view asciiName) {
  if (asciiName.empty()) {
    return std::nullopt;
  }
  for (char c : asciiName) {
    const uint8_t u = static_cast<uint8_t>(c);
    if (u == 0 || u >= 0x80u) {
      return std::nullopt;
    }
  }

  std::vector<uint8_t> out;
  out.reserve(26 + asciiName.size() + 1);
  out.push_back(0); // Protocol version 0, no magic prefix
  appendU32Le(out, guid.a);
  appendU32Le(out, guid.b);
  appendU32Le(out, guid.c);
  appendU32Le(out, guid.d);
  appendU32Le(out, wsPort);
  out.push_back(isReady ? 1 : 0);
  appendI32Le(out, static_cast<int32_t>(asciiName.size() + 1));
  out.insert(out.end(), asciiName.begin(), asciiName.end());
  out.push_back(0);
  return out;
}

std::vector<uint8_t> buildProtocolMessage(uint8_t direction) {
  nlohmann::json j;
  j["Direction"] = direction;

  if (direction == 0) {
    // Complete ToStreamer protocol matching UE 5.8.4 PixelStreamingInputModule + PixelStreamingVCam
    j["IFrameRequest"] = makeProtoEntry(0);
    j["RequestQualityControl"] = makeProtoEntry(1);
    j["FpsRequest"] = makeProtoEntry(2);
    j["AverageBitrateRequest"] = makeProtoEntry(3);
    j["StartStreaming"] = makeProtoEntry(4);
    j["StopStreaming"] = makeProtoEntry(5);
    j["LatencyTest"] = makeProtoEntry(6, {"string"});
    j["RequestInitialSettings"] = makeProtoEntry(7);
    j["TestEcho"] = makeProtoEntry(8, {"string"});

    j["UIInteraction"] = makeProtoEntry(50, {"string"});
    j["Command"] = makeProtoEntry(51, {"string"});
    j["TextboxEntry"] = makeProtoEntry(52, {"string"});

    j["KeyDown"] = makeProtoEntry(60, {"uint8", "uint8"});
    j["KeyUp"] = makeProtoEntry(61, {"uint8"});
    j["KeyPress"] = makeProtoEntry(62, {"uint16"});

    j["MouseEnter"] = makeProtoEntry(70);
    j["MouseLeave"] = makeProtoEntry(71);
    j["MouseDown"] = makeProtoEntry(72, {"uint8", "uint16", "uint16"});
    j["MouseUp"] = makeProtoEntry(73, {"uint8", "uint16", "uint16"});
    j["MouseMove"] = makeProtoEntry(74, {"uint16", "uint16", "uint16", "uint16"});
    j["MouseWheel"] = makeProtoEntry(75, {"int16", "uint16", "uint16"});
    j["MouseDouble"] = makeProtoEntry(76, {"uint8", "uint16", "uint16"});

    j["TouchStart"] = makeProtoEntry(80, {"uint8", "uint16", "uint16", "uint8", "uint8", "uint8"});
    j["TouchEnd"] = makeProtoEntry(81, {"uint8", "uint16", "uint16", "uint8", "uint8", "uint8"});
    j["TouchMove"] = makeProtoEntry(82, {"uint8", "uint16", "uint16", "uint8", "uint8", "uint8"});

    j["GamepadButtonPressed"] = makeProtoEntry(90, {"uint8", "uint8", "uint8"});
    j["GamepadButtonReleased"] = makeProtoEntry(91, {"uint8", "uint8", "uint8"});
    j["GamepadAnalog"] = makeProtoEntry(92, {"uint8", "uint8", "double"});
    j["GamepadConnected"] = makeProtoEntry(93);
    j["GamepadDisconnected"] = makeProtoEntry(94, {"uint8"});

    {
      nlohmann::json s = nlohmann::json::array();
      appendRepeatedField(s, "float", 16);
      s.push_back("double");
      j["ARKitTransform"] = nlohmann::json{{"id", 100}, {"structure", std::move(s)}};
    }
    j["VCamStringPromptResponse"] = makeProtoEntry(101, {"int16", "uint8", "string"});

    {
      nlohmann::json s = nlohmann::json::array();
      appendRepeatedField(s, "float", 80);
      j["XREyeViews"] = nlohmann::json{{"id", 109}, {"structure", std::move(s)}};
    }
    {
      nlohmann::json s = nlohmann::json::array();
      appendRepeatedField(s, "float", 16);
      j["XRHMDTransform"] = nlohmann::json{{"id", 110}, {"structure", std::move(s)}};
    }
    {
      nlohmann::json s = nlohmann::json::array();
      appendRepeatedField(s, "float", 16);
      s.push_back("uint8");
      j["XRControllerTransform"] = nlohmann::json{{"id", 111}, {"structure", std::move(s)}};
    }
    j["XRButtonPressed"] = makeProtoEntry(112, {"uint8", "uint8", "uint8", "double"});
    j["XRButtonTouched"] = makeProtoEntry(113, {"uint8", "uint8", "uint8"});
    j["XRButtonReleased"] = makeProtoEntry(114, {"uint8", "uint8", "uint8"});
    j["XRAnalog"] = makeProtoEntry(115, {"uint8", "uint8", "double"});
    j["XRSystem"] = makeProtoEntry(116, {"uint8"});
    j["XRButtonTouchReleased"] = makeProtoEntry(117, {"uint8", "uint8", "uint8"});
  } else {
    // Complete FromStreamer protocol (all structures empty per PixelStreamingInputModule.cpp)
    j["QualityControlOwnership"] = makeProtoEntry(0);
    j["Response"] = makeProtoEntry(1);
    j["Command"] = makeProtoEntry(2);
    j["FreezeFrame"] = makeProtoEntry(3);
    j["UnfreezeFrame"] = makeProtoEntry(4);
    j["VideoEncoderAvgQP"] = makeProtoEntry(5);
    j["LatencyTest"] = makeProtoEntry(6);
    j["InitialSettings"] = makeProtoEntry(7);
    j["FileExtension"] = makeProtoEntry(8);
    j["FileMimeType"] = makeProtoEntry(9);
    j["FileContents"] = makeProtoEntry(10);
    j["TestEcho"] = makeProtoEntry(11);
    j["InputControlOwnership"] = makeProtoEntry(12);
    j["GamepadResponse"] = makeProtoEntry(13);
    j["Protocol"] = makeProtoEntry(255);
  }

  return buildRawUtf16Packet(msg_id::kProtocol, j.dump());
}

std::vector<uint8_t> buildInitialSettingsMessage(const InitialSettingsConfig& cfg) {
  nlohmann::json j = {
      {"PixelStreaming",
       {
           {"AllowPixelStreamingCommands", cfg.allowPixelStreamingCommands},
           {"DisableLatencyTest", cfg.disableLatencyTest},
       }},
      {"Encoder",
       {
           {"TargetBitrate", cfg.targetBitrateBps},
           {"MaxBitrate", cfg.maxBitrateBps},
           {"MinQP", 0},
           {"MaxQP", 51},
           {"RateControl", "CBR"},
           {"FillerData", 1},
           {"MultiPass", "FULL"},
       }},
      {"WebRTC",
       {
           {"DegradationPref", "MAINTAIN_FRAMERATE"},
           {"FPS", cfg.fps},
           {"MinBitrate", cfg.minWebRtcBitrateBps},
           {"MaxBitrate", cfg.maxWebRtcBitrateBps},
           {"LowQP", 25},
           {"HighQP", 37},
       }},
      {"ConfigOptions", nlohmann::json::object()},
  };
  return buildRawUtf16Packet(msg_id::kInitialSettings, j.dump());
}

std::vector<uint8_t> buildInputControlOwnership(bool owned) {
  return {msg_id::kInputControlOwnership, static_cast<uint8_t>(owned ? 1 : 0)};
}

std::vector<uint8_t> buildQualityControlOwnership(bool owned) {
  return {msg_id::kQualityControlOwnership, static_cast<uint8_t>(owned ? 1 : 0)};
}

std::vector<uint8_t> buildGrantTransformControlCommand(bool hasControl) {
  nlohmann::json j = {
      {"command", "VCamGrantTransformControl"},
      {"hasControl", hasControl},
  };
  return buildRawUtf16Packet(msg_id::kCommandOut, j.dump());
}

std::vector<uint8_t> buildStringPromptCommand(int16_t requestId,
                                              std::string_view promptTitle,
                                              std::string_view defaultValue) {
  nlohmann::json j = {
      {"command", "stringPrompt"},
      {"defaultValue", defaultValue},
      {"promptTitle", promptTitle},
      {"requestId", requestId},
  };
  return buildRawUtf16Packet(msg_id::kCommandOut, j.dump());
}

std::vector<uint8_t> buildResponseArkCountMessage(uint64_t count) {
  return buildRawUtf16Packet(msg_id::kResponse, std::to_string(count));
}

std::vector<uint8_t> buildLatencyTestReply(double receiptTimeMs, double transmissionTimeMs) {
  nlohmann::json j = {
      {"ReceiptTimeMs", receiptTimeMs},
      {"EncodeMs", "Pixel Streaming stats are disabled"},
      {"CaptureToSendMs", "Pixel Streaming stats are disabled"},
      {"TransmissionTimeMs", transmissionTimeMs},
  };
  return buildRawUtf16Packet(msg_id::kLatencyTestOut, j.dump());
}

std::optional<ArKitTransformPacket> parseArKitTransform(std::span<const uint8_t> msg) noexcept {
  if (msg.size() != 73 || msg[0] != msg_id::kArKitTransform) {
    return std::nullopt;
  }

  ArKitTransformPacket pkt{};
  for (size_t r = 0; r < 4; ++r) {
    for (size_t c = 0; c < 4; ++c) {
      pkt.matrix.m[r][c] = readLe<float>(msg, 1 + 4 * (4 * r + c));
    }
  }
  pkt.timestampSec = readLe<double>(msg, 65);
  return pkt;
}

std::optional<std::string> parseCommandMessage(std::span<const uint8_t> msg) {
  if (msg.size() < 3 || msg[0] != msg_id::kCommandIn) {
    return std::nullopt;
  }
  // Unconditionally skip the 2 bytes following ID 51 (matches UE Mid(1) after ID strip).
  const size_t bodyLen = (msg.size() - 3) & ~size_t{1};
  return decodeUtf16LeToUtf8(msg.subspan(3, bodyLen));
}

std::optional<ResolutionCommand> extractResolutionCommand(const nlohmann::json& j) {
  const auto w = jsonToInt(findJsonPathCaseInsensitive(j, {"Resolution", "Width"}));
  const auto h = jsonToInt(findJsonPathCaseInsensitive(j, {"Resolution", "Height"}));
  if (!w.has_value() || !h.has_value() || *w <= 0 || *h <= 0) {
    return std::nullopt;
  }
  return ResolutionCommand{*w, *h};
}

std::optional<TransformControlRequest> extractTransformControlRequest(const nlohmann::json& j) {
  const auto force =
      jsonToBool(findJsonPathCaseInsensitive(j, {"VCamRequestTransformControl", "Force"}));
  if (!force.has_value()) {
    return std::nullopt;
  }
  return TransformControlRequest{*force};
}

std::optional<StringPromptResponse> parseStringPromptResponse(std::span<const uint8_t> msg) {
  if (msg.size() < 6 || msg[0] != msg_id::kVCamStringPromptResponse) {
    return std::nullopt;
  }
  const int16_t requestId = readLe<int16_t>(msg, 1);
  const uint8_t cancelled = msg[3];
  const uint16_t byteCount = readLe<uint16_t>(msg, 4);
  if (6u + byteCount > msg.size()) {
    return std::nullopt;
  }
  StringPromptResponse resp{};
  resp.requestId = requestId;
  resp.cancelled = (cancelled != 0);
  resp.text = decodeUtf16LeToUtf8(msg.subspan(6, byteCount));
  return resp;
}

std::optional<TouchMessage> parseTouchMessage(std::span<const uint8_t> msg) {
  if (msg.size() < 2) {
    return std::nullopt;
  }
  const uint8_t id = msg[0];
  if (id != msg_id::kTouchStart && id != msg_id::kTouchEnd && id != msg_id::kTouchMove) {
    return std::nullopt;
  }

  const uint8_t count = msg[1];
  if (msg.size() < 2u + 7u * static_cast<size_t>(count)) {
    return std::nullopt;
  }

  TouchMessage out{};
  out.kind = static_cast<TouchEventKind>(id);
  out.points.reserve(count);

  for (size_t i = 0; i < count; ++i) {
    const size_t base = 2 + 7 * i;
    TouchPoint pt{};
    pt.rawX = readLe<uint16_t>(msg, base + 0);
    pt.rawY = readLe<uint16_t>(msg, base + 2);
    pt.fingerId = msg[base + 4];
    pt.rawForce = msg[base + 5];
    pt.valid = (msg[base + 6] != 0);
    pt.normX = static_cast<float>(pt.rawX) / 65535.0f;
    pt.normY = static_cast<float>(pt.rawY) / 65535.0f;
    pt.normForce = static_cast<float>(pt.rawForce) / 255.0f;
    out.points.push_back(pt);
  }
  return out;
}

std::optional<IceCandidateData> parseInboundIceCandidate(const nlohmann::json& j) {
  if (!j.is_object()) {
    return std::nullopt;
  }

  const nlohmann::json* obj = &j;
  if (const auto* inner = j.contains("candidate") ? &j.at("candidate") : nullptr;
      inner != nullptr && inner->is_object()) {
    obj = inner;
  }

  if (!obj->contains("candidate") || !obj->at("candidate").is_string()) {
    return std::nullopt;
  }

  IceCandidateData out{};
  out.candidate = obj->at("candidate").get<std::string>();
  if (obj->contains("sdpMid") && obj->at("sdpMid").is_string()) {
    out.sdpMid = obj->at("sdpMid").get<std::string>();
  }

  const nlohmann::json* mline = nullptr;
  if (obj->contains("sdpMLineIndex")) {
    mline = &obj->at("sdpMLineIndex");
  } else if (obj->contains("sdpMlineIndex")) {
    mline = &obj->at("sdpMlineIndex");
  }
  if (const auto parsed = jsonToInt(mline); parsed.has_value()) {
    out.sdpMLineIndex = *parsed;
  } else {
    return std::nullopt;
  }

  return out;
}

nlohmann::json buildOutboundIceCandidate(std::string_view candidate,
                                         std::string_view sdpMid,
                                         int sdpMLineIndex) {
  return nlohmann::json{
      {"type", "iceCandidate"},
      {"candidate",
       {
           {"candidate", candidate},
           {"sdpMid", sdpMid},
           {"sdpMLineIndex", sdpMLineIndex},
       }},
  };
}

} // namespace vcam
