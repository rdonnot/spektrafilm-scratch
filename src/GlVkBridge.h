#pragma once
// GL <-> Vulkan bridge: runs the spektrafilm Vulkan renderer on a GL texture
// without any CPU round trip. The GL context that owns the textures must be
// current on the calling thread for every call.
//
//   GL input texture --(GPU copy into an exported Vulkan buffer)--> Vulkan passes
//   --(GPU copy out of an exported Vulkan buffer)--> GL texture --> target FBO
//
// Pixel order is preserved: row 0 of the input texture ends up in row 0 of the
// target framebuffer (no flip), whatever orientation the host uses.
//
// GL objects: the shared buffers, the output texture, the semaphores and the metering
// program are created in the context current at init() and reused from any context in
// the same share group (process() checks this and fails cleanly otherwise). Framebuffer
// objects are never cached: one is created and deleted per process() call.

#include <cstdint>
#include <memory>
#include <string>

#include "SpektraParameters.h"

namespace spektrafilm {
struct RendererDiagnostics;
}

namespace spektraspa {

struct BridgeTimings {
    // All times are CPU wall clock (std::chrono::steady_clock) in milliseconds.
    // In BridgeSyncMode::Finish, copyInMs ends after a glFinish (so it includes the GPU copy
    // AND any GL work the host queued before process()). copyOutMs ends after a glFinish only
    // when finishAfterCopyOut is on (default); otherwise it is the CPU enqueue cost.
    // In BridgeSyncMode::Semaphores, copyInMs is the CPU enqueue cost (GPU waits on GPU).
    double copyInMs = 0.0;      // GL: input texture -> shared input buffer (+ GL sync)
    double meterMs = 0.0;       // auto-exposure metering (0 when auto exposure is off)
    double vulkanMs = 0.0;      // renderer: all Vulkan passes, submit -> fence
    double copyOutMs = 0.0;     // GL: shared output buffer -> output texture -> target FBO
    double totalMs = 0.0;       // whole process() call, wall clock
    uint32_t passCount = 0;     // Vulkan passes recorded by the renderer
    bool reallocated = false;   // shared buffers were (re)created on this call
    float autoExposureEv = 0.0f;  // EV handed to the renderer (0 when auto exposure is off)
    double vulkanCommandMs = 0.0; // renderer diagnostics: submit -> fence wait (commandBufferMs)
};

// How GL and Vulkan are ordered around the shared buffers.
enum class BridgeSyncMode {
    Finish,      // glFinish before the Vulkan submit; the renderer's fence wait before GL reads
    Semaphores,  // GL_EXT_semaphore: GL signals -> Vulkan waits; Vulkan signals -> GL waits
};

class GlVkBridge {
public:
    GlVkBridge();
    ~GlVkBridge();
    GlVkBridge(const GlVkBridge &) = delete;
    GlVkBridge &operator=(const GlVkBridge &) = delete;

    // GL context current. Loads the GL extension entry points
    // (GL_EXT_memory_object(_win32), GL_EXT_semaphore(_win32) if used), selects
    // the Vulkan physical device whose LUID matches the GL device, and creates
    // the renderer. Returns false with a readable reason in `error`.
    bool init(std::string &error);
    bool isReady() const;

    // Renders `inputTex` (GL_TEXTURE_2D, RGBA, half or float, width x height)
    // through the film pipeline and writes the result into `targetFbo`
    // (draw framebuffer, viewport 0,0,width,height). GL state touched here
    // (bindings, PBOs, viewport, read/draw FBO) is restored before returning.
    bool process(uint32_t inputTex, int width, int height,
                 const spektrafilm::RenderParams &params, double time,
                 uint32_t targetFbo, std::string &error);

    const BridgeTimings &lastTimings() const;
    std::string deviceDescription() const;   // e.g. "NVIDIA GeForce RTX 5080 Laptop GPU (LUID match)"

    void releaseTransient();   // GL context current: drop size-dependent buffers (keeps device + pipelines)
    void shutdown();           // GL context current: frees GL objects and Vulkan resources

    // Sync strategy (default Finish). Semaphores falls back to Finish when the GL or Vulkan
    // side lacks external semaphores; syncMode() reports what is actually used.
    void setSyncMode(BridgeSyncMode mode);
    BridgeSyncMode syncMode() const;
    // glFinish after the copy-out so copyOutMs/totalMs include GPU completion (default on).
    void setFinishAfterCopyOut(bool enabled);
    // Renderer diagnostics of the last process() call (Vulkan side).
    const spektrafilm::RendererDiagnostics *lastRendererDiagnostics() const;
    // Per-pass GPU timestamps in the renderer (VulkanRenderer::setGpuProfiling); after init().
    void setGpuProfiling(bool enabled);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace spektraspa
