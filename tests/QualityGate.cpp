// SpektraQualityGate: renders every quality-gate case with the CURRENT renderer (core/) and
// compares it with the golden references SpektraReferenceDump wrote from the frozen baseline
// (core_baseline/). Prints PASS/FAIL per case plus the GPU time of each case, exit code 1 on
// any FAIL or missing reference. Never writes references.
//
// Paths: CPU-image path VulkanRenderer::render (every case) and, for cases flagged `bridge` in
// tests/SpektraTestCases.h, the GL bridge device path (renderDevice through GlVkBridge with an
// offscreen GL context: GL texture in, GL FBO out).
//
// Usage: SpektraQualityGate [--ref-dir DIR] [--input-dir DIR] [--cases a,b,...] [--timing-runs N]
//                           [--no-bridge] [--no-timing] [--save-dir DIR] [--list]
// Thresholds: kThresholds below (docs/QUALITY_GATE.md explains them).

#include "GlVkBridge.h"
#include "HarnessGl.h"
#include "SpektraTestCases.h"
#include "SpektraVulkanRenderer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <map>
#include <string>
#include <thread>
#include <vector>

#ifndef SPEKTRA_BUILD_DIR
#define SPEKTRA_BUILD_DIR "."
#endif

namespace fs = std::filesystem;
using namespace spektratest;
using namespace harnessgl;

namespace {

// ---- Thresholds (the ONLY place they are defined) ------------------------------------------
struct Thresholds {
    // Deterministic rule (every case): display-referred RGB.
    double maxAbs = 1.0 / 255.0;      // max |current - reference| over RGB
    double psnrDb = 50.0;             // PSNR, peak 1.0, over RGB
    // Grain rule (grain cases, alternative when the deterministic rule fails, e.g. a new RNG
    // sequence): the grain must keep its statistics.
    double hpStdRatioTol = 0.02;      // |std(hp cur)/std(hp ref) - 1| per channel; hp = img - box5x5(img)
    double spectrumTol = 0.05;        // max relative deviation of the hp radial power spectrum bands
    double blurredPsnrDb = 45.0;      // PSNR of both images blurred (Gaussian sigma blurSigmaPx)
    double blurSigmaPx = 8.0;
    int spectrumBands = 16;           // radial bands between tile/64 and Nyquist (lowest band dropped)
    int spectrumTile = 512;           // Hann-windowed FFT tiles, averaged
};
const Thresholds kThresholds;

// ---- Metrics ------------------------------------------------------------------------------

template <typename F>
void parallelFor(int count, F &&fn) {
    const int threads = std::max(1, std::min(count, static_cast<int>(std::thread::hardware_concurrency())));
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t) {
        pool.emplace_back([&, t]() {
            for (int i = t; i < count; i += threads) fn(i);
        });
    }
    for (std::thread &th : pool) th.join();
}

struct DiffMetrics {
    double maxAbs = 0.0;
    double meanAbs = 0.0;
    double psnr = std::numeric_limits<double>::infinity();
    size_t nonFinite = 0;
};

double psnrFromMse(double mse) {
    return mse <= 0.0 ? std::numeric_limits<double>::infinity() : 10.0 * std::log10(1.0 / mse);
}

DiffMetrics diffRgb(const std::vector<float> &cur, const std::vector<float> &ref) {
    DiffMetrics m;
    double sum = 0.0, sq = 0.0;
    size_t count = 0;
    for (size_t i = 0; i < cur.size() && i < ref.size(); ++i) {
        if ((i & 3u) == 3u) continue;
        if (!std::isfinite(cur[i]) || !std::isfinite(ref[i])) {
            if (!(std::isnan(cur[i]) && std::isnan(ref[i]))) ++m.nonFinite;
            continue;
        }
        const double d = std::abs(static_cast<double>(cur[i]) - static_cast<double>(ref[i]));
        m.maxAbs = std::max(m.maxAbs, d);
        sum += d;
        sq += d * d;
        ++count;
    }
    m.meanAbs = count ? sum / count : 0.0;
    m.psnr = psnrFromMse(count ? sq / count : 0.0);
    return m;
}

// RGBA interleaved -> 3 planes (non-finite -> 0).
std::vector<float> planesRgb(const std::vector<float> &rgba, int w, int h) {
    const size_t n = static_cast<size_t>(w) * h;
    std::vector<float> out(n * 3u);
    for (size_t i = 0; i < n; ++i) {
        for (int c = 0; c < 3; ++c) {
            const float v = rgba[i * 4u + c];
            out[c * n + i] = std::isfinite(v) ? v : 0.0f;
        }
    }
    return out;
}

