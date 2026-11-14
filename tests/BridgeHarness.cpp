// Offscreen test harness for GlVkBridge (no SCRATCH needed).
//
//  - creates a hidden window + WGL 4.5 compatibility context
//  - parity: the same half-float pixels through (a) GlVkBridge and (b) the unchanged CPU
//    path VulkanRenderer::render(), identical params/time -> max/mean abs diff over RGB
//  - auto exposure on in both paths (EV of the bridge vs the CPU-path metering)
//  - size change mid-run (1080p -> UHD -> 1080p) with parity at each step
//  - host quirks: a PBO left bound, odd pixel store, foreign FBO bindings must be restored
//  - timing: HD/UHD x core/full, bridge (glFinish and semaphore sync) vs CPU path
//
// Usage: SpektraBridgeHarness [--iterations N] [--input file.raw --input-size WxH]
//                             [--skip-timing] [--skip-parity]
// --input: raw little-endian float32 RGBA, rows top to bottom (row 0 first), WxH pixels.

#include "GlVkBridge.h"
#include "SpektraVulkanRenderer.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <GL/gl.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

typedef ptrdiff_t GLsizeiptr;
typedef char GLchar;
#define GL_RGBA16F 0x881A
#define GL_RGBA32F 0x8814
#define GL_HALF_FLOAT 0x140B
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_FRAMEBUFFER 0x8D40
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#define GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_PIXEL_PACK_BUFFER 0x88EB
#define GL_PIXEL_UNPACK_BUFFER 0x88EC
#define GL_PIXEL_PACK_BUFFER_BINDING 0x88ED
#define GL_PIXEL_UNPACK_BUFFER_BINDING 0x88EF
#define GL_DYNAMIC_STORAGE_BIT 0x0100
#define GL_DEBUG_OUTPUT_SYNCHRONOUS 0x8242
#define GL_DEBUG_SEVERITY_HIGH 0x9146
#define GL_DEBUG_SEVERITY_MEDIUM 0x9147
#define WGL_CONTEXT_MAJOR_VERSION_ARB 0x2091
#define WGL_CONTEXT_MINOR_VERSION_ARB 0x2092
#define WGL_CONTEXT_FLAGS_ARB 0x2094
#define WGL_CONTEXT_PROFILE_MASK_ARB 0x9126
#define WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB 0x0002
#define WGL_CONTEXT_DEBUG_BIT_ARB 0x0001

typedef void(APIENTRY *DebugProc)(GLenum, GLenum, GLuint, GLenum, GLsizei, const GLchar *, const void *);

struct HarnessGl {
    void(APIENTRY *glCreateTextures)(GLenum, GLsizei, GLuint *) = nullptr;
    void(APIENTRY *glTextureStorage2D)(GLuint, GLsizei, GLenum, GLsizei, GLsizei) = nullptr;
    void(APIENTRY *glTextureSubImage2D)(GLuint, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *) = nullptr;
    void(APIENTRY *glGetTextureImage)(GLuint, GLint, GLenum, GLenum, GLsizei, void *) = nullptr;
    void(APIENTRY *glCreateFramebuffers)(GLsizei, GLuint *) = nullptr;
    void(APIENTRY *glDeleteFramebuffers)(GLsizei, const GLuint *) = nullptr;
    void(APIENTRY *glNamedFramebufferTexture)(GLuint, GLenum, GLuint, GLint) = nullptr;
    GLenum(APIENTRY *glCheckNamedFramebufferStatus)(GLuint, GLenum) = nullptr;
    void(APIENTRY *glBindFramebuffer)(GLenum, GLuint) = nullptr;
    void(APIENTRY *glCreateBuffers)(GLsizei, GLuint *) = nullptr;
    void(APIENTRY *glDeleteBuffers)(GLsizei, const GLuint *) = nullptr;
    void(APIENTRY *glNamedBufferStorage)(GLuint, GLsizeiptr, const void *, GLbitfield) = nullptr;
    void(APIENTRY *glBindBuffer)(GLenum, GLuint) = nullptr;
    void(APIENTRY *glDebugMessageCallback)(DebugProc, const void *) = nullptr;
    void(APIENTRY *glActiveTexture)(GLenum) = nullptr;

