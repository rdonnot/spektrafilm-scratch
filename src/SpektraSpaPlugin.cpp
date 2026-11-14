// SpektraFilm for SCRATCH (SPA plugin).
//
// The spektrafilm film-simulation renderer (vendored from spektrafilm-ofx,
// Vulkan compute) runs directly on SCRATCH's GL textures through GlVkBridge:
// no CPU copy of the frame in either direction.
//
// Licence: GPL-3.0 (derived from spektrafilm / spektrafilm-ofx, see core/).

#include <windows.h>
#include <GL/gl.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>

#include "SPA.h"
#include "SpaSuites.h"

#include "GlVkBridge.h"
#include "SpaParams.h"

// ============================================================================
// Registration
// ============================================================================

SPA_INFORMATION(
    "Color",                                                    // Group
    "SpektraFilm",                                              // Name
    "Spectral film negative / print / scan simulation (spektrafilm), "
    "Vulkan compute on the GPU without CPU round trips.",
    "spektrafilm (A. Volpato), spektrafilm-ofx, SPA port",
    "GPL-3.0. spektrafilm (c) Andrea Volpato and contributors.",
    "aa0636a8-01aa-433d-a099-e65c82efd21c",                     // GUID - never change
    0, 1,
    SPA_FLOAT16,
    "",
    1, 1,
    "Source",
    SPA_PLUGIN_DEFAULT,
    ""
);

// ============================================================================
// GL entry points beyond GL 1.1
// ============================================================================