// Separable box (radius r) with clamp-to-edge, one plane.
void boxBlur(const float *in, float *out, int w, int h, int r) {
    std::vector<float> tmp(static_cast<size_t>(w) * h);
    parallelFor(h, [&](int y) {
        const float *row = in + static_cast<size_t>(y) * w;
        for (int x = 0; x < w; ++x) {
            double s = 0.0;
            for (int k = -r; k <= r; ++k) s += row[std::clamp(x + k, 0, w - 1)];
            tmp[static_cast<size_t>(y) * w + x] = static_cast<float>(s / (2 * r + 1));
        }
    });
    parallelFor(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            double s = 0.0;
            for (int k = -r; k <= r; ++k) s += tmp[static_cast<size_t>(std::clamp(y + k, 0, h - 1)) * w + x];
            out[static_cast<size_t>(y) * w + x] = static_cast<float>(s / (2 * r + 1));
        }
    });
}

void gaussianBlur(const float *in, float *out, int w, int h, double sigma) {
    const int r = static_cast<int>(std::ceil(3.0 * sigma));
    std::vector<double> k(2 * r + 1);
    double norm = 0.0;
    for (int i = -r; i <= r; ++i) norm += (k[i + r] = std::exp(-0.5 * i * i / (sigma * sigma)));
    for (double &v : k) v /= norm;
    std::vector<float> tmp(static_cast<size_t>(w) * h);
    parallelFor(h, [&](int y) {
        const float *row = in + static_cast<size_t>(y) * w;
        for (int x = 0; x < w; ++x) {
            double s = 0.0;
            for (int i = -r; i <= r; ++i) s += k[i + r] * row[std::clamp(x + i, 0, w - 1)];
            tmp[static_cast<size_t>(y) * w + x] = static_cast<float>(s);
        }
    });
    parallelFor(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            double s = 0.0;
            for (int i = -r; i <= r; ++i) s += k[i + r] * tmp[static_cast<size_t>(std::clamp(y + i, 0, h - 1)) * w + x];
            out[static_cast<size_t>(y) * w + x] = static_cast<float>(s);
        }
    });
}

void fft(std::vector<std::complex<double>> &a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double angle = -2.0 * 3.14159265358979323846 / static_cast<double>(len);
        const std::complex<double> wl(std::cos(angle), std::sin(angle));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0);
            for (size_t j = 0; j < len / 2; ++j) {
                const std::complex<double> u = a[i + j];
                const std::complex<double> v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

struct GrainStats {
    double hpStd[3] = {};
    std::vector<double> bands[3];   // radial power per band
    std::vector<float> blurred;     // 3 planes
};

GrainStats grainStats(const std::vector<float> &rgba, int w, int h) {
    const Thresholds &t = kThresholds;
    GrainStats s;
    const size_t n = static_cast<size_t>(w) * h;
    const std::vector<float> planes = planesRgb(rgba, w, h);
    std::vector<float> hp(n * 3u);
    std::vector<float> box(n);
    s.blurred.resize(n * 3u);
    for (int c = 0; c < 3; ++c) {
        const float *p = planes.data() + c * n;
        boxBlur(p, box.data(), w, h, 2);
        double sum = 0.0, sq = 0.0;
        for (size_t i = 0; i < n; ++i) {
            const double v = static_cast<double>(p[i]) - box[i];
            hp[c * n + i] = static_cast<float>(v);
            sum += v;
            sq += v * v;
        }
        const double mean = sum / n;
        s.hpStd[c] = std::sqrt(std::max(0.0, sq / n - mean * mean));
        gaussianBlur(p, s.blurred.data() + c * n, w, h, t.blurSigmaPx);
    }
    // Radial power spectrum of hp: Hann-windowed T x T tiles (centred grid), averaged.
    int tile = t.spectrumTile;
    while (tile > 64 && (tile > w || tile > h)) tile /= 2;
    const int tilesX = w / tile, tilesY = h / tile;
    const int x0 = (w - tilesX * tile) / 2, y0 = (h - tilesY * tile) / 2;
    const double rMin = tile / 64.0, rMax = tile / 2.0;
    const int bands = t.spectrumBands + 1;   // band 0 is dropped (see Thresholds)
    std::vector<double> window(tile);
    for (int i = 0; i < tile; ++i) window[i] = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * (i + 0.5) / tile);
    for (int c = 0; c < 3; ++c) {
        std::vector<double> power(bands, 0.0);
        std::vector<std::vector<double>> perTile(static_cast<size_t>(tilesX) * tilesY, std::vector<double>(bands, 0.0));
        parallelFor(tilesX * tilesY, [&](int index) {
            const int tx = index % tilesX, ty = index / tilesX;
            std::vector<std::vector<std::complex<double>>> grid(tile, std::vector<std::complex<double>>(tile));
            for (int y = 0; y < tile; ++y) {
                const float *row = hp.data() + c * n + static_cast<size_t>(y0 + ty * tile + y) * w + x0 + tx * tile;
                for (int x = 0; x < tile; ++x) grid[y][x] = row[x] * window[x] * window[y];
                fft(grid[y]);
            }
            std::vector<std::complex<double>> column(tile);
            std::vector<double> &acc = perTile[index];
            for (int x = 0; x < tile; ++x) {
                for (int y = 0; y < tile; ++y) column[y] = grid[y][x];
                fft(column);
                const double fx = x <= tile / 2 ? x : x - tile;
                for (int y = 0; y < tile; ++y) {
                    const double fy = y <= tile / 2 ? y : y - tile;
                    const double r = std::sqrt(fx * fx + fy * fy);
                    if (r < rMin || r >= rMax) continue;
                    const int b = std::min(bands - 1, static_cast<int>((r - rMin) / (rMax - rMin) * bands));
                    acc[b] += std::norm(column[y]);
                }
            }
        });
        for (const auto &acc : perTile) {
            for (int b = 0; b < bands; ++b) power[b] += acc[b];
        }
        s.bands[c].assign(power.begin() + 1, power.end());
    }
    return s;
}