    bool load() {
#define LOAD(name)                                                                \
    name = reinterpret_cast<decltype(name)>(wglGetProcAddress(#name));            \
    if (!name) {                                                                  \
        std::fprintf(stderr, "missing GL entry point %s\n", #name);               \
        return false;                                                             \
    }
        LOAD(glCreateTextures)
        LOAD(glTextureStorage2D)
        LOAD(glTextureSubImage2D)
        LOAD(glGetTextureImage)
        LOAD(glCreateFramebuffers)
        LOAD(glDeleteFramebuffers)
        LOAD(glNamedFramebufferTexture)
        LOAD(glCheckNamedFramebufferStatus)
        LOAD(glBindFramebuffer)
        LOAD(glCreateBuffers)
        LOAD(glDeleteBuffers)
        LOAD(glNamedBufferStorage)
        LOAD(glBindBuffer)
        LOAD(glDebugMessageCallback)
        LOAD(glActiveTexture)
#undef LOAD
        return true;
    }
};

HarnessGl gGl;
int gGlErrorsReported = 0;

void APIENTRY debugCallback(GLenum, GLenum, GLuint, GLenum severity, GLsizei, const GLchar *message, const void *) {
    if ((severity == GL_DEBUG_SEVERITY_HIGH || severity == GL_DEBUG_SEVERITY_MEDIUM) && gGlErrorsReported < 20) {
        ++gGlErrorsReported;
        std::fprintf(stderr, "[GL debug] %s\n", message);
    }
}

using CreateContextAttribs = HGLRC(WINAPI *)(HDC, HGLRC, const int *);
CreateContextAttribs gCreateContextAttribs = nullptr;
const int kContextAttributes[] = {WGL_CONTEXT_MAJOR_VERSION_ARB, 4, WGL_CONTEXT_MINOR_VERSION_ARB, 5,
                                  WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB,
                                  WGL_CONTEXT_FLAGS_ARB, WGL_CONTEXT_DEBUG_BIT_ARB, 0};

bool createContext(HWND &window, HDC &dc, HGLRC &context) {
    WNDCLASSA windowClass{};
    windowClass.lpfnWndProc = DefWindowProcA;
    windowClass.hInstance = GetModuleHandleA(nullptr);
    windowClass.lpszClassName = "SpektraBridgeHarness";
    RegisterClassA(&windowClass);
    window = CreateWindowA("SpektraBridgeHarness", "SpektraBridgeHarness", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64,
                           nullptr, nullptr, windowClass.hInstance, nullptr);
    if (!window) {
        return false;
    }
    dc = GetDC(window);
    PIXELFORMATDESCRIPTOR pfd{};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    const int format = ChoosePixelFormat(dc, &pfd);
    if (!format || !SetPixelFormat(dc, format, &pfd)) {
        return false;
    }
    HGLRC legacy = wglCreateContext(dc);
    if (!legacy || !wglMakeCurrent(dc, legacy)) {
        return false;
    }
    gCreateContextAttribs = reinterpret_cast<CreateContextAttribs>(wglGetProcAddress("wglCreateContextAttribsARB"));
    if (!gCreateContextAttribs) {
        return false;
    }
    context = gCreateContextAttribs(dc, nullptr, kContextAttributes);
    wglMakeCurrent(nullptr, nullptr);
    wglDeleteContext(legacy);
    return context && wglMakeCurrent(dc, context);
}

uint16_t floatToHalf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, 4);
    const uint32_t sign = (bits >> 16) & 0x8000u;
    const int32_t exponent = static_cast<int32_t>((bits >> 23) & 0xFFu) - 127 + 15;
    uint32_t mantissa = bits & 0x7FFFFFu;
    if (((bits >> 23) & 0xFFu) == 0xFFu) {
        return static_cast<uint16_t>(sign | 0x7C00u | (mantissa ? 0x200u : 0u));
    }
    if (exponent >= 31) {
        return static_cast<uint16_t>(sign | 0x7C00u);
    }
    if (exponent <= 0) {
        if (exponent < -10) {
            return static_cast<uint16_t>(sign);
        }
        mantissa |= 0x800000u;
        const uint32_t shift = static_cast<uint32_t>(14 - exponent);
        uint32_t half = mantissa >> shift;
        const uint32_t remainder = mantissa & ((1u << shift) - 1u);
        const uint32_t halfway = 1u << (shift - 1u);
        if (remainder > halfway || (remainder == halfway && (half & 1u))) {
            ++half;
        }
        return static_cast<uint16_t>(sign | half);
    }
    uint32_t half = (static_cast<uint32_t>(exponent) << 10) | (mantissa >> 13);
    const uint32_t remainder = mantissa & 0x1FFFu;
    if (remainder > 0x1000u || (remainder == 0x1000u && (half & 1u))) {
        ++half;
    }
    return static_cast<uint16_t>(sign | half);
}

float halfToFloat(uint16_t h) {
    const uint32_t sign = (h & 0x8000u) << 16;
    uint32_t exponent = (h >> 10) & 0x1Fu;
    uint32_t mantissa = h & 0x3FFu;
    uint32_t bits = 0;
    if (exponent == 0) {
        if (mantissa == 0) {
            bits = sign;
        } else {
            exponent = 127 - 15 + 1;
            while ((mantissa & 0x400u) == 0) {
                mantissa <<= 1;
                --exponent;
            }
            mantissa &= 0x3FFu;
            bits = sign | (exponent << 23) | (mantissa << 13);
        }
    } else if (exponent == 31) {
        bits = sign | 0x7F800000u | (mantissa << 13);
    } else {
        bits = sign | ((exponent - 15 + 127) << 23) | (mantissa << 13);
    }
    float value = 0.0f;
    std::memcpy(&value, &bits, 4);
    return value;
}

// Synthetic plate: smooth gradients, a highlight blob (> 1.0, drives halation/diffusion),
// fine detail (zone plate + checker), and hashed noise.
std::vector<uint16_t> makeSyntheticHalf(int width, int height, uint32_t seed) {
    std::vector<uint16_t> pixels(static_cast<size_t>(width) * height * 4u);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const float u = (x + 0.5f) / width;
            const float v = (y + 0.5f) / height;
            const float dx = u - 0.68f;
            const float dy = v - 0.3f;
            const float blob = 6.0f * std::exp(-(dx * dx + dy * dy) / 0.0015f);
            const float zone = 0.5f + 0.5f * std::cos(900.0f * (dx * dx + dy * dy));
            const bool checker = ((x / 8) + (y / 8)) % 2 == 0;
            uint32_t hash = static_cast<uint32_t>(x) * 73856093u ^ static_cast<uint32_t>(y) * 19349663u ^ seed * 83492791u;
            hash ^= hash >> 13;
            hash *= 0x5bd1e995u;
            hash ^= hash >> 15;
            const float noise = (hash & 0xFFFFu) / 65535.0f - 0.5f;
            const float detail = (u > 0.1f && u < 0.35f && v > 0.55f && v < 0.9f) ? (zone * 0.3f) : 0.0f;
            const float check = (u > 0.4f && u < 0.55f && v > 0.6f && v < 0.85f) ? (checker ? 0.25f : -0.1f) : 0.0f;
            float r = 0.05f + 0.9f * u + blob + detail + check + 0.02f * noise;
            float g = 0.04f + 0.7f * v + 0.6f * blob + detail + check + 0.02f * noise;
            float b = 0.08f + 0.5f * (1.0f - u) * v + 0.3f * blob + detail + check + 0.02f * noise;
            const size_t index = (static_cast<size_t>(y) * width + x) * 4u;
            pixels[index + 0] = floatToHalf(std::max(r, 0.0f));
            pixels[index + 1] = floatToHalf(std::max(g, 0.0f));
            pixels[index + 2] = floatToHalf(std::max(b, 0.0f));
            pixels[index + 3] = floatToHalf(1.0f);
        }
    }
    return pixels;
}