namespace {

#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER              0x8D40
#define GL_READ_FRAMEBUFFER         0x8CA8
#define GL_DRAW_FRAMEBUFFER         0x8CA9
#define GL_FRAMEBUFFER_BINDING      0x8CA6
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#define GL_COLOR_ATTACHMENT0        0x8CE0
#define GL_FRAMEBUFFER_COMPLETE     0x8CD5
#endif
#ifndef GL_RGBA16F
#define GL_RGBA16F                  0x881A
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE            0x812F
#endif
#ifndef GL_PIXEL_UNPACK_BUFFER
#define GL_PIXEL_UNPACK_BUFFER          0x88EC
#define GL_PIXEL_PACK_BUFFER            0x88EB
#define GL_PIXEL_UNPACK_BUFFER_BINDING  0x88EF
#define GL_PIXEL_PACK_BUFFER_BINDING    0x88ED
#endif
#ifndef GL_TEXTURE0
#define GL_TEXTURE0                 0x84C0
#define GL_ACTIVE_TEXTURE           0x84E0
#endif

typedef void   (APIENTRY *PFN_GenFramebuffers)(GLsizei, GLuint *);
typedef void   (APIENTRY *PFN_DeleteFramebuffers)(GLsizei, const GLuint *);
typedef void   (APIENTRY *PFN_BindFramebuffer)(GLenum, GLuint);
typedef void   (APIENTRY *PFN_FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
typedef GLenum (APIENTRY *PFN_CheckFramebufferStatus)(GLenum);
typedef void   (APIENTRY *PFN_BlitFramebuffer)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
typedef void   (APIENTRY *PFN_BindBuffer)(GLenum, GLuint);
typedef void   (APIENTRY *PFN_ActiveTexture)(GLenum);

struct GlFns {
    PFN_GenFramebuffers GenFramebuffers = nullptr;
    PFN_DeleteFramebuffers DeleteFramebuffers = nullptr;
    PFN_BindFramebuffer BindFramebuffer = nullptr;
    PFN_FramebufferTexture2D FramebufferTexture2D = nullptr;
    PFN_CheckFramebufferStatus CheckFramebufferStatus = nullptr;
    PFN_BlitFramebuffer BlitFramebuffer = nullptr;
    PFN_BindBuffer BindBuffer = nullptr;
    PFN_ActiveTexture ActiveTexture = nullptr;

    bool load() {
        auto get = [](const char *n) { return reinterpret_cast<void *>(wglGetProcAddress(n)); };
        GenFramebuffers = (PFN_GenFramebuffers)get("glGenFramebuffers");
        DeleteFramebuffers = (PFN_DeleteFramebuffers)get("glDeleteFramebuffers");
        BindFramebuffer = (PFN_BindFramebuffer)get("glBindFramebuffer");
        FramebufferTexture2D = (PFN_FramebufferTexture2D)get("glFramebufferTexture2D");
        CheckFramebufferStatus = (PFN_CheckFramebufferStatus)get("glCheckFramebufferStatus");
        BlitFramebuffer = (PFN_BlitFramebuffer)get("glBlitFramebuffer");
        BindBuffer = (PFN_BindBuffer)get("glBindBuffer");
        ActiveTexture = (PFN_ActiveTexture)get("glActiveTexture");
        return GenFramebuffers && DeleteFramebuffers && BindFramebuffer && FramebufferTexture2D &&
               CheckFramebufferStatus && BlitFramebuffer && BindBuffer && ActiveTexture;
    }
};

using Clock = std::chrono::steady_clock;

// ============================================================================
// Instance data
// ============================================================================

struct Instance {
    SuiteCtrl *ctrl = nullptr;
    SuiteLog *log = nullptr;
    SuiteGFX *gfx = nullptr;

    spektraspa::ParamUi *ui = nullptr;
    std::unique_ptr<spektraspa::GlVkBridge> bridge;
    GlFns gl;
    bool glLoaded = false;
    bool initTried = false;
    bool initOk = false;
    bool uiRefreshed = false;       // project values arrive after ACTION_INIT
    std::string lastError;         // last logged error (avoid flooding the log)

    // Own copy of the input, used only when the input must be resized or
    // flipped to match the node output (otherwise the host texture goes
    // straight to the bridge).
    GLuint fitTex = 0;
    int fitW = 0, fitH = 0;

    struct Window {
        int n = 0;
        double total = 0.0, in = 0.0, vk = 0.0, out = 0.0, minTotal = 0.0, maxTotal = 0.0;
    };
    Window win;
    uint32_t lastPassCount = 0;
    uint64_t frames = 0;
    double sumTotal = 0.0, sumVulkan = 0.0, sumIn = 0.0, sumOut = 0.0;
    HGLRC lastCtx = nullptr;
};

void logError(Instance *d, const std::string &msg) {
    if (d->log && msg != d->lastError) {
        d->log->LogError("SpektraFilm: %s", msg.c_str());
    }
    d->lastError = msg;
}

// Saves and restores the host GL state this plugin touches. SCRATCH may leave
// a PBO bound for unpacking and has its own FBO bound for the output.
struct HostGlState {
    const GlFns &gl;
    GLint drawFb = 0, readFb = 0, unpack = 0, pack = 0, active = 0, tex0 = 0;
    GLint viewport[4] = {0, 0, 0, 0};
    GLboolean blend = GL_FALSE, scissor = GL_FALSE, depth = GL_FALSE;

    explicit HostGlState(const GlFns &g) : gl(g) {
        while (glGetError() != GL_NO_ERROR) {}
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &drawFb);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFb);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpack);
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
        gl.ActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex0);
        glGetIntegerv(GL_VIEWPORT, viewport);
        blend = glIsEnabled(GL_BLEND);
        scissor = glIsEnabled(GL_SCISSOR_TEST);
        depth = glIsEnabled(GL_DEPTH_TEST);
        if (blend) glDisable(GL_BLEND);
        if (scissor) glDisable(GL_SCISSOR_TEST);
        if (depth) glDisable(GL_DEPTH_TEST);
        if (unpack) gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        if (pack) gl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        while (glGetError() != GL_NO_ERROR) {}
    }
    ~HostGlState() {
        gl.ActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, (GLuint)tex0);
        gl.ActiveTexture((GLenum)active);
        gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, (GLuint)unpack);
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)pack);
        gl.BindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)readFb);
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)drawFb);
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        if (blend) glEnable(GL_BLEND);
        if (scissor) glEnable(GL_SCISSOR_TEST);
        if (depth) glEnable(GL_DEPTH_TEST);
    }
};

