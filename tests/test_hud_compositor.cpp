#include "hud_test_pixels.hpp"
#include "vcam/d3d11_hud_compositor.hpp"
#include "vcam/mf_h264_encoder.hpp"
#include <array>
#include <iostream>
#include <set>

namespace {
using hud_test::require;
using Microsoft::WRL::ComPtr;

ComPtr<ID3D11Texture2D> texture(ID3D11Device* device, UINT bind, const uint32_t* pixels) {
  D3D11_TEXTURE2D_DESC d{};
  d.Width = d.Height = 2;
  d.ArraySize = d.MipLevels = d.SampleDesc.Count = 1;
  d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  d.BindFlags = bind;
  D3D11_SUBRESOURCE_DATA data{pixels, 8, 0};
  ComPtr<ID3D11Texture2D> tex;
  require(SUCCEEDED(device->CreateTexture2D(&d, &data, &tex)), "Create pixel fixture");
  return tex;
}

void checkEncoder(const vcam::BgraFrame& frame, ID3D11Device* device, vcam::EncoderBackend backend) {
  vcam::MfH264Encoder encoder;
  vcam::EncoderConfig cfg{};
  cfg.backend = backend;
  cfg.width = frame.width;
  cfg.height = frame.height;
  require(encoder.initialize(cfg, device), "Initialize MFT");
  std::vector<vcam::EncodedAccessUnit> units;
  for (int i = 0; i < 12; ++i) {
    if (auto au = encoder.encodeFrame(frame, i * 166667LL, i == 0)) {
      units.push_back(std::move(*au));
    }
  }
  for (auto& au : encoder.drain()) {
    units.push_back(std::move(au));
  }
  require(!units.empty(), "Expected encoded output from GPU-only frame");
  std::set<uint8_t> types;
  for (const auto& nal : vcam::parseAnnexBNalus(units.front().annexBData)) {
    types.insert(nal.nalType);
  }
  require(types.contains(7) && types.contains(8) && types.contains(5), "Expected Annex-B SPS, PPS, IDR");
  const auto stats = encoder.inputStats();
  if (stats.sameDeviceHardware) {
    require(stats.textureReadbacks == 0, "Same-device hardware MFT read back composited frames");
  } else if (!encoder.isHardwareAccelerated()) {
    require(stats.textureReadbacks == 12, "Software MFT must stage GPU-only frames");
  }
  std::cout << encoder.selectedEncoderName() << " produced SPS/PPS/IDR, texture readbacks = "
            << stats.textureReadbacks << '\n';
}
} // namespace

int main() try {
  vcam::TestPatternSource source;
  require(source.initialize(640, 360), "Initialize D3D11 hardware or WARP");
  vcam::D3D11HudCompositor compositor;
  require(compositor.initialize(source.device(), source.context()), "Initialize compositor");
  const std::array<uint32_t, 4> video{0xff406080, 0xff123456, 0xffabcdef, 0xff345678};
  const std::array<uint32_t, 4> overlay{0x80402010, 0, 0, 0};
  auto hud = texture(source.device(), D3D11_BIND_SHADER_RESOURCE, overlay.data());
  std::vector<uint32_t> expected{0xff605050, video[1], video[2], video[3]};
  vcam::BgraFrame frame{2, 2, 17};
  const std::array<uint32_t, 6> padded{video[0], video[1], 0, video[2], video[3], 0};
  for (int mode = 0; mode < 3; ++mode) {
    if (mode < 2) {
      frame.gpuTexture = texture(source.device(), mode == 0 ? D3D11_BIND_SHADER_RESOURCE : 0, video.data());
    } else {
      frame.gpuTexture.Reset();
      frame.cpuBgraData = reinterpret_cast<const uint8_t*>(padded.data());
      frame.cpuStrideBytes = 12;
    }
    const auto pass = compositor.composite(frame, nullptr, 512, 512);
    require(pass && pass->gpuTexture == frame.gpuTexture && pass->cpuBgraData == frame.cpuBgraData &&
                pass->width == 2 && pass->height == 2,
            "Null HUD passthrough");
    auto out = compositor.composite(frame, hud.Get(), 2, 2);
    require(out && out->frameIndex == 17 && !out->cpuBgraData && out->gpuTexture, "GPU-only output");
    require(hud_test::readPixels(source.device(), source.context(), out->gpuTexture.Get()) == expected,
            "Premultiplied source-over or transparent pixel mismatch");
  }

  auto pattern = source.nextFrame();
  auto out = compositor.composite(pattern, hud.Get(), 640, 360);
  require(out && out->width == 640 && out->height == 360, "Scale 2x2 HUD onto pattern");
  auto resized = compositor.composite(pattern, hud.Get(), 800, 480);
  require(resized && resized->width == 800 && resized->height == 480 &&
              resized->gpuTexture != out->gpuTexture,
          "Resize output while video and HUD remain different sizes");
  auto reused = compositor.composite(pattern, hud.Get(), 800, 480);
  require(reused && reused->gpuTexture == resized->gpuTexture, "Reuse output at same dimensions");
  checkEncoder(*out, source.device(), vcam::EncoderBackend::Auto);
  checkEncoder(*out, source.device(), vcam::EncoderBackend::Software);
  return 0;
} catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 1;
}