// Same settings as the OFX SpektraVulkanCopyHarness makeCoreHarnessParams().
spektrafilm::RenderParams makeParams(bool full, bool autoExposure) {
    spektrafilm::RenderParams params{};
    params.inputColorSpace = spektrafilm::ColorSpace::DisplayP3;
    params.rgbToRawMethod = spektrafilm::RgbToRawMethod::Hanatos2026;
    params.cameraUvFilterEnabled = true;
    params.cameraUvCutNm = 405.0f;
    params.cameraIrFilterEnabled = true;
    params.cameraIrCutNm = 680.0f;
    params.filmExposureEv = 0.5f;
    params.filmGamma = 1.15f;
    params.autoExposure = autoExposure;
    if (full) {
        params.halationEnabled = true;
        params.scatterAmount = 0.55f;
        params.scatterScale = 0.65f;
        params.halationAmount = 0.45f;
        params.halationScale = 0.25f;
        params.halationStrengthR = 0.035f;
        params.halationStrengthG = 0.012f;
        params.halationStrengthB = 0.002f;
        params.cameraDiffusionEnabled = true;
        params.cameraDiffusionStrength = 0.5f;
        params.cameraDiffusionSpatialScale = 0.55f;
        params.cameraDiffusionHaloWarmth = 0.2f;
        params.printDiffusionEnabled = true;
        params.printDiffusionStrength = 0.45f;
        params.printDiffusionSpatialScale = 0.6f;
        params.printDiffusionHaloWarmth = 0.1f;
        params.dirCouplersAmount = 0.85f;
        params.dirCouplersDiffusionUm = 18.0f;
        params.dirCouplersDiffusionTailUm = 160.0f;
        params.dirCouplersDiffusionTailWeight = 0.05f;
        params.scannerEnabled = true;
        params.glarePercent = 0.025f;
        params.glareRoughness = 0.5f;
        params.glareBlur = 1.2f;
        params.scannerMtf50LpMm = 80.0f;
        params.scannerUnsharpRadiusUm = 8.0f;
        params.scannerUnsharpAmount = 0.35f;
        params.grainEnabled = true;
        params.grainModel = spektrafilm::GrainModel::Production;
        params.grainAmount = 0.85f;
        params.grainSaturation = 0.75f;
        params.grainSublayersEnabled = true;
        params.grainParticleAreaUm2 = 0.12f;
        params.grainFinalBlurUm = 6.5f;
        params.grainBlurDyeCloudsUm = 1.0f;
        params.grainSeed = 37u;
        params.grainAnimate = true;   // time-dependent grain: both paths get the same time
    }
    return params;
}

