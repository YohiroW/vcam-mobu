#include "vcam/test_pattern_source.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <string>

namespace vcam {
namespace {

constexpr std::array<uint32_t, 7> kSmpteColorsBgra = {
    0xFFC0C0C0u, // Light Gray
    0xFFC0C000u, // Yellow
    0xFF00C0C0u, // Cyan
    0xFF00C000u, // Green
    0xFFC000C0u, // Magenta
    0xFFC00000u, // Red
    0xFF0000C0u, // Blue
};

// Minimal 5x7 uppercase/digit bitmap glyphs for crisp on-frame telemetry.
struct Glyph5x7 {
  char ch;
  uint8_t rows[7]; // lowest 5 bits per row (bit 4 = leftmost pixel)
};

constexpr std::array<Glyph5x7, 17> kGlyphs = {{
    {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}},
    {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'2', {0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F}},
    {'3', {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E}},
    {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},
    {'5', {0x1F, 0x10, 0x10, 0x1E, 0x01, 0x01, 0x1E}},
    {'6', {0x0E, 0x10, 0x10, 0x1E, 0x11, 0x11, 0x0E}},
    {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},
    {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x01, 0x0E}},
    {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}},
    {'A', {0x04, 0x0A, 0x11, 0x11, 0x1F, 0x11, 0x11}},
    {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},
    {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
    {'x', {0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11}},
    {' ', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}},
}};

const uint8_t* findGlyph(char ch) noexcept {
  for (const auto& g : kGlyphs) {
    if (g.ch == ch) {
      return g.rows;
    }
  }
  return kGlyphs.back().rows;
}

void drawRectBgra(uint8_t* buf,
                  uint32_t w,
                  uint32_t h,
                  uint32_t x0,
                  uint32_t y0,
                  uint32_t rw,
                  uint32_t rh,
                  uint32_t color) noexcept {
  const uint32_t x1 = std::min(w, x0 + rw);
  const uint32_t y1 = std::min(h, y0 + rh);
  for (uint32_t y = y0; y < y1; ++y) {
    uint32_t* row = reinterpret_cast<uint32_t*>(buf + static_cast<size_t>(y) * w * 4);
    for (uint32_t x = x0; x < x1; ++x) {
      row[x] = color;
    }
  }
}

void drawTextBgra(uint8_t* buf,
                  uint32_t w,
                  uint32_t h,
                  uint32_t x0,
                  uint32_t y0,
                  uint32_t scale,
                  std::string_view text,
                  uint32_t fgColor) noexcept {
  uint32_t cursorX = x0;
  for (char ch : text) {
    const uint8_t* rows = findGlyph(ch);
    for (uint32_t ry = 0; ry < 7; ++ry) {
      const uint8_t bits = rows[ry];
      for (uint32_t rx = 0; rx < 5; ++rx) {
        if ((bits & (1u << (4u - rx))) != 0u) {
          drawRectBgra(buf, w, h, cursorX + rx * scale, y0 + ry * scale, scale, scale, fgColor);
        }
      }
    }
    cursorX += 6 * scale;
  }
}

} // namespace

uint32_t clampEvenDimension(uint32_t v) noexcept {
  const uint32_t clamped = std::clamp(v, 320u, 3840u);
  return clamped & ~1u;
}

bool TestPatternSource::initialize(uint32_t width, uint32_t height) {
  width_ = clampEvenDimension(width);
  height_ = clampEvenDimension(height);

  constexpr D3D_FEATURE_LEVEL levels[] = {
      D3D_FEATURE_LEVEL_11_1,
      D3D_FEATURE_LEVEL_11_0,
  };

  UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
  HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 2,
                                 D3D11_SDK_VERSION, &device_, nullptr, &context_);
  if (FAILED(hr)) {
    flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 2,
                           D3D11_SDK_VERSION, &device_, nullptr, &context_);
  }
  if (FAILED(hr)) {
    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                           levels, 2, D3D11_SDK_VERSION, &device_, nullptr, &context_);
  }
  if (FAILED(hr)) {
    return false;
  }

  Microsoft::WRL::ComPtr<ID3D10Multithread> mt;
  if (SUCCEEDED(device_.As(&mt)) && mt) {
    mt->SetMultithreadProtected(TRUE);
  }

  frameIndex_ = 0;
  return allocateTextures(width_, height_);
}

bool TestPatternSource::resize(uint32_t width, uint32_t height) {
  const uint32_t w = clampEvenDimension(width);
  const uint32_t h = clampEvenDimension(height);
  if (w == width_ && h == height_ && gpuTexture_) {
    return true;
  }
  width_ = w;
  height_ = h;
  return allocateTextures(width_, height_);
}

