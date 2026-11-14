// GL <-> Vulkan bridge (see GlVkBridge.h).
//
// Data path per process() call, all on the GPU:
//   1. A compute shader texelFetch()es the input texture (any RGBA format, half -> float
//      exact) and writes float RGBA into the GL view of the exported Vulkan input buffer.
//      (glGetTextureSubImage into that buffer as a PIXEL_PACK_BUFFER was measured at
//      39 ms for UHD on NVIDIA 595: the driver routes the imported buffer through host
//      memory. The compute copy is far cheaper.)
//   2. Optional auto exposure: a tiny compute shader gathers the renderer's metering preview
//      (<= 256 px long edge, nearest, same integer index math as the CPU path) from that
//      buffer; ~0.6 MB is read back and metered with spektrafilm::measureAutoExposureEvRgba.
//   3. GL -> Vulkan sync (glFinish, or GL_EXT_semaphore signal), VulkanRenderer::renderDevice:
//      input buffer -> passes -> output buffer, then the renderer's fence wait.
//   4. (Semaphores: glWaitSemaphoreEXT) output buffer -> own RGBA32F texture
//      (GL_PIXEL_UNPACK_BUFFER + glTextureSubImage2D), glBlitNamedFramebuffer into targetFbo.
//
// GL state: only DSA entry points are used for textures/framebuffers, so texture unit and
// framebuffer bindings are never changed. What is changed (pack/unpack buffer bindings and
// pixel store, active texture unit + unit 0 GL_TEXTURE_2D and sampler bindings, current
// program, SSBO bindings 0/1, scissor test, framebuffer sRGB, color mask) is saved first and
// restored before returning.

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
#include <cstdio>
#include <cstring>
#include <sstream>
#include <vector>

// ---- GL types/constants missing from the Windows GL 1.1 header ----------------------
typedef char GLchar;
typedef ptrdiff_t GLsizeiptr;
typedef ptrdiff_t GLintptr;
typedef unsigned __int64 GLuint64;
typedef struct __GLsync *GLsync;

#define GL_PIXEL_PACK_BUFFER 0x88EB
#define GL_PIXEL_UNPACK_BUFFER 0x88EC
#define GL_PIXEL_PACK_BUFFER_BINDING 0x88ED
#define GL_PIXEL_UNPACK_BUFFER_BINDING 0x88EF
#define GL_SHADER_STORAGE_BUFFER 0x90D2
#define GL_SHADER_STORAGE_BUFFER_BINDING 0x90D3
#define GL_SHADER_STORAGE_BUFFER_START 0x90D4
#define GL_SHADER_STORAGE_BUFFER_SIZE 0x90D5
#define GL_COMPUTE_SHADER 0x91B9
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_INFO_LOG_LENGTH 0x8B84
#define GL_CURRENT_PROGRAM 0x8B8D
#define GL_RGBA32F 0x8814
#define GL_FRAMEBUFFER 0x8D40
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_FRAMEBUFFER_SRGB 0x8DB9
#define GL_BUFFER_UPDATE_BARRIER_BIT 0x00000200
#define GL_MAP_READ_BIT 0x0001
#define GL_CLIENT_STORAGE_BIT 0x0200
#define GL_SHADER_STORAGE_BARRIER_BIT 0x00002000
#define GL_TEXTURE0 0x84C0
#define GL_ACTIVE_TEXTURE 0x84E0
#define GL_SAMPLER_BINDING 0x8919
#define GL_TEXTURE_BINDING_2D_QUERY 0x8069
#define GL_NUM_EXTENSIONS 0x821D
#define GL_MAJOR_VERSION 0x821B
#define GL_MINOR_VERSION 0x821C
#ifndef GL_PACK_IMAGE_HEIGHT
#define GL_PACK_SKIP_IMAGES 0x806B
#define GL_PACK_IMAGE_HEIGHT 0x806C
#define GL_UNPACK_SKIP_IMAGES 0x806D
#define GL_UNPACK_IMAGE_HEIGHT 0x806E
#endif
// GL_EXT_memory_object / _win32, GL_EXT_semaphore / _win32
#define GL_DEDICATED_MEMORY_OBJECT_EXT 0x9581
#define GL_HANDLE_TYPE_OPAQUE_WIN32_EXT 0x9587
#define GL_DEVICE_LUID_EXT 0x9599
#define GL_DEVICE_NODE_MASK_EXT 0x959A
#define GL_LUID_SIZE_EXT 8