struct Target {
    GLuint texture = 0;
    GLuint fbo = 0;
    int width = 0;
    int height = 0;
};

struct Source {
    GLuint texture = 0;
    int width = 0;
    int height = 0;
    std::vector<uint16_t> half;
};

Source makeSource(int width, int height, const std::vector<uint16_t> &half) {
    Source source;
    source.width = width;
    source.height = height;
    source.half = half;
    gGl.glCreateTextures(GL_TEXTURE_2D, 1, &source.texture);
    gGl.glTextureStorage2D(source.texture, 1, GL_RGBA16F, width, height);
    gGl.glTextureSubImage2D(source.texture, 0, 0, 0, width, height, GL_RGBA, GL_HALF_FLOAT, half.data());
    return source;
}

void destroySource(Source &source) {
    glDeleteTextures(1, &source.texture);
    source = {};
}

Target makeTarget(int width, int height) {
    Target target;
    target.width = width;
    target.height = height;
    gGl.glCreateTextures(GL_TEXTURE_2D, 1, &target.texture);
    gGl.glTextureStorage2D(target.texture, 1, GL_RGBA32F, width, height);
    gGl.glCreateFramebuffers(1, &target.fbo);
    gGl.glNamedFramebufferTexture(target.fbo, GL_COLOR_ATTACHMENT0, target.texture, 0);
    return target;
}

void destroyTarget(Target &target) {
    gGl.glDeleteFramebuffers(1, &target.fbo);
    glDeleteTextures(1, &target.texture);
    target = {};
}

std::vector<float> readTarget(const Target &target) {
    std::vector<float> pixels(static_cast<size_t>(target.width) * target.height * 4u);
    gGl.glGetTextureImage(target.texture, 0, GL_RGBA, GL_FLOAT, static_cast<GLsizei>(pixels.size() * 4u), pixels.data());
    return pixels;
}

bool cpuRender(spektrafilm::VulkanRenderer &renderer, const Source &source, const spektrafilm::RenderParams &params,
               double time, std::vector<float> &out) {
    out.assign(static_cast<size_t>(source.width) * source.height * 4u, 0.0f);
    spektrafilm::ImageView sourceView{};
    sourceView.data = source.half.data();
    sourceView.width = source.width;
    sourceView.height = source.height;
    sourceView.rowBytes = source.width * 8;
    sourceView.components = 4;
    sourceView.bytesPerComponent = 2;
    spektrafilm::MutableImageView destinationView{};
    destinationView.data = out.data();
    destinationView.width = source.width;
    destinationView.height = source.height;
    destinationView.rowBytes = source.width * 16;
    destinationView.components = 4;
    destinationView.bytesPerComponent = 4;
    spektrafilm::RenderWindow window{0, 0, source.width, source.height};
    spektrafilm::RenderParams cpuParams = params;
    cpuParams.gpuRenderTiling = spektrafilm::GpuRenderTilingMode::LegacyFullFrame;
    if (!renderer.render(sourceView, destinationView, window, cpuParams, time)) {
        std::fprintf(stderr, "CPU-path render failed: %s\n", renderer.lastError().c_str());
        return false;
    }
    return true;
}

// EV the CPU path computes internally (half -> float, then measureAutoExposureEv).
float cpuPathEv(const Source &source, const spektrafilm::RenderParams &params) {
    std::vector<float> pixels(source.half.size());
    for (size_t i = 0; i < pixels.size(); ++i) {
        pixels[i] = halfToFloat(source.half[i]);
    }
    return spektrafilm::measureAutoExposureEvRgba(pixels.data(), source.width, source.height, params);
}

struct Diff {
    double maxAbs = 0.0;
    double meanAbs = 0.0;
    size_t nonFinite = 0;
};

Diff compareRgb(const std::vector<float> &a, const std::vector<float> &b) {
    Diff diff;
    double sum = 0.0;
    size_t count = 0;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
        if ((i & 3u) == 3u) {
            continue;
        }
        if (!std::isfinite(a[i]) || !std::isfinite(b[i])) {
            ++diff.nonFinite;
            continue;
        }
        const double d = std::abs(static_cast<double>(a[i]) - static_cast<double>(b[i]));
        diff.maxAbs = std::max(diff.maxAbs, d);
        sum += d;
        ++count;
    }
    diff.meanAbs = count ? sum / count : 0.0;
    return diff;
}

double meanRgb(const std::vector<float> &pixels) {
    double sum = 0.0;
    size_t count = 0;
    for (size_t i = 0; i < pixels.size(); ++i) {
        if ((i & 3u) != 3u) {
            sum += pixels[i];
            ++count;
        }
    }
    return count ? sum / count : 0.0;
}