struct GrainCompare {
    double hpRatio[3] = {1.0, 1.0, 1.0};
    double spectrumMaxDev = 0.0;
    double blurredPsnr = std::numeric_limits<double>::infinity();
    bool pass = false;
};

GrainCompare compareGrain(const std::vector<float> &cur, const std::vector<float> &ref, int w, int h) {
    const Thresholds &t = kThresholds;
    const GrainStats a = grainStats(cur, w, h);
    const GrainStats b = grainStats(ref, w, h);
    GrainCompare g;
    bool stdOk = true;
    for (int c = 0; c < 3; ++c) {
        g.hpRatio[c] = b.hpStd[c] > 0.0 ? a.hpStd[c] / b.hpStd[c] : (a.hpStd[c] > 0.0 ? 1e9 : 1.0);
        stdOk = stdOk && std::abs(g.hpRatio[c] - 1.0) <= t.hpStdRatioTol;
        for (size_t k = 0; k < a.bands[c].size(); ++k) {
            const double rb = b.bands[c][k], ra = a.bands[c][k];
            const double dev = rb > 0.0 ? std::abs(ra - rb) / rb : (ra > 0.0 ? 1e9 : 0.0);
            g.spectrumMaxDev = std::max(g.spectrumMaxDev, dev);
        }
    }
    double sq = 0.0;
    for (size_t i = 0; i < a.blurred.size(); ++i) {
        const double d = static_cast<double>(a.blurred[i]) - b.blurred[i];
        sq += d * d;
    }
    g.blurredPsnr = psnrFromMse(a.blurred.empty() ? 0.0 : sq / a.blurred.size());
    g.pass = stdOk && g.spectrumMaxDev <= t.spectrumTol && g.blurredPsnr >= t.blurredPsnrDb;
    return g;
}

// ---- Rendering ------------------------------------------------------------------------------

bool cpuRender(spektrafilm::VulkanRenderer &renderer, const std::vector<float> &input, int width, int height,
               const spektrafilm::RenderParams &params, double time, std::vector<float> &out) {
    out.assign(static_cast<size_t>(width) * height * 4u, 0.0f);
    spektrafilm::ImageView source{};
    source.data = input.data();
    source.width = width;
    source.height = height;
    source.rowBytes = width * 16;
    source.components = 4;
    source.bytesPerComponent = 4;
    spektrafilm::MutableImageView destination{};
    destination.data = out.data();
    destination.width = width;
    destination.height = height;
    destination.rowBytes = width * 16;
    destination.components = 4;
    destination.bytesPerComponent = 4;
    const spektrafilm::RenderWindow window{0, 0, width, height};
    if (!renderer.render(source, destination, window, params, time)) {
        std::printf("    CPU-path render failed: %s\n", renderer.lastError().c_str());
        return false;
    }
    return true;
}