#define BRIDGE_GL_FUNCTIONS(X) \
    X(void, glCreateMemoryObjectsEXT, (GLsizei, GLuint *)) \
    X(void, glDeleteMemoryObjectsEXT, (GLsizei, const GLuint *)) \
    X(void, glMemoryObjectParameterivEXT, (GLuint, GLenum, const GLint *)) \
    X(void, glImportMemoryWin32HandleEXT, (GLuint, GLuint64, GLenum, void *)) \
    X(void, glNamedBufferStorageMemEXT, (GLuint, GLsizeiptr, GLuint, GLuint64)) \
    X(void, glGetUnsignedBytevEXT, (GLenum, GLubyte *)) \
    X(void, glCreateBuffers, (GLsizei, GLuint *)) \
    X(void, glDeleteBuffers, (GLsizei, const GLuint *)) \
    X(GLboolean, glIsBuffer, (GLuint)) \
    X(GLboolean, glIsProgram, (GLuint)) \
    X(void, glBindBuffer, (GLenum, GLuint)) \
    X(void, glBindBufferBase, (GLenum, GLuint, GLuint)) \
    X(void, glBindBufferRange, (GLenum, GLuint, GLuint, GLintptr, GLsizeiptr)) \
    X(void, glNamedBufferStorage, (GLuint, GLsizeiptr, const void *, GLbitfield)) \
    X(void, glGetNamedBufferSubData, (GLuint, GLintptr, GLsizeiptr, void *)) \
    X(void, glActiveTexture, (GLenum)) \
    X(void, glCreateSamplers, (GLsizei, GLuint *)) \
    X(void, glDeleteSamplers, (GLsizei, const GLuint *)) \
    X(void, glSamplerParameteri, (GLuint, GLenum, GLint)) \
    X(void, glBindSampler, (GLuint, GLuint)) \
    X(void, glProgramUniform2i, (GLuint, GLint, GLint, GLint)) \
    X(void, glGetTextureLevelParameteriv, (GLuint, GLint, GLenum, GLint *)) \
    X(void, glCreateTextures, (GLenum, GLsizei, GLuint *)) \
    X(void, glTextureStorage2D, (GLuint, GLsizei, GLenum, GLsizei, GLsizei)) \
    X(void, glTextureSubImage2D, (GLuint, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
    X(void, glCreateFramebuffers, (GLsizei, GLuint *)) \
    X(void, glDeleteFramebuffers, (GLsizei, const GLuint *)) \
    X(void, glNamedFramebufferTexture, (GLuint, GLenum, GLuint, GLint)) \
    X(GLenum, glCheckNamedFramebufferStatus, (GLuint, GLenum)) \
    X(void, glBlitNamedFramebuffer, (GLuint, GLuint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)) \
    X(GLuint, glCreateShader, (GLenum)) \
    X(void, glShaderSource, (GLuint, GLsizei, const GLchar *const *, const GLint *)) \
    X(void, glCompileShader, (GLuint)) \
    X(void, glGetShaderiv, (GLuint, GLenum, GLint *)) \
    X(void, glGetShaderInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *)) \
    X(GLuint, glCreateProgram, (void)) \
    X(void, glAttachShader, (GLuint, GLuint)) \
    X(void, glLinkProgram, (GLuint)) \
    X(void, glGetProgramiv, (GLuint, GLenum, GLint *)) \
    X(void, glGetProgramInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *)) \
    X(void, glDeleteShader, (GLuint)) \
    X(void, glDeleteProgram, (GLuint)) \
    X(void, glUseProgram, (GLuint)) \
    X(GLint, glGetUniformLocation, (GLuint, const GLchar *)) \
    X(void, glProgramUniform4i, (GLuint, GLint, GLint, GLint, GLint, GLint)) \
    X(void, glDispatchCompute, (GLuint, GLuint, GLuint)) \
    X(void, glMemoryBarrier, (GLbitfield)) \
    X(void, glGetIntegeri_v, (GLenum, GLuint, GLint *)) \
    X(void, glGetInteger64i_v, (GLenum, GLuint, long long *)) \
    X(const GLubyte *, glGetStringi, (GLenum, GLuint))

#define BRIDGE_GL_SEMAPHORE_FUNCTIONS(X) \
    X(void, glGenSemaphoresEXT, (GLsizei, GLuint *)) \
    X(void, glDeleteSemaphoresEXT, (GLsizei, const GLuint *)) \
    X(void, glImportSemaphoreWin32HandleEXT, (GLuint, GLenum, void *)) \
    X(void, glSignalSemaphoreEXT, (GLuint, GLuint, const GLuint *, GLuint, const GLuint *, const GLenum *)) \
    X(void, glWaitSemaphoreEXT, (GLuint, GLuint, const GLuint *, GLuint, const GLuint *, const GLenum *))