// Blits a GL texture (whole level 0) into the draw framebuffer `dstFb`,
// optionally flipped / flopped, scaled to dstW x dstH. FBOs are created per
// call: they are not shared between GL contexts and SCRATCH may use several.
bool blitTexture(Instance *d, GLuint srcTex, int srcW, int srcH, GLuint dstFb, int dstW, int dstH,
                 bool flipY, bool flopX) {
    GLuint readFbo = 0;
    d->gl.GenFramebuffers(1, &readFbo);
    d->gl.BindFramebuffer(GL_READ_FRAMEBUFFER, readFbo);
    d->gl.FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, srcTex, 0);
    const bool ok = d->gl.CheckFramebufferStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (ok) {
        d->gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, dstFb);
        const GLint x0 = flopX ? dstW : 0, x1 = flopX ? 0 : dstW;
        const GLint y0 = flipY ? dstH : 0, y1 = flipY ? 0 : dstH;
        const bool scale = srcW != dstW || srcH != dstH;
        d->gl.BlitFramebuffer(0, 0, srcW, srcH, x0, y0, x1, y1, GL_COLOR_BUFFER_BIT, scale ? GL_LINEAR : GL_NEAREST);
    }
    d->gl.BindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    d->gl.DeleteFramebuffers(1, &readFbo);
    return ok;
}

// Makes sure the bridge input matches the output size and orientation.
// Returns the GL texture to process (the host texture itself when no fit is needed).
GLuint fitInput(Instance *d, GLuint hostTex, int inW, int inH, int outW, int outH, bool flipY, bool flopX) {
    if (inW == outW && inH == outH && !flipY && !flopX) {
        return hostTex;
    }
    if (!d->fitTex || d->fitW != outW || d->fitH != outH) {
        if (d->fitTex) glDeleteTextures(1, &d->fitTex);
        glGenTextures(1, &d->fitTex);
        glBindTexture(GL_TEXTURE_2D, d->fitTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, outW, outH, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        d->fitW = outW;
        d->fitH = outH;
        if (d->log) d->log->LogInfo("SpektraFilm: input %dx%d fitted to output %dx%d (flip %d flop %d)",
                                    inW, inH, outW, outH, (int)flipY, (int)flopX);
    }
    GLuint dstFbo = 0;
    d->gl.GenFramebuffers(1, &dstFbo);
    d->gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, dstFbo);
    d->gl.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, d->fitTex, 0);
    bool ok = d->gl.CheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (ok) ok = blitTexture(d, hostTex, inW, inH, dstFbo, outW, outH, flipY, flopX);
    d->gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    d->gl.DeleteFramebuffers(1, &dstFbo);
    return ok ? d->fitTex : hostTex;
}

bool ensureBridge(Instance *d) {
    if (d->initTried) return d->initOk;
    d->initTried = true;
    d->bridge = std::make_unique<spektraspa::GlVkBridge>();
    std::string error;
    const auto t0 = Clock::now();
    d->initOk = d->bridge->init(error);
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    if (d->initOk) {
        // SCRATCH consumes the output FBO in the same GL stream, so no glFinish is needed
        // after the copy-out (copyOutMs/totalMs then measure CPU enqueue for that step).
        d->bridge->setFinishAfterCopyOut(false);
        if (d->log) d->log->LogInfo("SpektraFilm: GPU bridge ready on %s (%.0f ms)",
                                    d->bridge->deviceDescription().c_str(), ms);
    } else {
        logError(d, "GPU bridge init failed: " + error + " - passing the source through");
    }
    return d->initOk;
}