struct QuirkState {
    GLint pack = 0, unpack = 0, packAlign = 0, unpackAlign = 0, readFbo = 0, drawFbo = 0, viewport[4] = {};
    GLint activeTexture = 0, texture2d = 0;
    bool operator==(const QuirkState &o) const {
        return pack == o.pack && unpack == o.unpack && packAlign == o.packAlign && unpackAlign == o.unpackAlign &&
               readFbo == o.readFbo && drawFbo == o.drawFbo && std::memcmp(viewport, o.viewport, sizeof(viewport)) == 0 &&
               activeTexture == o.activeTexture && texture2d == o.texture2d;
    }
};

QuirkState captureState() {
    QuirkState s;
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &s.pack);
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &s.unpack);
    glGetIntegerv(GL_PACK_ALIGNMENT, &s.packAlign);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &s.unpackAlign);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &s.readFbo);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &s.drawFbo);
    glGetIntegerv(GL_VIEWPORT, s.viewport);
    glGetIntegerv(0x84E0 /*GL_ACTIVE_TEXTURE*/, &s.activeTexture);
    glGetIntegerv(0x8069 /*GL_TEXTURE_BINDING_2D*/, &s.texture2d);
    return s;
}

bool gAllOk = true;

void check(bool ok, const char *what) {
    std::printf("  %-58s %s\n", what, ok ? "OK" : "FAIL");
    if (!ok) {
        gAllOk = false;
    }
}

// Parity case: bridge vs CPU path on the same source/params/time.
void parityCase(spektraspa::GlVkBridge &bridge, spektrafilm::VulkanRenderer &cpu, const Source &source,
                const char *label, bool full, bool autoExposure, double time) {
    const spektrafilm::RenderParams params = makeParams(full, autoExposure);
    Target target = makeTarget(source.width, source.height);
    std::string error;
    if (!bridge.process(source.texture, source.width, source.height, params, time, target.fbo, error)) {
        std::printf("  %-40s bridge FAILED: %s\n", label, error.c_str());
        gAllOk = false;
        destroyTarget(target);
        return;
    }
    const spektraspa::BridgeTimings timings = bridge.lastTimings();
    const std::vector<float> bridgeOut = readTarget(target);
    std::vector<float> cpuOut;
    if (!cpuRender(cpu, source, params, time, cpuOut)) {
        gAllOk = false;
        destroyTarget(target);
        return;
    }
    const Diff diff = compareRgb(bridgeOut, cpuOut);
    std::printf("  %-34s %4dx%-4d max %.3g mean %.3g nonfinite %zu  (mean RGB %.4f / %.4f)", label, source.width,
                source.height, diff.maxAbs, diff.meanAbs, diff.nonFinite, meanRgb(bridgeOut), meanRgb(cpuOut));
    if (autoExposure) {
        const float cpuEv = cpuPathEv(source, params);
        std::printf("  EV bridge %.6f cpu %.6f", timings.autoExposureEv, cpuEv);
        if (std::abs(timings.autoExposureEv - cpuEv) > 1.0e-4f) {
            gAllOk = false;
            std::printf(" EV MISMATCH");
        }
    }
    std::printf("%s\n", timings.reallocated ? "  [realloc]" : "");
    if (diff.maxAbs > 1.0e-3 || diff.nonFinite != 0) {
        gAllOk = false;
        std::printf("    ^ parity FAIL\n");
    }
    destroyTarget(target);
}

struct Stats {
    std::vector<double> values;
    void add(double v) { values.push_back(v); }
    double mean() const {
        double s = 0.0;
        for (double v : values) s += v;
        return values.empty() ? 0.0 : s / values.size();
    }
    double median() const {
        if (values.empty()) return 0.0;
        std::vector<double> sorted = values;
        std::sort(sorted.begin(), sorted.end());
        return sorted[sorted.size() / 2];
    }
};