namespace spektraspa {
namespace {

using Clock = std::chrono::steady_clock;

double msSince(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

struct GlApi {
#define BRIDGE_DECLARE(ret, name, args) ret(APIENTRY *name) args = nullptr;
    BRIDGE_GL_FUNCTIONS(BRIDGE_DECLARE)
    BRIDGE_GL_SEMAPHORE_FUNCTIONS(BRIDGE_DECLARE)
#undef BRIDGE_DECLARE
    bool semaphores = false;

    bool load(std::string &missing) {
        bool ok = true;
#define BRIDGE_LOAD(ret, name, args)                                                     \
    name = reinterpret_cast<ret(APIENTRY *) args>(wglGetProcAddress(#name));            \
    if (!name) {                                                                         \
        missing += std::string(missing.empty() ? "" : ", ") + #name;                     \
        ok = false;                                                                      \
    }
        BRIDGE_GL_FUNCTIONS(BRIDGE_LOAD)
#undef BRIDGE_LOAD
        semaphores = true;
#define BRIDGE_LOAD_OPTIONAL(ret, name, args)                                            \
    name = reinterpret_cast<ret(APIENTRY *) args>(wglGetProcAddress(#name));            \
    if (!name) {                                                                         \
        semaphores = false;                                                              \
    }
        BRIDGE_GL_SEMAPHORE_FUNCTIONS(BRIDGE_LOAD_OPTIONAL)
#undef BRIDGE_LOAD_OPTIONAL
        return ok;
    }
};

// Input texture -> float RGBA rows (row 0 first) in the shared input buffer.
// A sampler object with NEAREST filtering is bound with the texture so texelFetch works even
// when the host texture's own min filter expects mipmaps it does not have.
const char *kCopyInShader = R"(#version 430
layout(local_size_x = 16, local_size_y = 16) in;
layout(binding = 0) uniform sampler2D uSource;
layout(std430, binding = 0) writeonly buffer Dest { vec4 destPixels[]; };
uniform ivec2 uSize;
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= uSize.x || p.y >= uSize.y) {
        return;
    }
    destPixels[p.y * uSize.x + p.x] = texelFetch(uSource, p, 0);
}
)";

// Gathers the metering preview with the CPU path's exact nearest-index math
// (spektrafilm measureAutoExposureEv: sy = min(h-1, y*h/ph), sx = min(w-1, x*w/pw)).
const char *kMeterGatherShader = R"(#version 430
layout(local_size_x = 16, local_size_y = 16) in;
layout(std430, binding = 0) readonly buffer Source { vec4 sourcePixels[]; };
layout(std430, binding = 1) writeonly buffer Preview { vec4 previewPixels[]; };
uniform ivec4 uDims; // source width, source height, preview width, preview height
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= uDims.z || p.y >= uDims.w) {
        return;
    }
    int sy = min(uDims.y - 1, (p.y * uDims.y) / uDims.w);
    int sx = min(uDims.x - 1, (p.x * uDims.x) / uDims.z);
    previewPixels[p.y * uDims.z + p.x] = sourcePixels[sy * uDims.x + sx];
}
)";

constexpr int kMeterPreviewMaxPixels = 256 * 256;

// Saves every piece of GL state process() changes, restores it on destruction.
struct GlStateGuard {
    const GlApi &gl;
    GLint packBuffer = 0, unpackBuffer = 0;
    GLint pack[7] = {}, unpack[7] = {};
    GLint program = 0;
    GLint ssboGeneric = 0;
    GLint ssbo[2] = {};
    long long ssboStart[2] = {}, ssboSize[2] = {};
    GLboolean scissor = GL_FALSE, srgb = GL_FALSE;
    GLboolean colorMask[4] = {GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
    GLint activeTexture = GL_TEXTURE0;
    GLint unit0Texture2d = 0;
    GLint unit0Sampler = 0;
    static constexpr GLenum kPackNames[7] = {GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS,
                                             GL_PACK_SKIP_PIXELS, GL_PACK_IMAGE_HEIGHT, GL_PACK_SKIP_IMAGES,
                                             GL_PACK_SWAP_BYTES};
    static constexpr GLenum kUnpackNames[7] = {GL_UNPACK_ALIGNMENT, GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_ROWS,
                                               GL_UNPACK_SKIP_PIXELS, GL_UNPACK_IMAGE_HEIGHT,
                                               GL_UNPACK_SKIP_IMAGES, GL_UNPACK_SWAP_BYTES};

    explicit GlStateGuard(const GlApi &api) : gl(api) {
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &packBuffer);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpackBuffer);
        for (int i = 0; i < 7; ++i) {
            glGetIntegerv(kPackNames[i], &pack[i]);
            glGetIntegerv(kUnpackNames[i], &unpack[i]);
        }
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &ssboGeneric);
        for (GLuint i = 0; i < 2; ++i) {
            gl.glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, i, &ssbo[i]);
            gl.glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START, i, &ssboStart[i]);
            gl.glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE, i, &ssboSize[i]);
        }
        scissor = glIsEnabled(GL_SCISSOR_TEST);
        srgb = glIsEnabled(GL_FRAMEBUFFER_SRGB);
        glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
        gl.glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D_QUERY, &unit0Texture2d);
        glGetIntegerv(GL_SAMPLER_BINDING, &unit0Sampler);

        // Neutral state for our own transfers (the host may leave a PBO bound).
        gl.glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        gl.glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        for (int i = 0; i < 7; ++i) {
            glPixelStorei(kPackNames[i], i == 0 ? 4 : 0);
            glPixelStorei(kUnpackNames[i], i == 0 ? 4 : 0);
        }
    }

    ~GlStateGuard() {
        for (int i = 0; i < 7; ++i) {
            glPixelStorei(kPackNames[i], pack[i]);
            glPixelStorei(kUnpackNames[i], unpack[i]);
        }
        gl.glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(packBuffer));
        gl.glBindBuffer(GL_PIXEL_UNPACK_BUFFER, static_cast<GLuint>(unpackBuffer));
        gl.glUseProgram(static_cast<GLuint>(program));
        for (GLuint i = 0; i < 2; ++i) {
            if (ssbo[i] != 0 && ssboSize[i] != 0) {
                gl.glBindBufferRange(GL_SHADER_STORAGE_BUFFER, i, static_cast<GLuint>(ssbo[i]),
                                     static_cast<GLintptr>(ssboStart[i]), static_cast<GLsizeiptr>(ssboSize[i]));
            } else {
                gl.glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, static_cast<GLuint>(ssbo[i]));
            }
        }
        gl.glBindBuffer(GL_SHADER_STORAGE_BUFFER, static_cast<GLuint>(ssboGeneric));
        if (scissor) {
            glEnable(GL_SCISSOR_TEST);
        } else {
            glDisable(GL_SCISSOR_TEST);
        }
        if (srgb) {
            glEnable(GL_FRAMEBUFFER_SRGB);
        } else {
            glDisable(GL_FRAMEBUFFER_SRGB);
        }
        glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
        gl.glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(unit0Texture2d));
        gl.glBindSampler(0, static_cast<GLuint>(unit0Sampler));
        gl.glActiveTexture(static_cast<GLenum>(activeTexture));
    }
};
constexpr GLenum GlStateGuard::kPackNames[7];
constexpr GLenum GlStateGuard::kUnpackNames[7];

