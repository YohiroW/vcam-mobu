#pragma once

#include "vcam/shared_frame_ipc.hpp"
#include <cstdint>
#include <d3d11.h>
#include <vector>
#include <wrl/client.h>

namespace vcam {

/// Clamps dimension to an even integer in [320, 3840].
uint32_t clampEvenDimension(uint32_t v) noexcept;

/// Generates a 60fps animated SMPTE-style test pattern on a D3D11 BGRA texture
/// (plus an accompanying CPU BGRA view to avoid GPU->CPU readback on software/cross-GPU encoders).
class TestPatternSource {
public:
  TestPatternSource() = default;
  ~TestPatternSource() = default;

  TestPatternSource(const TestPatternSource&) = delete;
  TestPatternSource& operator=(const TestPatternSource&) = delete;

  bool initialize(uint32_t width, uint32_t height);
  bool resize(uint32_t width, uint32_t height);

  BgraFrame nextFrame();

  ID3D11Device* device() const noexcept { return device_.Get(); }
  ID3D11DeviceContext* context() const noexcept { return context_.Get(); }
  uint32_t width() const noexcept { return width_; }
  uint32_t height() const noexcept { return height_; }

private:
  bool allocateTextures(uint32_t width, uint32_t height);
  void buildStaticBackdrop();
  void renderPatternToCpuBuffer(uint64_t frameIdx);

  Microsoft::WRL::ComPtr<ID3D11Device> device_;
  Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> stagingTexture_;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> gpuTexture_;

  uint32_t width_{1280};
  uint32_t height_{720};
  uint64_t frameIndex_{0};

  std::vector<uint8_t> staticBackdrop_;
  std::vector<uint8_t> scratchFrame_;
};

} // namespace vcam