void timingCase(spektraspa::GlVkBridge &bridge, spektrafilm::VulkanRenderer &cpu, int width, int height, bool full,
                int iterations) {
    const std::vector<uint16_t> half = makeSyntheticHalf(width, height, 7u);
    Source source = makeSource(width, height, half);
    Target target = makeTarget(width, height);
    const spektrafilm::RenderParams params = makeParams(full, false);
    const char *label = full ? "full" : "core";

    for (int mode = 0; mode < 2; ++mode) {
        bridge.setSyncMode(mode == 0 ? spektraspa::BridgeSyncMode::Finish : spektraspa::BridgeSyncMode::Semaphores);
        Stats copyIn, vulkan, vulkanCmd, copyOut, total, endToEnd;
        std::string error;
        for (int i = 0; i <= iterations; ++i) {
            glFinish();
            const auto start = std::chrono::steady_clock::now();
            if (!bridge.process(source.texture, width, height, params, i / 24.0, target.fbo, error)) {
                std::printf("bridge failed: %s\n", error.c_str());
                gAllOk = false;
                break;
            }
            glFinish();
            const double wall = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            if (i == 0) {
                continue;   // first iteration allocates
            }
            const spektraspa::BridgeTimings &t = bridge.lastTimings();
            copyIn.add(t.copyInMs);
            vulkan.add(t.vulkanMs);
            vulkanCmd.add(t.vulkanCommandMs);
            copyOut.add(t.copyOutMs);
            total.add(t.totalMs);
            endToEnd.add(wall);
        }
        const bool semaphores = bridge.syncMode() == spektraspa::BridgeSyncMode::Semaphores;
        std::printf("  %4dx%-4d %-4s bridge/%-9s copyIn %6.2f  vulkan %7.2f (cmd %7.2f)  copyOut %5.2f  total %7.2f  "
                    "end-to-end %7.2f (median %7.2f)\n",
                    width, height, label, semaphores ? "semaphore" : "finish", copyIn.mean(), vulkan.mean(),
                    vulkanCmd.mean(), copyOut.mean(), total.mean(), endToEnd.mean(), endToEnd.median());
        if (mode == 1 && !semaphores) {
            std::printf("  (semaphore sync unavailable, ran with glFinish)\n");
        }
    }
    bridge.setSyncMode(spektraspa::BridgeSyncMode::Finish);

    if (!full) {
        // Auto-exposure metering cost (GPU gather + ~0.6 MB readback + CPU meter).
        const spektrafilm::RenderParams aeParams = makeParams(false, true);
        Stats meter, total;
        std::string error;
        for (int i = 0; i <= iterations; ++i) {
            if (!bridge.process(source.texture, width, height, aeParams, 0.0, target.fbo, error)) {
                gAllOk = false;
                break;
            }
            if (i > 0) {
                meter.add(bridge.lastTimings().meterMs);
                total.add(bridge.lastTimings().totalMs);
            }
        }
        std::printf("  %4dx%-4d core bridge/finish +autoExposure: meter %5.2f  total %7.2f\n", width, height,
                    meter.mean(), total.mean());
    }

    Stats sourceCopy, command, outputCopy, wallStats;
    std::vector<float> out;
    for (int i = 0; i <= iterations; ++i) {
        const auto start = std::chrono::steady_clock::now();
        if (!cpuRender(cpu, source, params, i / 24.0, out)) {
            gAllOk = false;
            break;
        }
        const double wall = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        if (i == 0) {
            continue;
        }
        const spektrafilm::RendererDiagnostics &d = cpu.lastDiagnostics();
        sourceCopy.add(d.sourceCopyMs);
        command.add(d.commandBufferMs);
        outputCopy.add(d.outputCopyMs);
        wallStats.add(wall);
    }
    std::printf("  %4dx%-4d %-4s cpu-path         sourceCopy %6.2f  commandBuffer %7.2f  outputCopy %5.2f  "
                "total %7.2f (median %7.2f)\n",
                width, height, label, sourceCopy.mean(), command.mean(), outputCopy.mean(), wallStats.mean(),
                wallStats.median());
    destroyTarget(target);
    destroySource(source);
}

} // namespace