bool hasGlExtension(const GlApi &gl, const char *name) {
    GLint count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (GLint i = 0; i < count; ++i) {
        const char *extension = reinterpret_cast<const char *>(gl.glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
        if (extension && std::strcmp(extension, name) == 0) {
            return true;
        }
    }
    return false;
}

std::string luidText(const uint8_t *luid) {
    char text[32] = {};
    std::snprintf(text, sizeof(text), "%02x%02x%02x%02x-%02x%02x%02x%02x", luid[7], luid[6], luid[5], luid[4],
                  luid[3], luid[2], luid[1], luid[0]);
    return text;
}

} // namespace

struct GlVkBridge::Impl {
    GlApi gl;
    std::unique_ptr<spektrafilm::VulkanRenderer> renderer;
    bool ready = false;
    HGLRC initContext = nullptr;
    std::string device;
    BridgeTimings timings;
    BridgeSyncMode requestedSync = BridgeSyncMode::Finish;
    bool finishAfterCopyOut = true;

    // Shared (share-group) GL objects created in the init context.
    int width = 0;
    int height = 0;
    GLuint inputMemory = 0, outputMemory = 0;
    GLuint inputBuffer = 0, outputBuffer = 0;
    GLuint outputTexture = 0;
    GLuint inputReadySemaphore = 0, outputReadySemaphore = 0;
    bool semaphoresImported = false;
    GLuint copyInProgram = 0;
    GLint copyInSizeLocation = -1;
    GLuint copyInSampler = 0;
    GLuint meterProgram = 0;
    GLint meterDimsLocation = -1;
    GLuint meterBuffer = 0;
    std::vector<float> meterPixels;

    bool semaphoreModeActive() const {
        return requestedSync == BridgeSyncMode::Semaphores && semaphoresImported;
    }

    void drainGl() {
        glFinish();
    }

    void deleteSizedGlObjects() {
        if (inputBuffer || outputBuffer || outputTexture) {
            drainGl();
        }
        GLuint buffers[2] = {inputBuffer, outputBuffer};
        if (inputBuffer || outputBuffer) {
            gl.glDeleteBuffers(2, buffers);
        }
        GLuint memories[2] = {inputMemory, outputMemory};
        if (inputMemory || outputMemory) {
            gl.glDeleteMemoryObjectsEXT(2, memories);
        }
        if (outputTexture) {
            glDeleteTextures(1, &outputTexture);
        }
        inputBuffer = outputBuffer = inputMemory = outputMemory = outputTexture = 0;
        width = height = 0;
    }

    void deleteSemaphores() {
        if (semaphoresImported && gl.glDeleteSemaphoresEXT) {
            drainGl();
            GLuint semaphores[2] = {inputReadySemaphore, outputReadySemaphore};
            gl.glDeleteSemaphoresEXT(2, semaphores);
        }
        inputReadySemaphore = outputReadySemaphore = 0;
        semaphoresImported = false;
    }

    // After any failure the cross-API state (binary semaphore balance, ownership) is unknown:
    // drop every shared object on both sides; the next process() re-creates them.
    void resetInterop() {
        deleteSizedGlObjects();
        deleteSemaphores();
        if (renderer) {
            renderer->releaseDeviceIo();
        }
    }

