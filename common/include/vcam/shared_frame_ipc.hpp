#pragma once

#include <atomic>
#include <cstdint>
#include <d3d11.h>
#include <memory>
#include <span>
#include <string>
#include <wrl/client.h>

namespace vcam {

inline constexpr char kDefaultFrameShm[] = R"(Local\UnrealVCamMobu_FrameCtrl_v1)";
inline constexpr uint32_t kFrameMagic = 0x464D4356u;
inline constexpr uint64_t kStaleFrameMs = 1500;
enum class FrameTransport : uint32_t { None, DxgiSharedHandle, ShmBgraRing };

struct FrameControl {
  uint32_t magic{kFrameMagic}, version{1}, producerPid{}, generation{};
  FrameTransport transportKind{};
  uint32_t width{}, height{}, slotCount{};
  uint64_t dxgiHandles[3]{};
  char pixelShmName[128]{};
  uint32_t strideBytes{};
  std::atomic<uint32_t> activeSlot{};
  std::atomic<uint64_t> frameSeq{};
  std::atomic<int64_t> timestampHns{};
  std::atomic<uint64_t> lastPublishTickMs{};
};

struct BgraFrame {
  uint32_t width{}, height{};
  uint64_t frameIndex{};
  Microsoft::WRL::ComPtr<ID3D11Texture2D> gpuTexture;
  const uint8_t* cpuBgraData{};
  uint32_t cpuStrideBytes{};
};

// One producer per control name. Call writer methods on the capture thread.
class SharedFrameWriter {
public:
  SharedFrameWriter();
  ~SharedFrameWriter();
  bool open(const std::string& name = kDefaultFrameShm);
  void close();
  uint32_t generation() const;

  // Retains 2 or 3 distinct BGRA8 textures created with D3D11_RESOURCE_MISC_SHARED.
  // publishDxgi copies source into the next slot using its device's immediate context.
  bool configureDxgi(std::span<ID3D11Texture2D* const> sharedSlots);
  bool publishDxgi(ID3D11DeviceContext* context, ID3D11Texture2D* source, int64_t timestampHns);
  // Automatically (re)configures a two-slot ring on first publish, resize or transport switch.
  bool publishBgra(uint32_t width, uint32_t height, uint32_t strideBytes,
                   std::span<const uint8_t> pixels, int64_t timestampHns);
private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

enum class FrameStatus { Fresh, Unchanged, Absent, Stale, DxgiUnavailable, Invalid };

// Poll on the consumer's D3D11 immediate-context thread. Fresh and Unchanged
// expose the most recent complete frame; its CPU view is borrowed until the next poll.
class SharedFrameReader {
public:
  explicit SharedFrameReader(std::string name = kDefaultFrameShm);
  ~SharedFrameReader();
  FrameStatus poll(ID3D11Device* device, ID3D11DeviceContext* context);
  const BgraFrame& frame() const;
  FrameTransport transport() const;
  uint32_t generation() const;
  int64_t timestampHns() const;
private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace vcam
