#pragma once
#include "vcam/protocol.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <functional>
#include <memory>

namespace vcam {

struct HudRendererConfig {
  uint32_t width{}, height{}, fps{};
  std::string hudDir, urlOverride, subprocessPath;
};
struct HudTextureFrame {
  Microsoft::WRL::ComPtr<ID3D11Texture2D> gpuTexture;
  uint32_t width{}, height{};
  uint64_t generation{};
};
class IHudRenderer {
public:
  using Callback = std::function<void(const std::string&)>;
  virtual ~IHudRenderer() = default;
  virtual bool initialize(const HudRendererConfig& cfg, ID3D11Device* device, ID3D11DeviceContext* context,
                          Callback onHudMessage, Callback onLog) = 0;
  virtual void shutdown() = 0;
  virtual void resize(uint32_t width, uint32_t height) = 0;
  virtual void sendTouch(const TouchMessage& touch) = 0;
  virtual void cancelAllTouches() = 0;
  virtual void postHostMessageJson(std::string_view rawJson) = 0;
  virtual HudTextureFrame latestFrame() const = 0;
  virtual bool isReady() const noexcept = 0;
};

std::unique_ptr<IHudRenderer> createCefHudRenderer();
// Call on the initialization thread, after closing all HUD renderers.
void shutdownHudRuntime();

} // namespace vcam