#define GL_RGBA32F_ 0x8814
#define GL_COLOR_ATTACHMENT0_ 0x8CE0

bool bridgeRender(spektraspa::GlVkBridge &bridge, const std::vector<float> &input, int width, int height,
                  const spektrafilm::RenderParams &params, double time, std::vector<float> &out) {
    GLuint source = 0, target = 0, fbo = 0;
    gGl.glCreateTextures(GL_TEXTURE_2D, 1, &source);
    gGl.glTextureStorage2D(source, 1, GL_RGBA32F_, width, height);
    gGl.glTextureSubImage2D(source, 0, 0, 0, width, height, GL_RGBA, GL_FLOAT, input.data());
    gGl.glCreateTextures(GL_TEXTURE_2D, 1, &target);
    gGl.glTextureStorage2D(target, 1, GL_RGBA32F_, width, height);
    gGl.glCreateFramebuffers(1, &fbo);
    gGl.glNamedFramebufferTexture(fbo, GL_COLOR_ATTACHMENT0_, target, 0);
    std::string error;
    const bool ok = bridge.process(source, width, height, params, time, fbo, error);
    if (ok) {
        out.assign(static_cast<size_t>(width) * height * 4u, 0.0f);
        gGl.glGetTextureImage(target, 0, GL_RGBA, GL_FLOAT, static_cast<GLsizei>(out.size() * 4u), out.data());
    } else {
        std::printf("    bridge render failed: %s\n", error.c_str());
    }
    gGl.glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &target);
    glDeleteTextures(1, &source);
    return ok;
}

// ---- Report ---------------------------------------------------------------------------------

std::string fmtDb(double v) {
    char text[32];
    if (std::isinf(v)) return "inf";
    std::snprintf(text, sizeof(text), "%.1f", v);
    return text;
}

struct Verdict {
    bool pass = false;
    std::string rule;
};

Verdict judge(const DiffMetrics &d, bool grainCase, const GrainCompare *g) {
    const Thresholds &t = kThresholds;
    if (d.nonFinite) return {false, "non-finite"};
    if (d.maxAbs == 0.0) return {true, "exact"};
    if (d.maxAbs <= t.maxAbs && d.psnr >= t.psnrDb) return {true, "deterministic"};
    if (grainCase && g && g->pass) return {true, "grain stats"};
    return {false, grainCase ? "grain stats" : "deterministic"};
}

} // namespace