bool processFrame(Instance *d, _ACTION_GFX_PROCESS *p) {
    const int w = p->width, h = p->height;
    if (w <= 0 || h <= 0) return false;
    if (!d->uiRefreshed) {
        d->uiRefreshed = true;
        spektraspa::RefreshUiState(d->ui);
    }
    if (!d->glLoaded) {
        d->glLoaded = d->gl.load();
        if (!d->glLoaded) {
            logError(d, "required GL 3.0 entry points are missing");
            return false;
        }
    }
    HostGlState state(d->gl);
    const GLuint targetFb = (GLuint)state.drawFb;

    const HGLRC ctx = wglGetCurrentContext();
    if (ctx != d->lastCtx && d->log) {
        d->log->LogInfo("SpektraFilm: GL context %p (previous %p), output %dx%d", (void *)ctx, (void *)d->lastCtx, w, h);
    }
    d->lastCtx = ctx;

    SpaTexHandle in = d->gfx->GetInputTexture(0, p->time, SPA_TXFMT_ANY);
    if (!in) {
        // Unconnected input: output transparent black like an empty layer instead of
        // failing the render (SCRATCH logs "OpenGL render failed" for every frame otherwise).
        logError(d, "no input connected - output is black");
        d->gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, targetFb);
        glViewport(0, 0, w, h);
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        return true;
    }
    double inTime = p->time;
    const int mask = d->gfx->GetInputParameters ? d->gfx->GetInputParameters(0, p->time, &inTime) : 0;
    d->gfx->EnableTexture(in, true);           // binds on unit 0
    GLint hostTex = 0, inW = 0, inH = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &hostTex);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &inW);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &inH);
    if (d->frames == 0 && d->log) {
        d->log->LogInfo("SpektraFilm: input tex %d %dx%d, flags 0x%x, output %dx%d", hostTex, inW, inH, mask, w, h);
    }

    bool ok = false;
    if (hostTex && inW > 0 && inH > 0) {
        const GLuint src = fitInput(d, (GLuint)hostTex, inW, inH, w, h,
                                    (mask & InpTx_FLIP) != 0, (mask & InpTx_FLOP) != 0);
        if (ensureBridge(d)) {
            const spektrafilm::RenderParams params = spektraspa::ReadParams(d->ui, p->time);
            std::string error;
            ok = d->bridge->process(src, w, h, params, p->time, targetFb, error);
            if (!ok) {
                logError(d, "render failed: " + error);
            } else {
                const spektraspa::BridgeTimings &t = d->bridge->lastTimings();
                ++d->frames;
                d->sumTotal += t.totalMs; d->sumVulkan += t.vulkanMs;
                d->sumIn += t.copyInMs; d->sumOut += t.copyOutMs;
                if (d->log && (d->frames <= 3 || t.reallocated || t.passCount != d->lastPassCount)) {
                    d->log->LogInfo("SpektraFilm: frame %.0f %dx%d: total %.1f ms (in %.1f, meter %.1f, vulkan %.1f [%u passes], out %.1f)%s",
                                    p->time, w, h, t.totalMs, t.copyInMs, t.meterMs, t.vulkanMs, t.passCount, t.copyOutMs,
                                    t.reallocated ? " [buffers reallocated]" : "");
                    d->win = {};    // a new configuration starts a new window
                } else {
                    // Rolling window: one line per 24 frames with the same size and pass count.
                    Instance::Window &win = d->win;
                    ++win.n;
                    win.total += t.totalMs; win.in += t.copyInMs; win.vk += t.vulkanMs; win.out += t.copyOutMs;
                    win.minTotal = win.n == 1 ? t.totalMs : std::min(win.minTotal, t.totalMs);
                    win.maxTotal = std::max(win.maxTotal, t.totalMs);
                    if (win.n == 24 && d->log) {
                        d->log->LogInfo("SpektraFilm: %dx%d, %u passes, last 24 frames: avg %.1f ms (in %.2f, vulkan %.1f, out %.2f), min %.1f, max %.1f",
                                        w, h, t.passCount, win.total / 24.0, win.in / 24.0, win.vk / 24.0, win.out / 24.0,
                                        win.minTotal, win.maxTotal);
                        win = {};
                    }
                }
                d->lastPassCount = t.passCount;
                d->lastError.clear();
            }
        }
        if (!ok) {
            // Pass the source through so the node never goes black.
            blitTexture(d, src, src == (GLuint)hostTex ? inW : w, src == (GLuint)hostTex ? inH : h, targetFb, w, h, false, false);
        }
    }
    d->gfx->EnableTexture(in, false);
    d->gfx->ReleaseTexture(in);
    p->alphaProcessed = false;
    return true;
}