    bool importBuffer(const spektrafilm::DeviceIoBufferInfo &info, GLuint &memory, GLuint &buffer,
                      std::string &error) {
        gl.glCreateMemoryObjectsEXT(1, &memory);
        if (info.dedicated) {
            const GLint dedicated = GL_TRUE;
            gl.glMemoryObjectParameterivEXT(memory, GL_DEDICATED_MEMORY_OBJECT_EXT, &dedicated);
        }
        gl.glImportMemoryWin32HandleEXT(memory, info.allocationSize, GL_HANDLE_TYPE_OPAQUE_WIN32_EXT,
                                        info.win32Handle);
        gl.glCreateBuffers(1, &buffer);
        gl.glNamedBufferStorageMemEXT(buffer, static_cast<GLsizeiptr>(info.byteSize), memory, 0);
        const GLenum glError = glGetError();
        // OPAQUE_WIN32 import does not take ownership of the NT handle.
        CloseHandle(static_cast<HANDLE>(info.win32Handle));
        if (glError != GL_NO_ERROR) {
            error = "GL import of the Vulkan buffer failed (GL error 0x" + std::to_string(glError) + ").";
            return false;
        }
        return true;
    }

    bool ensureSizedObjects(int w, int h, std::string &error) {
        spektrafilm::DeviceIoBuffers buffers;
        bool created = false;
        if (w != width || h != height) {
            deleteSizedGlObjects();   // GL lets go of the old memory before Vulkan frees it
        }
        if (!renderer->ensureDeviceIoBuffers(w, h, buffers, created)) {
            error = "Vulkan device I/O buffers: " + renderer->lastError();
            return false;
        }
        if (!created && inputBuffer && outputBuffer && outputTexture) {
            return true;
        }
        if (!created) {
            // GL objects missing but Vulkan kept its buffers (cannot re-export): start over.
            deleteSemaphores();
            renderer->releaseDeviceIo();
            if (!renderer->ensureDeviceIoBuffers(w, h, buffers, created) || !created) {
                error = "Vulkan device I/O buffers: " + renderer->lastError();
                return false;
            }
        }
        deleteSizedGlObjects();
        while (glGetError() != GL_NO_ERROR) {
        }
        std::string importError;
        const bool inputOk = importBuffer(buffers.input, inputMemory, inputBuffer, importError);
        const bool outputOk = importBuffer(buffers.output, outputMemory, outputBuffer, importError);
        if (!inputOk || !outputOk) {
            error = importError;
            return false;
        }
        gl.glCreateTextures(GL_TEXTURE_2D, 1, &outputTexture);
        gl.glTextureStorage2D(outputTexture, 1, GL_RGBA32F, w, h);
        width = w;
        height = h;
        timings.reallocated = true;
        return true;
    }

    void ensureSemaphores() {
        if (requestedSync != BridgeSyncMode::Semaphores || semaphoresImported || !gl.semaphores) {
            return;
        }
        spektrafilm::DeviceIoSemaphores handles;
        if (!renderer->createDeviceIoSemaphores(handles)) {
            std::fprintf(stderr, "[SpektraSpa] external semaphores unavailable (%s); using glFinish sync\n",
                         renderer->lastError().c_str());
            return;
        }
        while (glGetError() != GL_NO_ERROR) {
        }
        gl.glGenSemaphoresEXT(1, &inputReadySemaphore);
        gl.glGenSemaphoresEXT(1, &outputReadySemaphore);
        gl.glImportSemaphoreWin32HandleEXT(inputReadySemaphore, GL_HANDLE_TYPE_OPAQUE_WIN32_EXT,
                                           handles.inputReadyWin32Handle);
        gl.glImportSemaphoreWin32HandleEXT(outputReadySemaphore, GL_HANDLE_TYPE_OPAQUE_WIN32_EXT,
                                           handles.outputReadyWin32Handle);
        CloseHandle(static_cast<HANDLE>(handles.inputReadyWin32Handle));
        CloseHandle(static_cast<HANDLE>(handles.outputReadyWin32Handle));
        semaphoresImported = glGetError() == GL_NO_ERROR;
        if (!semaphoresImported) {
            GLuint semaphores[2] = {inputReadySemaphore, outputReadySemaphore};
            gl.glDeleteSemaphoresEXT(2, semaphores);
            inputReadySemaphore = outputReadySemaphore = 0;
            std::fprintf(stderr, "[SpektraSpa] GL semaphore import failed; using glFinish sync\n");
        }
    }

