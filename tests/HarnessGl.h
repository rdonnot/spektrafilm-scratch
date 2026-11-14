// Shared by the offscreen test tools (BridgeHarness, QualityGate): hidden-window WGL 4.5
// context, the DSA GL entry points they use, half <-> float conversion.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <GL/gl.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace harnessgl {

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

inline HarnessGl gGl;
inline int gGlErrorsReported = 0;

inline void APIENTRY debugCallback(GLenum, GLenum, GLuint, GLenum severity, GLsizei, const GLchar *message, const void *) {
    if ((severity == GL_DEBUG_SEVERITY_HIGH || severity == GL_DEBUG_SEVERITY_MEDIUM) && gGlErrorsReported < 20) {
        ++gGlErrorsReported;
        std::fprintf(stderr, "[GL debug] %s\n", message);
    }
}

using CreateContextAttribs = HGLRC(WINAPI *)(HDC, HGLRC, const int *);
inline CreateContextAttribs gCreateContextAttribs = nullptr;
inline const int kContextAttributes[] = {WGL_CONTEXT_MAJOR_VERSION_ARB, 4, WGL_CONTEXT_MINOR_VERSION_ARB, 5,
                                  WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB,
                                  WGL_CONTEXT_FLAGS_ARB, WGL_CONTEXT_DEBUG_BIT_ARB, 0};

inline bool createContext(HWND &window, HDC &dc, HGLRC &context) {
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

inline uint16_t floatToHalf(float value) {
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

inline float halfToFloat(uint16_t h) {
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

} // namespace harnessgl