bool dispatch(SpaInformation *info, int action, SpaActionHandle hAction) {
    Instance *d = static_cast<Instance *>(info->hInstanceData);
    if (action != ACTION_INIT && !d) return false;

    switch (action) {
    case ACTION_INIT: {
        d = new Instance();
        info->hInstanceData = d;
        d->ctrl = (SuiteCtrl *)info->SuiteFetch("Ctrl");
        d->log = (SuiteLog *)info->SuiteFetch("Log");
        d->gfx = (SuiteGFX *)info->SuiteFetch("GFX");
        if (!d->ctrl || !d->gfx) return false;
        d->ui = spektraspa::CreateParamUi(d->ctrl, d->log);
        if (d->log) d->log->LogInfo("SpektraFilm: SPA 0.1 loaded (controls built: %s)", d->ui ? "yes" : "NO");
        return d->ui != nullptr;
    }
    case ACTION_CLEANUP: {
        if (d->bridge) {
            // GL objects need the context; if none is current, only Vulkan is freed
            // (the GL names die with the host context).
            d->bridge->shutdown();
            d->bridge.reset();
        }
        if (d->fitTex && wglGetCurrentContext()) glDeleteTextures(1, &d->fitTex);
        spektraspa::DestroyParamUi(d->ui);
        if (d->log && d->frames) {
            d->log->LogInfo("SpektraFilm: closed after %llu frames, avg %.1f ms (in %.1f, vulkan %.1f, out %.1f)",
                            (unsigned long long)d->frames, d->sumTotal / d->frames, d->sumIn / d->frames,
                            d->sumVulkan / d->frames, d->sumOut / d->frames);
        }
        delete d;
        info->hInstanceData = nullptr;
        return true;
    }
    case ACTION_CTRL_UPDATE: {
        const _ACTION_CTRL *c = (const _ACTION_CTRL *)hAction;
        if (c) spektraspa::OnControlChanged(d->ui, c->hCtrl);
        else spektraspa::RefreshUiState(d->ui);
        return true;
    }
    case ACTION_CTRL_CHANGE:
        spektraspa::RefreshUiState(d->ui);     // preset load / undo
        return true;
    case ACTION_GFX_QUERY: {
        _ACTION_GFX_QUERY *q = (_ACTION_GFX_QUERY *)hAction;
        q->enabled = true;
        q->useDepth = false;
        q->useStencil = false;
        return true;
    }
    case ACTION_GFX_PROCESS:
        return processFrame(d, (_ACTION_GFX_PROCESS *)hAction);
    case ACTION_INPUT_CHANGED:
        return true;
    default:
        return false;
    }
}

void logCrash(SpaInformation *info, int action, unsigned long code) {
    Instance *d = info ? static_cast<Instance *>(info->hInstanceData) : nullptr;
    if (d && d->log) d->log->LogError("SpektraFilm: exception 0x%08lx in action %d", code, action);
}

} // namespace

SPA_SCRATCH_ACTION(pSpaInfo, actionCode, hAction)
{
    __try {
        return dispatch(pSpaInfo, actionCode, hAction);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logCrash(pSpaInfo, actionCode, GetExceptionCode());
        return false;
    }
}
