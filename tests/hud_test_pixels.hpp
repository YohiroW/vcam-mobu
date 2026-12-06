#pragma once

#include <d3d11.h>
#include <wrl/client.h>
#include <vector>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <chrono>
#include <thread>

namespace hud_test {
template <class F> bool eventually(F condition, std::chrono::milliseconds timeout = std::chrono::seconds(12)) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  do {
    if (condition()) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  } while (std::chrono::steady_clock::now() < deadline);
  return condition();
}

inline void require(bool ok, const char* what) {
  if (!ok) {
    throw std::runtime_error(what);
  }
}

inline std::vector<uint32_t> readPixels(ID3D11Device* device, ID3D11DeviceContext* context,
                                        ID3D11Texture2D* texture) {
  D3D11_TEXTURE2D_DESC desc{};
  texture->GetDesc(&desc);
  desc.Usage = D3D11_USAGE_STAGING;
  desc.BindFlags = desc.MiscFlags = 0;
  desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
  require(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &staging)), "Create staging texture");
  context->CopyResource(staging.Get(), texture);
  std::vector<uint32_t> pixels(size_t(desc.Width) * desc.Height);
  D3D11_MAPPED_SUBRESOURCE mapped{};
  require(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)), "Map staging texture");
  for (UINT y = 0; y < desc.Height; ++y) {
    const auto* row = static_cast<const uint8_t*>(mapped.pData) + size_t(y) * mapped.RowPitch;
    std::memcpy(pixels.data() + size_t(y) * desc.Width, row, size_t(desc.Width) * 4);
  }
  context->Unmap(staging.Get(), 0);
  return pixels;
}
} // namespace hud_test