    bool compileCompute(const char *source, const char *name, GLuint &program, std::string &error) {
        const GLuint shader = gl.glCreateShader(GL_COMPUTE_SHADER);
        gl.glShaderSource(shader, 1, &source, nullptr);
        gl.glCompileShader(shader);
        GLint status = 0;
        gl.glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
        if (!status) {
            char log[2048] = {};
            gl.glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
            gl.glDeleteShader(shader);
            error = std::string(name) + " shader compile failed: " + log;
            return false;
        }
        program = gl.glCreateProgram();
        gl.glAttachShader(program, shader);
        gl.glLinkProgram(program);
        gl.glDeleteShader(shader);
        gl.glGetProgramiv(program, GL_LINK_STATUS, &status);
        if (!status) {
            char log[2048] = {};
            gl.glGetProgramInfoLog(program, sizeof(log), nullptr, log);
            gl.glDeleteProgram(program);
            program = 0;
            error = std::string(name) + " program link failed: " + log;
            return false;
        }
        return true;
    }

    bool createPrograms(std::string &error) {
        if (!compileCompute(kCopyInShader, "Copy-in", copyInProgram, error) ||
            !compileCompute(kMeterGatherShader, "Meter", meterProgram, error)) {
            return false;
        }
        copyInSizeLocation = gl.glGetUniformLocation(copyInProgram, "uSize");
        meterDimsLocation = gl.glGetUniformLocation(meterProgram, "uDims");
        gl.glCreateSamplers(1, &copyInSampler);
        gl.glSamplerParameteri(copyInSampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        gl.glSamplerParameteri(copyInSampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        gl.glCreateBuffers(1, &meterBuffer);
        gl.glNamedBufferStorage(meterBuffer, kMeterPreviewMaxPixels * 16, nullptr, GL_MAP_READ_BIT | GL_CLIENT_STORAGE_BIT);
        return true;
    }

    void deletePrograms() {
        if (copyInProgram) {
            gl.glDeleteProgram(copyInProgram);
        }
        if (meterProgram) {
            gl.glDeleteProgram(meterProgram);
        }
        if (copyInSampler) {
            gl.glDeleteSamplers(1, &copyInSampler);
        }
        if (meterBuffer) {
            gl.glDeleteBuffers(1, &meterBuffer);
        }
        copyInProgram = meterProgram = copyInSampler = meterBuffer = 0;
    }

    // Input texture -> shared input buffer (GPU compute). Texture unit 0 is used; GlStateGuard
    // restores its GL_TEXTURE_2D and sampler bindings and the active unit.
    void copyIn(GLuint inputTexture) {
        gl.glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, inputTexture);
        gl.glBindSampler(0, copyInSampler);
        gl.glUseProgram(copyInProgram);
        gl.glProgramUniform2i(copyInProgram, copyInSizeLocation, width, height);
        gl.glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, inputBuffer);
        gl.glDispatchCompute(static_cast<GLuint>((width + 15) / 16), static_cast<GLuint>((height + 15) / 16), 1);
        // SSBO writes are incoherent: make them visible to the meter shader and to the
        // Vulkan queue (glFinish / glSignalSemaphoreEXT follow).
        gl.glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
    }

    // Gathers the preview from the shared input buffer and meters it with the renderer's math.
    float meter(const spektrafilm::RenderParams &params) {
        int32_t previewWidth = 0;
        int32_t previewHeight = 0;
        spektrafilm::autoExposurePreviewSize(width, height, previewWidth, previewHeight);
        const size_t previewPixels = static_cast<size_t>(previewWidth) * static_cast<size_t>(previewHeight);
        if (previewPixels == 0 || previewPixels > static_cast<size_t>(kMeterPreviewMaxPixels)) {
            return 0.0f;
        }
        gl.glUseProgram(meterProgram);
        gl.glProgramUniform4i(meterProgram, meterDimsLocation, width, height, previewWidth, previewHeight);
        gl.glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, inputBuffer);
        gl.glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, meterBuffer);
        gl.glDispatchCompute(static_cast<GLuint>((previewWidth + 15) / 16), static_cast<GLuint>((previewHeight + 15) / 16), 1);
        gl.glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
        meterPixels.resize(previewPixels * 4u);
        gl.glGetNamedBufferSubData(meterBuffer, 0, static_cast<GLsizeiptr>(previewPixels * 16u), meterPixels.data());
        return spektrafilm::measureAutoExposureEvRgba(meterPixels.data(), previewWidth, previewHeight, params);
    }
};

GlVkBridge::GlVkBridge() : impl_(std::make_unique<Impl>()) {}

GlVkBridge::~GlVkBridge() {
    // GL objects can only be freed with a context current; without one they are leaked
    // (the process is usually exiting). Vulkan resources are always freed.
    if (impl_ && impl_->ready && wglGetCurrentContext()) {
        shutdown();
    }
}

