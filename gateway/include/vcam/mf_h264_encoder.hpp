#pragma once

#include "vcam/test_pattern_source.hpp"

#include <cstdint>
#include <d3d11.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace vcam {

enum class EncoderBackend {
  Auto,
  Nvenc,
  Amf,
  Qsv,
  Software,
};

std::optional<EncoderBackend> parseEncoderBackend(std::string_view name);
std::string_view encoderBackendName(EncoderBackend b) noexcept;

struct EncoderConfig {
  uint32_t width{1280};
  uint32_t height{720};
  uint32_t fps{60};
  uint32_t bitrateBps{10'000'000};
  EncoderBackend backend{EncoderBackend::Auto};
};

struct EncodedAccessUnit {
  std::vector<uint8_t> annexBData;
  bool isKeyFrame{false};
  int64_t ptsUs{0};
};

struct AnnexBNalUnit {
  size_t startCodeOffset{0};
  size_t nalOffset{0};
  size_t nalSize{0};
  uint8_t nalType{0};
};

struct EncoderInputStats {
  bool sameDeviceHardware{};
  uint64_t textureReadbacks{};
};

/// Parses 3-byte (00 00 01) and 4-byte (00 00 00 01) Annex-B NAL units.
std::vector<AnnexBNalUnit> parseAnnexBNalus(std::span<const uint8_t> bitstream);

/// Cross-vendor Windows Media Foundation H.264 MFT encoder supporting
/// NVIDIA NVENC, AMD AMF, Intel QSV, and Microsoft Software fallback.
class MfH264Encoder {
public:
  MfH264Encoder();
  ~MfH264Encoder();

  MfH264Encoder(const MfH264Encoder&) = delete;
  MfH264Encoder& operator=(const MfH264Encoder&) = delete;

  /// Initializes the encoder. sourceDevice may be nullptr (uses CPU BGRA->NV12 path).
  bool initialize(const EncoderConfig& config, ID3D11Device* sourceDevice = nullptr);

  /// Reconfigures dimensions/fps/bitrate (clamps dimensions to even [320, 3840]).
  bool reconfigure(uint32_t width, uint32_t height, uint32_t fps, uint32_t bitrateBps);

  void shutdown();

  /// Encodes a single BGRA frame. May return std::nullopt while priming an internal frame buffer.
  std::optional<EncodedAccessUnit> encodeFrame(const BgraFrame& frame,
                                               int64_t timestampHns,
                                               bool forceKeyFrame);

  /// Drains any buffered encoded frames at end-of-stream or before shutdown.
  std::vector<EncodedAccessUnit> drain();

  const std::string& selectedEncoderName() const noexcept;
  bool isHardwareAccelerated() const noexcept;
  bool isAsyncMft() const noexcept;
  EncoderInputStats inputStats() const noexcept;
  uint32_t width() const noexcept;
  uint32_t height() const noexcept;
  uint32_t fps() const noexcept;
  const std::string& lastError() const noexcept;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace vcam
