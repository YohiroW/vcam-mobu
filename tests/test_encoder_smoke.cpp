#include "vcam/mf_h264_encoder.hpp"
#include "vcam/test_pattern_source.hpp"

#include <chrono>
#include <cstdlib>
#include <format>
#include <iostream>
#include <string_view>
#include <vector>

namespace {

struct NalStats {
  bool hasSps{false};
  bool hasPps{false};
  bool hasIdr{false};
};

NalStats inspectNals(const std::vector<uint8_t>& annexB) {
  NalStats st{};
  for (const auto& n : vcam::parseAnnexBNalus(annexB)) {
    if (n.nalType == 7) {
      st.hasSps = true;
    } else if (n.nalType == 8) {
      st.hasPps = true;
    } else if (n.nalType == 5) {
      st.hasIdr = true;
    }
  }
  return st;
}

} // namespace

int main(int argc, char** argv) {
  vcam::EncoderBackend backend = vcam::EncoderBackend::Auto;

  for (int i = 1; i < argc; ++i) {
    const std::string_view arg(argv[i]);
    if (arg == "--encoder" && i + 1 < argc) {
      const auto parsed = vcam::parseEncoderBackend(argv[++i]);
      if (!parsed.has_value()) {
        std::cerr << "Invalid --encoder argument\n";
        return 2;
      }
      backend = *parsed;
    }
  }

  vcam::TestPatternSource source;
  if (!source.initialize(1280, 720)) {
    std::cerr << "Failed to initialize TestPatternSource\n";
    return 1;
  }

  vcam::MfH264Encoder encoder;
  vcam::EncoderConfig cfg{};
  cfg.width = 1280;
  cfg.height = 720;
  cfg.fps = 60;
  cfg.bitrateBps = 10'000'000;
  cfg.backend = backend;

  if (!encoder.initialize(cfg, source.device())) {
    std::cerr << std::format("Encoder init failed ({}): {}\n",
                             vcam::encoderBackendName(backend), encoder.lastError());
    return 1;
  }

  std::cout << std::format("[Smoke] Selected MFT: '{}' (hw={}, async={})\n",
                           encoder.selectedEncoderName(), encoder.isHardwareAccelerated(),
                           encoder.isAsyncMft());

  constexpr int64_t kFrameDurHns = 10'000'000LL / 60LL;
  std::vector<vcam::EncodedAccessUnit> phase1Units;
  double totalEncodeMs = 0.0;

  for (int i = 0; i < 30; ++i) {
    const auto frame = source.nextFrame();
    const bool forceIdr = (i == 0 || i == 15);
    const auto t0 = std::chrono::steady_clock::now();
    auto au = encoder.encodeFrame(frame, i * kFrameDurHns, forceIdr);
    const auto t1 = std::chrono::steady_clock::now();
    totalEncodeMs += std::chrono::duration<double, std::milli>(t1 - t0).count();
    if (au.has_value()) {
      phase1Units.push_back(std::move(*au));
    }
  }
  for (auto& au : encoder.drain()) {
    phase1Units.push_back(std::move(au));
  }

  if (phase1Units.size() < 30) {
    std::cerr << std::format("Expected >= 30 access units at 1280x720, got {}\n",
                             phase1Units.size());
    return 1;
  }

  const NalStats firstNals = inspectNals(phase1Units.front().annexBData);
  if (!firstNals.hasSps || !firstNals.hasPps || !firstNals.hasIdr) {
    std::cerr << std::format("First 720p AU missing SPS/PPS/IDR (sps={}, pps={}, idr={})\n",
                             firstNals.hasSps, firstNals.hasPps, firstNals.hasIdr);
    return 1;
  }

  int keyframeCount = 0;
  for (const auto& au : phase1Units) {
    const auto st = inspectNals(au.annexBData);
    if (st.hasIdr) {
      if (!st.hasSps || !st.hasPps) {
        std::cerr << "An IDR access unit lacked prepended SPS/PPS\n";
        return 1;
      }
      ++keyframeCount;
    }
  }
  if (keyframeCount < 2) {
    std::cerr << std::format("Expected >= 2 IDR keyframes (initial + forced), got {}\n",
                             keyframeCount);
    return 1;
  }

  // Dynamic resolution reconfigure to 1920x1080
  if (!source.resize(1920, 1080)) {
    std::cerr << "TestPatternSource::resize(1920, 1080) failed\n";
    return 1;
  }
  if (!encoder.reconfigure(1920, 1080, 60, 10'000'000)) {
    std::cerr << std::format("Encoder reconfigure(1920x1080) failed: {}\n", encoder.lastError());
    return 1;
  }

  std::vector<vcam::EncodedAccessUnit> phase2Units;
  for (int i = 0; i < 15; ++i) {
    const auto frame = source.nextFrame();
    const auto t0 = std::chrono::steady_clock::now();
    auto au = encoder.encodeFrame(frame, (30 + i) * kFrameDurHns, i == 0);
    const auto t1 = std::chrono::steady_clock::now();
    totalEncodeMs += std::chrono::duration<double, std::milli>(t1 - t0).count();
    if (au.has_value()) {
      phase2Units.push_back(std::move(*au));
    }
  }
  for (auto& au : encoder.drain()) {
    phase2Units.push_back(std::move(au));
  }

  if (phase2Units.size() < 15) {
    std::cerr << std::format("Expected >= 15 access units at 1920x1080, got {}\n",
                             phase2Units.size());
    return 1;
  }

  const NalStats reconfNals = inspectNals(phase2Units.front().annexBData);
  if (!reconfNals.hasSps || !reconfNals.hasPps || !reconfNals.hasIdr) {
    std::cerr << std::format("Post-reconfigure AU missing SPS/PPS/IDR (sps={}, pps={}, idr={})\n",
                             reconfNals.hasSps, reconfNals.hasPps, reconfNals.hasIdr);
    return 1;
  }

  const double avgMs = totalEncodeMs / 45.0;
  std::cout << std::format(
      "[Smoke] PASS ({}): 720p_AUs={}, keyframes_720p={}, 1080p_AUs={}, avg_encode={:.2f} ms/frame\n",
      encoder.selectedEncoderName(), phase1Units.size(), keyframeCount, phase2Units.size(), avgMs);
  return 0;
}