bool GlVkBridge::init(std::string &error) {
    Impl &impl = *impl_;
    if (impl.ready) {
        return true;
    }
    if (!wglGetCurrentContext()) {
        error = "No GL context is current.";
        return false;
    }
    std::string missing;
    if (!impl.gl.load(missing)) {
        error = "Missing GL entry points (GL 4.5 + GL_EXT_memory_object_win32 needed): " + missing;
        return false;
    }
    if (!hasGlExtension(impl.gl, "GL_EXT_memory_object") || !hasGlExtension(impl.gl, "GL_EXT_memory_object_win32")) {
        error = "GL_EXT_memory_object_win32 is not supported by this GL context.";
        return false;
    }
    impl.gl.semaphores = impl.gl.semaphores && hasGlExtension(impl.gl, "GL_EXT_semaphore") &&
                         hasGlExtension(impl.gl, "GL_EXT_semaphore_win32");

    // Device selection: the Vulkan device must be the GL device (LUID match).
    uint8_t glLuid[GL_LUID_SIZE_EXT] = {};
    while (glGetError() != GL_NO_ERROR) {
    }
    impl.gl.glGetUnsignedBytevEXT(GL_DEVICE_LUID_EXT, glLuid);
    GLint nodeMask = 0;
    glGetIntegerv(GL_DEVICE_NODE_MASK_EXT, &nodeMask);
    if (glGetError() != GL_NO_ERROR) {
        error = "Unable to read GL_DEVICE_LUID_EXT.";
        return false;
    }
    spektrafilm::setPreferredVulkanDeviceLuid(glLuid);
    impl.renderer = std::make_unique<spektrafilm::VulkanRenderer>();
    if (!impl.renderer->isAvailable()) {
        error = "Vulkan renderer unavailable: " + impl.renderer->lastError();
        impl.renderer.reset();
        return false;
    }
    uint8_t vkLuid[8] = {};
    bool luidValid = false;
    std::string vkName;
    impl.renderer->deviceIdentity(vkLuid, luidValid, vkName);
    if (!luidValid || std::memcmp(vkLuid, glLuid, 8) != 0) {
        error = "The Vulkan device (" + vkName + ", LUID " + luidText(vkLuid) +
                ") is not the GL device (LUID " + luidText(glLuid) +
                "); the shared Vulkan backend was created before the bridge.";
        impl.renderer.reset();
        return false;
    }
    if (!impl.createPrograms(error)) {
        impl.deletePrograms();
        impl.renderer.reset();
        return false;
    }
    const char *glRenderer = reinterpret_cast<const char *>(glGetString(GL_RENDERER));
    impl.device = vkName + ", GL \"" + (glRenderer ? glRenderer : "?") + "\", LUID " + luidText(glLuid) +
                  ", node mask " + std::to_string(nodeMask);
    std::fprintf(stderr, "[SpektraSpa] Vulkan device: %s\n", impl.device.c_str());
    impl.initContext = wglGetCurrentContext();
    impl.ready = true;
    return true;
}

bool GlVkBridge::isReady() const {
    return impl_->ready;
}

