#pragma once

#include "vcam/shared_frame_ipc.hpp"

namespace vcam {

enum class GlTransport { Auto, SharedMemory };
enum class CaptureResult { Failed, Queued, Published };

struct GlViewport {
  int x, y, width, height;
};

// Capture the first color output of the current draw framebuffer. Serialize calls,
// including destruction, and keep the originating WGL context alive until reset.
class GlFrameBridge {
public:
  GlFrameBridge();
  ~GlFrameBridge();
  CaptureResult capture(SharedFrameWriter& writer, GlViewport source, int width, int height,
                        GlTransport preference, int64_t timestampHns);
  bool reset();
  FrameTransport transport() const;
private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace vcam