int main(int argc, char **argv) {
    std::string refDir = std::string(SPEKTRA_BUILD_DIR) + "/reference";
    std::string inputDir = std::string(SPEKTRA_BUILD_DIR) + "/test_inputs";
    std::string saveDir;
    std::vector<std::string> filters;
    int timingRuns = 5;
    bool useBridge = true;
    bool timing = true;
    bool list = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--ref-dir" && i + 1 < argc) refDir = argv[++i];
        else if (arg == "--input-dir" && i + 1 < argc) inputDir = argv[++i];
        else if (arg == "--save-dir" && i + 1 < argc) saveDir = argv[++i];
        else if (arg == "--cases" && i + 1 < argc) {
            std::stringstream stream(argv[++i]);
            std::string item;
            while (std::getline(stream, item, ',')) filters.push_back(item);
        } else if (arg == "--timing-runs" && i + 1 < argc) timingRuns = std::max(1, std::atoi(argv[++i]));
        else if (arg == "--no-bridge") useBridge = false;
        else if (arg == "--no-timing") timing = false;
        else if (arg == "--list") list = true;
        else {
            std::fprintf(stderr, "usage: SpektraQualityGate [--ref-dir DIR] [--input-dir DIR] [--cases a,b,...] "
                                 "[--timing-runs N] [--no-bridge] [--no-timing] [--save-dir DIR] [--list]\n");
            return 2;
        }
    }
    const std::vector<GateRun> runs = gateRuns();
    if (list) {
        for (const GateRun &run : runs) std::printf("%s%s\n", run.id.c_str(), run.def.bridge ? "  (+bridge)" : "");
        return 0;
    }

    HWND window = nullptr;
    HDC dc = nullptr;
    HGLRC context = nullptr;
    spektraspa::GlVkBridge bridge;
    if (useBridge) {
        std::string error;
        if (!createContext(window, dc, context) || !gGl.load()) {
            std::fprintf(stderr, "Unable to create a GL 4.5 context (use --no-bridge to skip the device path).\n");
            return 1;
        }
        if (!bridge.init(error)) {
            std::fprintf(stderr, "bridge init failed: %s\n", error.c_str());
            return 1;
        }
    }
    spektrafilm::VulkanRenderer renderer;   // after the bridge: shares its LUID-selected backend
    if (!renderer.isAvailable()) {
        std::fprintf(stderr, "Vulkan renderer unavailable: %s\n", renderer.lastError().c_str());
        return 1;
    }
    const Thresholds &t = kThresholds;
    std::printf("SpektraQualityGate: current core vs references in %s\n", refDir.c_str());
    if (useBridge) std::printf("device: %s\n", bridge.deviceDescription().c_str());
    for (const std::string &e : spektrafilmEnvironment()) std::printf("note: environment %s\n", e.c_str());
    std::printf("rules: deterministic = max abs <= %.5f (1/255) AND PSNR >= %.0f dB; grain cases may instead pass on "
                "hp std ratio within +-%.0f%%, spectrum bands within +-%.0f%%, %.0fpx-blurred PSNR >= %.0f dB\n",
                t.maxAbs, t.psnrDb, 100.0 * t.hpStdRatioTol, 100.0 * t.spectrumTol, t.blurSigmaPx, t.blurredPsnrDb);
    std::printf("GPU ms: median of %d (3 when a render takes > 1 s) CPU-path renders (Vulkan timestamps, first->last), baseline from the reference header\n\n",
                timingRuns);
    std::printf("%-46s %-6s %10s %10s %6s | %-20s %6s %6s | %-6s %-13s | %7s %7s %6s %9s\n", "case", "path", "max abs",
                "mean abs", "PSNR", "hp std ratio R/G/B", "spec", "blurPS", "result", "rule", "GPU ms", "base", "speed",
                "rerun");

    if (!saveDir.empty()) fs::create_directories(saveDir);
    std::map<std::string, std::vector<float>> inputs;
    std::map<std::string, uint64_t> inputHashes;
    int failures = 0, passes = 0, exact = 0;
    double totalCur = 0.0, totalBase = 0.0;
    int lastWidth = 0, lastHeight = 0;
    // Pass 0: CPU-image path + timing for every case. Pass 1: GL bridge (device path) for the
    // cases flagged `bridge`. Separate passes because a bridge render (its own renderer, GL
    // interop memory) made the following CPU-path UHD timing ~12x slower on a GPU shared with
    // SCRATCH/UE, even after releaseTransient().
    for (int pass = 0; pass < (useBridge ? 2 : 1); ++pass) {
    if (pass == 1) {
        renderer.releaseTransientResources();
        std::printf("-- device path: GL bridge (renderDevice), same references --\n");
    }
    for (const GateRun &run : runs) {
        if (!matchesFilter(run.id, filters)) continue;
        if (pass == 1 && !run.def.bridge) continue;
        const bool bridgePass = pass == 1;
        const int w = run.input.width, h = run.input.height;
        const size_t count = static_cast<size_t>(w) * h * 4u;
        const std::string stem = fileStem(run.id);
        FlatJson json;
        std::vector<float> ref;
        if (!readFlatJson((fs::path(refDir) / (stem + ".json")).string(), json) ||
            !readFloats((fs::path(refDir) / (stem + ".rgba32f")).string(), count, ref)) {
            std::printf("%-46s MISSING reference (run SpektraReferenceDump)  FAIL\n", run.id.c_str());
            ++failures;
            continue;
        }
        if (!inputs.count(run.input.name)) {
            std::vector<float> pixels;
            const std::string path = inputDir + "/" + run.input.name + ".rgba32f";
            if (!readFloats(path, count, pixels)) {
                std::fprintf(stderr, "cannot read %s; run tools/make_test_inputs.py\n", path.c_str());
                return 1;
            }
            inputHashes[run.input.name] = fnv1a(pixels.data(), pixels.size() * 4u);
            inputs[run.input.name] = std::move(pixels);
        }
        const std::vector<float> &input = inputs[run.input.name];
        if (jsonGetString(json, "inputHash") != hex64(inputHashes[run.input.name])) {
            std::printf("%-46s input %s changed since the reference was made  FAIL\n", run.id.c_str(), run.input.name);
            ++failures;
            continue;
        }

        struct PathResult {
            const char *path;
            std::vector<float> out;
        };
        std::vector<PathResult> results;
        if (bridgePass) {
            PathResult r{"bridge", {}};
            if (!bridgeRender(bridge, input, w, h, run.params, run.time, r.out)) {
                ++failures;
                continue;
            }
            results.push_back(std::move(r));
        }
        if (!bridgePass && (w != lastWidth || h != lastHeight)) {
            renderer.releaseTransientResources();   // drop the previous size's buffers first
            lastWidth = w;
            lastHeight = h;
        }
        renderer.setGpuProfiling(false);
        if (!bridgePass) {
            PathResult r{"cpu", {}};
            if (!cpuRender(renderer, input, w, h, run.params, run.time, r.out)) {
                ++failures;
                continue;
            }
            results.push_back(std::move(r));
        }
        // Timing (profiling on) + rerun check: the profiled render must give the same image.
        double gpuMs = 0.0, rerun = 0.0;
        if (timing && !bridgePass) {
            renderer.setGpuProfiling(true);
            std::vector<double> samples;
            std::vector<float> timed;
            int runsWanted = timingRuns;
            for (int i = 0; i <= runsWanted; ++i) {
                const auto start = std::chrono::steady_clock::now();
                if (!cpuRender(renderer, input, w, h, run.params, run.time, timed)) break;
                if (i == 0) {
                    runsWanted = timingRunsFor(
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(),
                        timingRuns);
                    continue;
                }
                samples.push_back(renderer.lastDiagnostics().gpuCommandBufferMs);
                rerun = std::max(rerun, diffRgb(timed, results.front().out).maxAbs);
            }
            renderer.setGpuProfiling(false);
            gpuMs = median(samples);
        }
        const double baseMs = jsonGetNumber(json, "baselineGpuMs");

        for (size_t p = 0; p < results.size(); ++p) {
            const PathResult &r = results[p];
            const DiffMetrics d = diffRgb(r.out, ref);
            GrainCompare g;
            bool haveGrain = false;
            if (run.grain() && d.maxAbs > 0.0) {
                g = compareGrain(r.out, ref, w, h);
                haveGrain = true;
            }
            const Verdict v = judge(d, run.grain(), haveGrain ? &g : nullptr);
            char grainText[64] = "";
            char specText[16] = "", blurText[16] = "";
            if (haveGrain) {
                std::snprintf(grainText, sizeof(grainText), "%.4f/%.4f/%.4f", g.hpRatio[0], g.hpRatio[1], g.hpRatio[2]);
                std::snprintf(specText, sizeof(specText), "%.1f%%", 100.0 * g.spectrumMaxDev);
                std::snprintf(blurText, sizeof(blurText), "%s", fmtDb(g.blurredPsnr).c_str());
            } else if (run.grain()) {
                std::snprintf(grainText, sizeof(grainText), "=");
            }
            char timeText[64] = "";
            if (timing && !bridgePass) {
                std::snprintf(timeText, sizeof(timeText), "%7.2f %7.2f %5.2fx %9.2g", gpuMs, baseMs,
                              gpuMs > 0.0 ? baseMs / gpuMs : 0.0, rerun);
            }
            std::printf("%-46s %-6s %10.3g %10.3g %6s | %-20s %6s %6s | %-6s %-13s | %s\n", run.id.c_str(),
                        r.path, d.maxAbs, d.meanAbs, fmtDb(d.psnr).c_str(), grainText, specText, blurText,
                        v.pass ? "PASS" : "FAIL", v.rule.c_str(), timeText);
            if (v.pass) {
                ++passes;
                exact += v.rule == "exact" ? 1 : 0;
            } else {
                ++failures;
            }
            if (!saveDir.empty()) {
                writeFloats((fs::path(saveDir) / (stem + "." + r.path + ".rgba32f")).string(), r.out);
            }
        }
        if (timing && !bridgePass) {
            totalCur += gpuMs;
            totalBase += baseMs;
        }
        std::fflush(stdout);
    }
    }
    if (timing && totalCur > 0.0) {
        std::printf("\nGPU ms summed over the cases: current %.1f, baseline %.1f (%.2fx)\n", totalCur, totalBase,
                    totalBase / totalCur);
    }
    std::printf("\n%d checks passed (%d bit-exact), %d failed -> %s\n", passes, exact, failures,
                failures ? "QUALITY GATE FAILED" : "QUALITY GATE PASSED");
    if (useBridge) {
        bridge.shutdown();
        wglMakeCurrent(nullptr, nullptr);
        wglDeleteContext(context);
        ReleaseDC(window, dc);
        DestroyWindow(window);
    }
    return failures ? 1 : 0;
}
