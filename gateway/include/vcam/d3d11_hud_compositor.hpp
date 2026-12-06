#pragma once
#include "vcam/shared_frame_ipc.hpp"
#include <optional>

namespace vcam {

class D3D11HudCompositor {
public:
  bool initialize(ID3D11Device* device, ID3D11DeviceContext* context);
  void shutdown();
  std::optional<BgraFrame> composite(const BgraFrame& videoFrame, ID3D11Texture2D* hudTexture,
                                     uint32_t targetWidth, uint32_t targetHeight);

private:
  template <class T> using Ptr = Microsoft::WRL::ComPtr<T>;
  struct Input {
    Ptr<ID3D11Texture2D> texture;
    Ptr<ID3D11ShaderResourceView> srv;
  };
  bool bindableInput(Input& input, ID3D11Texture2D* texture);
  bool ensureTexture(Ptr<ID3D11Texture2D>& texture, UINT width, UINT height, UINT bindFlags);

  Ptr<ID3D11Device> device_;
  Ptr<ID3D11DeviceContext> context_;
  Ptr<ID3D11VertexShader> vs_;
  Ptr<ID3D11PixelShader> ps_;
  Ptr<ID3D11SamplerState> sampler_;
  Ptr<ID3D11Texture2D> uploadTex_, outputTex_;
  Ptr<ID3D11RenderTargetView> outputView_;
  Input video_, hud_;
};

} // namespace vcam
