#include "vcam/d3d11_hud_compositor.hpp"
#include <d3dcompiler.h>

namespace vcam {
namespace {
constexpr char shader[] = R"(
struct Vertex { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
Vertex vs(uint id : SV_VertexID) {
  Vertex v;
  v.uv = float2((id << 1) & 2, id & 2);
  v.pos = float4(v.uv * float2(2,-2) + float2(-1,1), 0, 1);
  return v;
}
Texture2D videoTex : register(t0);
Texture2D hudTex : register(t1);
SamplerState linearSampler : register(s0);
float4 ps(Vertex v) : SV_Target {
  float4 video = videoTex.Sample(linearSampler, v.uv);
  float4 hud = hudTex.Sample(linearSampler, v.uv);
  return float4(saturate(hud.rgb + video.rgb * (1.0 - hud.a)), 1.0);
}
)";
}

bool D3D11HudCompositor::initialize(ID3D11Device* device, ID3D11DeviceContext* context) {
  shutdown();
  if (!device || !context) {
    return false;
  }
  device_ = device;
  context_ = context;
  Ptr<ID3DBlob> vertex, pixel;
  D3D11_SAMPLER_DESC sampler{};
  sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
  sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
  sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
  if (FAILED(D3DCompile(shader, sizeof(shader), nullptr, nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vertex,
                        nullptr)) ||
      FAILED(D3DCompile(shader, sizeof(shader), nullptr, nullptr, nullptr, "ps", "ps_5_0", 0, 0, &pixel,
                        nullptr)) ||
      FAILED(
          device->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, &vs_)) ||
      FAILED(device->CreatePixelShader(pixel->GetBufferPointer(), pixel->GetBufferSize(), nullptr, &ps_)) ||
      FAILED(device->CreateSamplerState(&sampler, &sampler_))) {
    shutdown();
    return false;
  }
  return true;
}

void D3D11HudCompositor::shutdown() { *this = D3D11HudCompositor{}; }

bool D3D11HudCompositor::ensureTexture(Ptr<ID3D11Texture2D>& texture, UINT width, UINT height, UINT flags) {
  D3D11_TEXTURE2D_DESC desc{};
  if (texture) {
    texture->GetDesc(&desc);
    if (desc.Width == width && desc.Height == height) {
      return true;
    }
  }
  desc.Width = width;
  desc.Height = height;
  desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
  desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  desc.BindFlags = flags;
  return SUCCEEDED(device_->CreateTexture2D(&desc, nullptr, texture.ReleaseAndGetAddressOf()));
}

bool D3D11HudCompositor::bindableInput(Input& input, ID3D11Texture2D* texture) {
  if (input.texture.Get() == texture && input.srv) {
    return true;
  }
  input = {};
  if (FAILED(device_->CreateShaderResourceView(texture, nullptr, &input.srv))) {
    return false;
  }
  input.texture = texture;
  return true;
}

std::optional<BgraFrame> D3D11HudCompositor::composite(const BgraFrame& frame, ID3D11Texture2D* hud,
                                                       uint32_t width, uint32_t height) {
  if (!hud) {
    return frame;
  }
  if (!device_ || !width || !height || !frame.width || !frame.height) {
    return {};
  }

  auto* video = frame.gpuTexture.Get();
  D3D11_TEXTURE2D_DESC desc{};
  if (video) {
    Ptr<ID3D11Device> owner;
    video->GetDevice(&owner);
    video->GetDesc(&desc);
    if (owner != device_ || desc.Width != frame.width || desc.Height != frame.height ||
        desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM || desc.SampleDesc.Count != 1 || desc.ArraySize != 1 ||
        desc.MipLevels != 1) {
      return {};
    }
  }
  if (!video || !(desc.BindFlags & D3D11_BIND_SHADER_RESOURCE)) {
    if (!ensureTexture(uploadTex_, frame.width, frame.height, D3D11_BIND_SHADER_RESOURCE)) {
      return {};
    }
    if (video) {
      context_->CopyResource(uploadTex_.Get(), video);
    } else {
      if (!frame.cpuBgraData || frame.cpuStrideBytes < 4ull * frame.width) {
        return {};
      }
      context_->UpdateSubresource(uploadTex_.Get(), 0, nullptr, frame.cpuBgraData, frame.cpuStrideBytes, 0);
    }
    video = uploadTex_.Get();
  }
  if (!bindableInput(video_, video) || !bindableInput(hud_, hud)) {
    return {};
  }

  auto* oldOutput = outputTex_.Get();
  if (!ensureTexture(outputTex_, width, height, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE)) {
    return {};
  }
  if (outputTex_.Get() != oldOutput || !outputView_) {
    if (FAILED(device_->CreateRenderTargetView(outputTex_.Get(), nullptr,
                                               outputView_.ReleaseAndGetAddressOf()))) {
      return {};
    }
  }

  D3D11_VIEWPORT viewport{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
  ID3D11ShaderResourceView* inputs[]{video_.srv.Get(), hud_.srv.Get()};
  context_->IASetInputLayout(nullptr);
  context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  context_->VSSetShader(vs_.Get(), nullptr, 0);
  context_->PSSetShader(ps_.Get(), nullptr, 0);
  context_->PSSetSamplers(0, 1, sampler_.GetAddressOf());
  context_->PSSetShaderResources(0, 2, inputs);
  context_->RSSetViewports(1, &viewport);
  context_->RSSetState(nullptr);
  context_->OMSetBlendState(nullptr, nullptr, UINT_MAX);
  context_->OMSetRenderTargets(1, outputView_.GetAddressOf(), nullptr);
  context_->Draw(3, 0);
  ID3D11ShaderResourceView* empty[2]{};
  context_->PSSetShaderResources(0, 2, empty);
  context_->OMSetRenderTargets(0, nullptr, nullptr);
  return BgraFrame{width, height, frame.frameIndex, outputTex_};
}

} // namespace vcam
