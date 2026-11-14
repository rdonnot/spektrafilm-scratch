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

#include <cstdint>
#include <memory>
#include <string>

#include "SpektraParameters.h"

namespace spektraspa {

struct BridgeTimings {
    double copyInMs = 0.0;      // GL: input texture -> shared input buffer (+ GL sync)
    double meterMs = 0.0;       // auto-exposure metering (0 when auto exposure is off)
    double vulkanMs = 0.0;      // renderer: all Vulkan passes, submit -> fence
    double copyOutMs = 0.0;     // GL: shared output buffer -> output texture -> target FBO
    double totalMs = 0.0;       // whole process() call, wall clock
    uint32_t passCount = 0;     // Vulkan passes recorded by the renderer
    bool reallocated = false;   // shared buffers were (re)created on this call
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

    void releaseTransient();   // drop size-dependent buffers (keeps device + pipelines)
    void shutdown();           // GL context current: frees GL objects and Vulkan resources

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace spektraspa