bool GlVkBridge::process(uint32_t inputTex, int width, int height, const spektrafilm::RenderParams &params,
                         double time, uint32_t targetFbo, std::string &error) {
    Impl &impl = *impl_;
    const Clock::time_point start = Clock::now();
    impl.timings = {};
    if (!impl.ready) {
        error = "GlVkBridge is not initialised.";
        return false;
    }
    if (width <= 0 || height <= 0 || inputTex == 0) {
        error = "Invalid input texture or size.";
        return false;
    }
    // Shared objects live in the init context's share group. Another context must be in that
    // group (names are per share group; checking two object kinds makes a false match unlikely).
    if (wglGetCurrentContext() != impl.initContext &&
        (!impl.gl.glIsProgram(impl.copyInProgram) || !impl.gl.glIsBuffer(impl.meterBuffer) ||
         (impl.inputBuffer && !impl.gl.glIsBuffer(impl.inputBuffer)))) {
        error = "The current GL context does not share objects with the context GlVkBridge was initialised in.";
        return false;
    }
    GLint textureWidth = 0;
    GLint textureHeight = 0;
    impl.gl.glGetTextureLevelParameteriv(inputTex, 0, GL_TEXTURE_WIDTH, &textureWidth);
    impl.gl.glGetTextureLevelParameteriv(inputTex, 0, GL_TEXTURE_HEIGHT, &textureHeight);
    if (textureWidth < width || textureHeight < height) {
        error = "Input texture is " + std::to_string(textureWidth) + "x" + std::to_string(textureHeight) +
                ", smaller than the requested " + std::to_string(width) + "x" + std::to_string(height) + ".";
        return false;
    }

    GlStateGuard guard(impl.gl);
    if (!impl.ensureSizedObjects(width, height, error)) {
        impl.resetInterop();
        return false;
    }
    impl.ensureSemaphores();
    const bool useSemaphores = impl.semaphoreModeActive();
    while (glGetError() != GL_NO_ERROR) {
    }

    // 1. input texture -> shared input buffer (compute copy, exact half -> float).
    Clock::time_point phase = Clock::now();
    impl.copyIn(inputTex);
    GLenum glError = glGetError();
    if (glError != GL_NO_ERROR) {
        error = "Copy of the input texture into the shared buffer failed (GL error " + std::to_string(glError) + ").";
        return false;
    }
    if (!useSemaphores) {
        glFinish();
    }
    impl.timings.copyInMs = msSince(phase);

    // 2. auto exposure (GPU gather of the metering preview, CPU meter on ~0.6 MB).
    spektrafilm::DeviceRenderOptions options;
    if (params.autoExposure) {
        phase = Clock::now();
        options.autoExposureEv = impl.meter(params);
        impl.timings.autoExposureEv = options.autoExposureEv;
        impl.timings.meterMs = msSince(phase);
    }

    // 3. Vulkan passes.
    phase = Clock::now();
    if (useSemaphores) {
        impl.gl.glSignalSemaphoreEXT(impl.inputReadySemaphore, 1, &impl.inputBuffer, 0, nullptr, nullptr);
        glFlush();
        options.waitInputReady = true;
        options.signalOutputReady = true;
    }
    if (!impl.renderer->renderDevice(params, time, options)) {
        error = "Vulkan render failed: " + impl.renderer->lastError();
        impl.resetInterop();
        return false;
    }
    impl.timings.vulkanMs = msSince(phase);
    impl.timings.passCount = impl.renderer->lastDiagnostics().passCount;
    impl.timings.vulkanCommandMs = impl.renderer->lastDiagnostics().commandBufferMs;

    // 4. shared output buffer -> own RGBA32F texture -> target FBO (no flip).
    phase = Clock::now();
    if (useSemaphores) {
        impl.gl.glWaitSemaphoreEXT(impl.outputReadySemaphore, 1, &impl.outputBuffer, 0, nullptr, nullptr);
    }
    impl.gl.glBindBuffer(GL_PIXEL_UNPACK_BUFFER, impl.outputBuffer);
    impl.gl.glTextureSubImage2D(impl.outputTexture, 0, 0, 0, width, height, GL_RGBA, GL_FLOAT, nullptr);
    impl.gl.glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);

    GLuint readFbo = 0;  // per call: FBOs are not shared between contexts
    impl.gl.glCreateFramebuffers(1, &readFbo);
    impl.gl.glNamedFramebufferTexture(readFbo, GL_COLOR_ATTACHMENT0, impl.outputTexture, 0);
    const GLenum status = impl.gl.glCheckNamedFramebufferStatus(readFbo, GL_READ_FRAMEBUFFER);
    if (status == GL_FRAMEBUFFER_COMPLETE) {
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_FRAMEBUFFER_SRGB);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        impl.gl.glBlitNamedFramebuffer(readFbo, targetFbo, 0, 0, width, height, 0, 0, width, height,
                                       GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    impl.gl.glDeleteFramebuffers(1, &readFbo);
    glError = glGetError();
    if (status != GL_FRAMEBUFFER_COMPLETE || glError != GL_NO_ERROR) {
        error = status != GL_FRAMEBUFFER_COMPLETE
                    ? "Output framebuffer incomplete."
                    : "Copy-out to the target framebuffer failed (GL error " + std::to_string(glError) + ").";
        return false;
    }
    if (impl.finishAfterCopyOut) {
        glFinish();
    }
    impl.timings.copyOutMs = msSince(phase);
    impl.timings.totalMs = msSince(start);
    return true;
}

const BridgeTimings &GlVkBridge::lastTimings() const {
    return impl_->timings;
}

std::string GlVkBridge::deviceDescription() const {
    std::string text = impl_->device;
    if (impl_->ready) {
        text += impl_->semaphoreModeActive() ? ", sync: GL_EXT_semaphore" : ", sync: glFinish";
    }
    return text;
}

void GlVkBridge::releaseTransient() {
    Impl &impl = *impl_;
    if (!impl.ready) {
        return;
    }
    impl.resetInterop();
    impl.renderer->releaseTransientResources();
}

void GlVkBridge::shutdown() {
    Impl &impl = *impl_;
    if (!impl.ready) {
        return;
    }
    impl.resetInterop();
    impl.deletePrograms();
    impl.renderer.reset();
    impl.ready = false;
}

void GlVkBridge::setSyncMode(BridgeSyncMode mode) {
    impl_->requestedSync = mode;
}

BridgeSyncMode GlVkBridge::syncMode() const {
    return impl_->semaphoreModeActive() ? BridgeSyncMode::Semaphores : BridgeSyncMode::Finish;
}

void GlVkBridge::setFinishAfterCopyOut(bool enabled) {
    impl_->finishAfterCopyOut = enabled;
}

const spektrafilm::RendererDiagnostics *GlVkBridge::lastRendererDiagnostics() const {
    return impl_->renderer ? &impl_->renderer->lastDiagnostics() : nullptr;
}

void GlVkBridge::setGpuProfiling(bool enabled) {
    if (impl_->renderer) {
        impl_->renderer->setGpuProfiling(enabled);
    }
}

} // namespace spektraspa
