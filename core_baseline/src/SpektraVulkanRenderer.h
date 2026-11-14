#pragma once

#include <memory>
#include <string>

#include "SpektraRenderer.h"

namespace spektrafilm {

using VulkanPassDiagnostics = RendererPassDiagnostics;
using VulkanRenderDiagnostics = RendererDiagnostics;

// SPA-EXT begin: device I/O mode (GPU-resident input/output for GL interop)
// One exported Vulkan buffer (device-local, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT).
struct DeviceIoBufferInfo {
  void *win32Handle = nullptr;   // fresh NT handle; the caller owns it (CloseHandle after importing)
  uint64_t allocationSize = 0;   // size of the whole VkDeviceMemory (glImportMemoryWin32HandleEXT size)
  uint64_t byteSize = 0;         // width * height * 16 (float RGBA, tight rows, row 0 first)
  bool dedicated = false;        // dedicated allocation -> set GL_DEDICATED_MEMORY_OBJECT_EXT before import
};

struct DeviceIoBuffers {
  int32_t width = 0;
  int32_t height = 0;
  DeviceIoBufferInfo input;      // caller writes the source pixels here (float RGBA)
  DeviceIoBufferInfo output;     // renderDevice() writes the final float RGBA result here
};

// Two exported binary semaphores (VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT).
struct DeviceIoSemaphores {
  void *inputReadyWin32Handle = nullptr;   // caller signals after writing the input buffer
  void *outputReadyWin32Handle = nullptr;  // renderDevice() signals after writing the output buffer
};

struct DeviceRenderOptions {
  // Used instead of CPU metering when params.autoExposure is set (the CPU path meters the
  // host pixels; in device mode the caller meters with measureAutoExposureEvRgba()).
  float autoExposureEv = 0.0f;
  bool waitInputReady = false;     // queue waits on DeviceIoSemaphores input-ready before reading input
  bool signalOutputReady = false;  // queue signals DeviceIoSemaphores output-ready after the output copy
};

// Selects the Vulkan physical device whose VkPhysicalDeviceIDProperties::deviceLUID matches
// (GL_DEVICE_LUID_EXT of the GL context). Takes effect when the process-wide shared backend
// is next created (i.e. before the first VulkanRenderer exists). nullptr clears it.
void setPreferredVulkanDeviceLuid(const uint8_t *luid8);

// Auto-exposure metering with the exact CPU-path math. The CPU path samples a preview of
// autoExposurePreviewSize() pixels (nearest: sx = min(w-1, x*w/pw), sy likewise) and meters
// it; passing that gathered preview (pw x ph float RGBA) here returns the EV the CPU path uses.
void autoExposurePreviewSize(int32_t width, int32_t height, int32_t &previewWidth, int32_t &previewHeight);
float measureAutoExposureEvRgba(const float *rgba, int32_t width, int32_t height, const RenderParams &params);
// SPA-EXT end

class VulkanRenderer final : public Renderer {
public:
  VulkanRenderer();
  ~VulkanRenderer() override;

  VulkanRenderer(const VulkanRenderer &) = delete;
  VulkanRenderer &operator=(const VulkanRenderer &) = delete;

  bool isAvailable() const override;
  const VulkanRenderDiagnostics &lastDiagnostics() const override;
  const std::string &lastError() const override;
  void releaseTransientResources() override;

  bool render(
    const ImageView &source,
    const MutableImageView &destination,
    const RenderWindow &window,
    const RenderParams &params,
    double time
  ) override;

  // SPA-EXT begin: device I/O mode
  // Creates exportable input/output buffers for width x height, or keeps the current ones when
  // the size matches. `created` is true when new buffers were made; handles are filled only then.
  bool ensureDeviceIoBuffers(int32_t width, int32_t height, DeviceIoBuffers &buffers, bool &created);
  // Creates the exported semaphore pair (once); fresh handles every call (caller closes them).
  bool createDeviceIoSemaphores(DeviceIoSemaphores &semaphores);
  // Waits for the queue, then frees the device I/O buffers and semaphores.
  void releaseDeviceIo();
  // Full-frame render: input buffer -> output buffer, GPU only (no staging, no CPU copies).
  // Always uses the legacy full-frame path. Blocks on the renderer fence like render().
  // On a lost device the renderer is recreated and the device I/O objects are gone.
  bool renderDevice(const RenderParams &params, double time, const DeviceRenderOptions &options);
  // Selected physical device: name and LUID (luidValid false when the driver gives none).
  bool deviceIdentity(uint8_t luid8[8], bool &luidValid, std::string &name) const;
  // SPA-EXT end

  // SPA-EXT begin: per-pass GPU profiler
  // Vulkan timestamps after every dispatch/copy of the full-frame render. When on, the next
  // renders fill lastDiagnostics().passes (name "effect/op<id>[/s<sigma>][/c<component>]", gpuMs)
  // and gpuCommandBufferMs, passTimingMode "vulkan-timestamps". Off by default; the default comes
  // from SPEKTRAFILM_GPU_PROFILE=1 (read once per process). Does not change the output. A
  // renderer recreated after a lost device falls back to the environment default.
  void setGpuProfiling(bool enabled);
  bool gpuProfiling() const;
  // SPA-EXT end

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  VulkanRenderDiagnostics lastRenderDiagnostics_;
  std::string lastRenderError_;
};

} // namespace spektrafilm