int main(int argc, char **argv) {
    int iterations = 10;
    bool skipTiming = false;
    bool skipParity = false;
    std::string inputPath;
    int inputWidth = 0;
    int inputHeight = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--iterations" && i + 1 < argc) {
            iterations = std::max(1, std::atoi(argv[++i]));
        } else if (arg == "--input" && i + 1 < argc) {
            inputPath = argv[++i];
        } else if (arg == "--input-size" && i + 1 < argc) {
            std::sscanf(argv[++i], "%dx%d", &inputWidth, &inputHeight);
        } else if (arg == "--skip-timing") {
            skipTiming = true;
        } else if (arg == "--skip-parity") {
            skipParity = true;
        } else {
            std::fprintf(stderr, "usage: SpektraBridgeHarness [--iterations N] [--input file.raw --input-size WxH] "
                                 "[--skip-timing] [--skip-parity]\n");
            return 2;
        }
    }

    HWND window = nullptr;
    HDC dc = nullptr;
    HGLRC context = nullptr;
    if (!createContext(window, dc, context) || !gGl.load()) {
        std::fprintf(stderr, "Unable to create a GL 4.5 context.\n");
        return 1;
    }
    glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
    gGl.glDebugMessageCallback(debugCallback, nullptr);
    std::printf("GL: %s / %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));

    spektraspa::GlVkBridge bridge;
    std::string error;
    if (!bridge.init(error)) {
        std::fprintf(stderr, "bridge init failed: %s\n", error.c_str());
        return 1;
    }
    std::printf("Bridge device: %s\n", bridge.deviceDescription().c_str());
    spektrafilm::VulkanRenderer cpu;   // created after the bridge: shares its (LUID-selected) backend
    if (!cpu.isAvailable()) {
        std::fprintf(stderr, "CPU-path renderer unavailable: %s\n", cpu.lastError().c_str());
        return 1;
    }

    if (!skipParity) {
        std::printf("\n== Parity: bridge vs CPU path VulkanRenderer::render() (RGB abs diff) ==\n");
        Source hd = makeSource(1920, 1080, makeSyntheticHalf(1920, 1080, 1u));
        parityCase(bridge, cpu, hd, "1080p core", false, false, 0.0);
        parityCase(bridge, cpu, hd, "1080p full", true, false, 0.0);
        parityCase(bridge, cpu, hd, "1080p full t=1.5", true, false, 1.5);
        parityCase(bridge, cpu, hd, "1080p core autoExposure", false, true, 0.0);
        parityCase(bridge, cpu, hd, "1080p full autoExposure", true, true, 0.25);
        {
            spektrafilm::RenderParams median = makeParams(false, true);
            median.autoExposureMethod = spektrafilm::AutoExposureMethod::Median;
            Target target = makeTarget(hd.width, hd.height);
            if (bridge.process(hd.texture, hd.width, hd.height, median, 0.0, target.fbo, error)) {
                std::printf("  1080p median metering: EV bridge %.6f cpu %.6f\n", bridge.lastTimings().autoExposureEv,
                            cpuPathEv(hd, median));
                check(std::abs(bridge.lastTimings().autoExposureEv - cpuPathEv(hd, median)) <= 1.0e-4f,
                      "median-method EV agrees");
            }
            destroyTarget(target);
        }

        std::printf("\n== Size change mid-run: 1080p -> UHD -> 1080p ==\n");
        Source uhd = makeSource(3840, 2160, makeSyntheticHalf(3840, 2160, 2u));
        parityCase(bridge, cpu, uhd, "UHD full", true, false, 0.5);
        parityCase(bridge, cpu, uhd, "UHD core autoExposure", false, true, 0.5);
        parityCase(bridge, cpu, hd, "1080p full (back)", true, false, 0.5);
        {
            // Odd size (not a multiple of the workgroup sizes).
            Source odd = makeSource(1001, 517, makeSyntheticHalf(1001, 517, 3u));
            parityCase(bridge, cpu, odd, "1001x517 full autoExposure", true, true, 0.0);
            destroySource(odd);
        }
        bridge.setSyncMode(spektraspa::BridgeSyncMode::Semaphores);
        parityCase(bridge, cpu, uhd, "UHD full (semaphore sync)", true, false, 0.5);
        parityCase(bridge, cpu, hd, "1080p full autoExp (semaphore sync)", true, true, 0.5);
        std::printf("  sync mode in use: %s\n",
                    bridge.syncMode() == spektraspa::BridgeSyncMode::Semaphores ? "semaphores" : "glFinish");
        bridge.setSyncMode(spektraspa::BridgeSyncMode::Finish);

        if (!inputPath.empty()) {
            std::ifstream file(inputPath, std::ios::binary);
            std::vector<float> pixels(static_cast<size_t>(inputWidth) * inputHeight * 4u);
            if (!file || inputWidth <= 0 || inputHeight <= 0 ||
                !file.read(reinterpret_cast<char *>(pixels.data()), static_cast<std::streamsize>(pixels.size() * 4u))) {
                std::printf("  could not read %s as %dx%d float RGBA\n", inputPath.c_str(), inputWidth, inputHeight);
                gAllOk = false;
            } else {
                std::vector<uint16_t> half(pixels.size());
                for (size_t i = 0; i < pixels.size(); ++i) {
                    half[i] = floatToHalf(pixels[i]);
                }
                Source input = makeSource(inputWidth, inputHeight, half);
                parityCase(bridge, cpu, input, "--input full", true, false, 0.0);
                parityCase(bridge, cpu, input, "--input core autoExposure", false, true, 0.0);
                destroySource(input);
            }
        }

        std::printf("\n== Host GL state quirks ==\n");
        {
            // Leave a PBO bound on both pixel targets, odd alignment, a foreign FBO bound,
            // a non-default viewport and texture unit: all must survive process().
            GLuint pbo = 0;
            gGl.glCreateBuffers(1, &pbo);
            gGl.glNamedBufferStorage(pbo, 1024, nullptr, GL_DYNAMIC_STORAGE_BIT);
            Target foreign = makeTarget(64, 64);
            Target target = makeTarget(hd.width, hd.height);
            gGl.glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo);
            gGl.glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pbo);
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
            gGl.glBindFramebuffer(GL_FRAMEBUFFER, foreign.fbo);
            glViewport(3, 5, 17, 19);
            gGl.glActiveTexture(0x84C0 /*GL_TEXTURE0*/);
            glBindTexture(GL_TEXTURE_2D, foreign.texture);   // the bridge borrows unit 0
            GLint unit0Before = 0;
            glGetIntegerv(0x8069 /*GL_TEXTURE_BINDING_2D*/, &unit0Before);
            gGl.glActiveTexture(0x84C3 /*GL_TEXTURE3*/);
            glEnable(GL_SCISSOR_TEST);
            glScissor(0, 0, 4, 4);   // the bridge must not be clipped by the host scissor
            const QuirkState before = captureState();
            const spektrafilm::RenderParams params = makeParams(true, true);
            const bool ok = bridge.process(hd.texture, hd.width, hd.height, params, 0.0, target.fbo, error);
            const QuirkState after = captureState();
            const bool scissorKept = glIsEnabled(GL_SCISSOR_TEST) == GL_TRUE;
            gGl.glActiveTexture(0x84C0 /*GL_TEXTURE0*/);
            GLint unit0After = 0;
            glGetIntegerv(0x8069 /*GL_TEXTURE_BINDING_2D*/, &unit0After);
            check(unit0After == unit0Before && after.activeTexture == 0x84C3, "texture unit 0 binding + active unit restored");
            check(ok, "process() with a PBO left bound");
            check(before == after, "PBO / pixel store / FBO / viewport / texture bindings restored");
            check(scissorKept, "scissor test state restored");
            glDisable(GL_SCISSOR_TEST);
            gGl.glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
            gGl.glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
            glPixelStorei(GL_PACK_ALIGNMENT, 4);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            gGl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
            std::vector<float> cpuOut;
            if (ok && cpuRender(cpu, hd, params, 0.0, cpuOut)) {
                const Diff diff = compareRgb(readTarget(target), cpuOut);
                std::printf("  quirk-run parity: max %.3g mean %.3g\n", diff.maxAbs, diff.meanAbs);
                check(diff.maxAbs <= 1.0e-3, "output complete despite host scissor/PBO");
            }
            destroyTarget(foreign);
            destroyTarget(target);
            gGl.glDeleteBuffers(1, &pbo);
        }

        std::printf("\n== Second GL context ==\n");
        {
            // Shared context (same share group): textures/buffers/programs are shared, FBOs
            // are not. The bridge must work there (it creates its FBO per call).
            HGLRC shared = gCreateContextAttribs(dc, context, kContextAttributes);
            HGLRC isolated = gCreateContextAttribs(dc, nullptr, kContextAttributes);
            check(shared && isolated, "second contexts created");
            if (shared && isolated) {
                wglMakeCurrent(dc, shared);
                parityCase(bridge, cpu, hd, "1080p full in a shared context", true, true, 0.75);
                parityCase(bridge, cpu, uhd, "UHD core in a shared context (realloc)", false, false, 0.75);
                wglMakeCurrent(dc, context);
                parityCase(bridge, cpu, hd, "1080p full back in the init context", true, false, 0.75);
                wglMakeCurrent(dc, isolated);
                std::string isolatedError;
                GLuint fakeTexture = 0;
                gGl.glCreateTextures(GL_TEXTURE_2D, 1, &fakeTexture);
                gGl.glTextureStorage2D(fakeTexture, 1, GL_RGBA16F, 64, 64);
                const bool rejected = !bridge.process(fakeTexture, 64, 64, makeParams(false, false), 0.0, 0,
                                                      isolatedError);
                std::printf("  non-shared context: %s\n", rejected ? isolatedError.c_str() : "accepted (!)");
                check(rejected, "non-shared context rejected cleanly");
                glDeleteTextures(1, &fakeTexture);
                wglMakeCurrent(dc, context);
                parityCase(bridge, cpu, hd, "1080p full after the rejected call", true, false, 0.75);
            }
            if (shared) wglDeleteContext(shared);
            if (isolated) wglDeleteContext(isolated);
        }
        destroySource(uhd);
        destroySource(hd);
    }

    if (!skipTiming) {
        std::printf("\n== Timing (ms, mean of %d iterations after a discarded first; bridge timings use glFinish "
                    "boundaries) ==\n",
                    iterations);
        timingCase(bridge, cpu, 1920, 1080, false, iterations);
        timingCase(bridge, cpu, 1920, 1080, true, iterations);
        timingCase(bridge, cpu, 3840, 2160, false, iterations);
        timingCase(bridge, cpu, 3840, 2160, true, iterations);
    }

    bridge.shutdown();
    wglMakeCurrent(nullptr, nullptr);
    wglDeleteContext(context);
    ReleaseDC(window, dc);
    DestroyWindow(window);
    std::printf("\n%s (GL debug errors: %d)\n", gAllOk ? "ALL CHECKS PASSED" : "SOME CHECKS FAILED", gGlErrorsReported);
    return gAllOk ? 0 : 1;
}