bool TestPatternSource::allocateTextures(uint32_t width, uint32_t height) {
  D3D11_TEXTURE2D_DESC gpuDesc{};
  gpuDesc.Width = width;
  gpuDesc.Height = height;
  gpuDesc.MipLevels = 1;
  gpuDesc.ArraySize = 1;
  gpuDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  gpuDesc.SampleDesc.Count = 1;
  gpuDesc.Usage = D3D11_USAGE_DEFAULT;
  gpuDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;

  if (FAILED(device_->CreateTexture2D(&gpuDesc, nullptr, &gpuTexture_))) {
    return false;
  }

  D3D11_TEXTURE2D_DESC stageDesc = gpuDesc;
  stageDesc.Usage = D3D11_USAGE_STAGING;
  stageDesc.BindFlags = 0;
  stageDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

  if (FAILED(device_->CreateTexture2D(&stageDesc, nullptr, &stagingTexture_))) {
    return false;
  }

  const size_t byteCount = static_cast<size_t>(width) * height * 4;
  staticBackdrop_.resize(byteCount);
  scratchFrame_.resize(byteCount);
  buildStaticBackdrop();
  return true;
}

void TestPatternSource::buildStaticBackdrop() {
  const uint32_t barTopEnd = (height_ * 72u) / 100u;
  const uint32_t barCount = static_cast<uint32_t>(kSmpteColorsBgra.size());

  for (uint32_t y = 0; y < height_; ++y) {
    uint32_t* row =
        reinterpret_cast<uint32_t*>(staticBackdrop_.data() + static_cast<size_t>(y) * width_ * 4);
    if (y < barTopEnd) {
      for (uint32_t x = 0; x < width_; ++x) {
        const uint32_t idx = std::min((x * barCount) / width_, barCount - 1u);
        row[x] = kSmpteColorsBgra[idx];
      }
    } else {
      for (uint32_t x = 0; x < width_; ++x) {
        const uint32_t luma = (x * 255u) / std::max(width_ - 1u, 1u);
        row[x] = 0xFF000000u | (luma << 16) | (luma << 8) | luma;
      }
    }
  }

  // Subtle dark center crosshair for camera framing verification.
  const uint32_t cx = width_ / 2;
  const uint32_t cy = height_ / 2;
  drawRectBgra(staticBackdrop_.data(), width_, height_, cx - 24, cy - 1, 48, 3, 0xFF101010u);
  drawRectBgra(staticBackdrop_.data(), width_, height_, cx - 1, cy - 24, 3, 48, 0xFF101010u);
}

void TestPatternSource::renderPatternToCpuBuffer(uint64_t frameIdx) {
  std::memcpy(scratchFrame_.data(), staticBackdrop_.data(), staticBackdrop_.size());

  // Moving high-contrast sweep bar across the frame.
  const uint32_t sweepW = std::max(16u, width_ / 40u);
  const uint32_t sweepX = static_cast<uint32_t>((frameIdx * 10u) % (width_ - sweepW));
  drawRectBgra(scratchFrame_.data(), width_, height_, sweepX, 0, sweepW, height_, 0xFFFFFFFFu);

  // Pulsing green/amber corner indicator for frame-cadence check.
  const uint32_t pulseColor = ((frameIdx / 30u) % 2u == 0u) ? 0xFF00E050u : 0xFF00A0FFu;
  drawRectBgra(scratchFrame_.data(), width_, height_, width_ - 56, 20, 32, 32, pulseColor);

  // Dark banner behind crisp pixel readout.
  const std::string label = std::format("VCAM {}x{} F{:06}", width_, height_, frameIdx % 1000000u);
  const uint32_t scale = (height_ >= 1000u) ? 4u : 3u;
  const uint32_t bannerW = static_cast<uint32_t>(label.size()) * 6u * scale + 24u;
  const uint32_t bannerH = 7u * scale + 20u;
  drawRectBgra(scratchFrame_.data(), width_, height_, 16, 16, bannerW, bannerH, 0xFF181818u);
  drawTextBgra(scratchFrame_.data(), width_, height_, 28, 26, scale, label, 0xFFF0F0F0u);
}

BgraFrame TestPatternSource::nextFrame() {
  const uint64_t idx = frameIndex_++;
  renderPatternToCpuBuffer(idx);

  D3D11_MAPPED_SUBRESOURCE mapped{};
  if (SUCCEEDED(context_->Map(stagingTexture_.Get(), 0, D3D11_MAP_WRITE, 0, &mapped))) {
    const uint32_t rowBytes = width_ * 4;
    if (mapped.RowPitch == rowBytes) {
      std::memcpy(mapped.pData, scratchFrame_.data(), scratchFrame_.size());
    } else {
      auto* dst = static_cast<uint8_t*>(mapped.pData);
      const uint8_t* src = scratchFrame_.data();
      for (uint32_t y = 0; y < height_; ++y) {
        std::memcpy(dst + static_cast<size_t>(y) * mapped.RowPitch,
                    src + static_cast<size_t>(y) * rowBytes, rowBytes);
      }
    }
    context_->Unmap(stagingTexture_.Get(), 0);
    context_->CopyResource(gpuTexture_.Get(), stagingTexture_.Get());
  }

  return BgraFrame{
      .width = width_,
      .height = height_,
      .frameIndex = idx,
      .gpuTexture = gpuTexture_,
      .cpuBgraData = scratchFrame_.data(),
      .cpuStrideBytes = width_ * 4,
  };
}

} // namespace vcam
