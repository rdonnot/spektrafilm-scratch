// SpektraReferenceDump: renders the quality-gate cases with the FROZEN baseline renderer
// (core_baseline/, linked as SpektraCoreBaseline; its own shaders next to this exe in
// <build>/<config>/baseline/shaders) and writes the golden references the gate compares to.
//
//   <ref-dir>/<case id>.rgba32f   float32 RGBA, rows top to bottom, width x height
//   <ref-dir>/<case id>.json      case, input + input hash, size, time, baseline GPU ms
//
// References are never refreshed automatically: existing files are kept unless --force.
// CPU-image path (VulkanRenderer::render, legacy full frame), GPU profiling off for the
// written image; the timing runs (profiling on) must give the identical image.
//
// Usage: SpektraReferenceDump [--ref-dir DIR] [--input-dir DIR] [--cases a,b,...] [--force]
//                             [--timing-runs N] [--list]

#include "SpektraTestCases.h"
#include "SpektraVulkanRenderer.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#ifndef SPEKTRA_BUILD_DIR
#define SPEKTRA_BUILD_DIR "."
#endif

namespace fs = std::filesystem;
using namespace spektratest;

namespace {

fs::path exeDir() {
    wchar_t buffer[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    return fs::path(std::wstring(buffer, n)).parent_path();
}

bool render(spektrafilm::VulkanRenderer &renderer, const std::vector<float> &input, int width, int height,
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
        std::fprintf(stderr, "render failed: %s\n", renderer.lastError().c_str());
        return false;
    }
    return true;
}

} // namespace

int main(int argc, char **argv) {
    std::string refDir = std::string(SPEKTRA_BUILD_DIR) + "/reference";
    std::string inputDir = std::string(SPEKTRA_BUILD_DIR) + "/test_inputs";
    std::vector<std::string> filters;
    bool force = false;
    bool list = false;
    int timingRuns = 10;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--ref-dir" && i + 1 < argc) refDir = argv[++i];
        else if (arg == "--input-dir" && i + 1 < argc) inputDir = argv[++i];
        else if (arg == "--cases" && i + 1 < argc) {
            std::stringstream stream(argv[++i]);
            std::string item;
            while (std::getline(stream, item, ',')) filters.push_back(item);
        } else if (arg == "--force") force = true;
        else if (arg == "--list") list = true;
        else if (arg == "--timing-runs" && i + 1 < argc) timingRuns = std::max(1, std::atoi(argv[++i]));
        else {
            std::fprintf(stderr, "usage: SpektraReferenceDump [--ref-dir DIR] [--input-dir DIR] [--cases a,b,...] "
                                 "[--force] [--timing-runs N] [--list]\n");
            return 2;
        }
    }

    const std::vector<GateRun> runs = gateRuns();
    if (list) {
        for (const GateRun &run : runs) std::printf("%s\n", run.id.c_str());
        return 0;
    }

    // The baseline must load ITS shaders: refuse anything that could redirect the lookup.
    if (std::getenv("SPEKTRAFILM_RESOURCE_DIR")) {
        std::fprintf(stderr, "SPEKTRAFILM_RESOURCE_DIR is set: the baseline would not load its own shaders.\n");
        return 1;
    }
    const fs::path shaderDir = exeDir() / "shaders";
    if (!fs::is_regular_file(shaderDir / "SpektraGrain.comp.spv") ||
        !fs::is_regular_file(exeDir() / "SpektraHanatos2025Spectra.f32")) {
        std::fprintf(stderr, "baseline resources missing next to the exe (%s)\n", shaderDir.string().c_str());
        return 1;
    }
    for (const std::string &e : spektrafilmEnvironment()) {
        std::printf("note: environment %s\n", e.c_str());
    }

    spektrafilm::VulkanRenderer renderer;
    if (!renderer.isAvailable()) {
        std::fprintf(stderr, "Vulkan renderer unavailable: %s\n", renderer.lastError().c_str());
        return 1;
    }
    fs::create_directories(refDir);
    std::printf("Baseline renderer (core_baseline), shaders %s\nreferences -> %s\n\n", shaderDir.string().c_str(),
                refDir.c_str());

    std::map<std::string, std::vector<float>> inputs;
    std::map<std::string, uint64_t> inputHashes;
    int written = 0, kept = 0, failed = 0;
    for (const GateRun &run : runs) {
        if (!matchesFilter(run.id, filters)) continue;
        const std::string stem = fileStem(run.id);
        const fs::path rawPath = fs::path(refDir) / (stem + ".rgba32f");
        const fs::path jsonPath = fs::path(refDir) / (stem + ".json");
        if (!force && fs::exists(jsonPath) && fs::exists(rawPath)) {
            std::printf("%-48s kept (exists; --force to overwrite)\n", run.id.c_str());
            ++kept;
            continue;
        }
        const int w = run.input.width;
        const int h = run.input.height;
        if (!inputs.count(run.input.name)) {
            std::vector<float> pixels;
            const std::string path = inputDir + "/" + run.input.name + ".rgba32f";
            if (!readFloats(path, static_cast<size_t>(w) * h * 4u, pixels)) {
                std::fprintf(stderr, "cannot read %s (%dx%d float RGBA); run tools/make_test_inputs.py\n", path.c_str(), w, h);
                return 1;
            }
            inputHashes[run.input.name] = fnv1a(pixels.data(), pixels.size() * 4u);
            inputs[run.input.name] = std::move(pixels);
        }
        const std::vector<float> &input = inputs[run.input.name];

        renderer.setGpuProfiling(false);
        std::vector<float> out;
        if (!render(renderer, input, w, h, run.params, run.time, out)) {
            ++failed;
            continue;
        }
        size_t nonFinite = 0;
        for (float v : out) nonFinite += std::isfinite(v) ? 0u : 1u;

        renderer.setGpuProfiling(true);
        std::vector<double> gpuMs;
        bool neutral = true;
        std::vector<float> timed;
        int runsWanted = timingRuns;
        for (int i = 0; i <= runsWanted; ++i) {
            const auto start = std::chrono::steady_clock::now();
            if (!render(renderer, input, w, h, run.params, run.time, timed)) break;
            if (i == 0) {
                runsWanted = timingRunsFor(
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(), timingRuns);
                continue;
            }
            gpuMs.push_back(renderer.lastDiagnostics().gpuCommandBufferMs);
            neutral = neutral && timed == out;
        }
        renderer.setGpuProfiling(false);

        FlatJson json;
        json["id"] = jsonString(run.id);
        json["case"] = jsonString(run.def.name);
        json["effects"] = jsonString(describe(run.def.effects));
        json["input"] = jsonString(run.input.name);
        json["inputHash"] = jsonString(hex64(inputHashes[run.input.name]));
        json["width"] = jsonNumber(w);
        json["height"] = jsonNumber(h);
        json["time"] = jsonNumber(run.time);
        json["outputHash"] = jsonString(hex64(fnv1a(out.data(), out.size() * 4u)));
        json["nonFinite"] = jsonNumber(static_cast<double>(nonFinite));
        json["baselineGpuMs"] = jsonNumber(median(gpuMs));
        json["profilerNeutral"] = neutral ? "true" : "false";
        json["renderer"] = jsonString("core_baseline (frozen core + SPA-EXT device I/O + GPU profiler)");
        SYSTEMTIME now{};
        GetLocalTime(&now);
        char date[32];
        std::snprintf(date, sizeof(date), "%04d-%02d-%02d %02d:%02d", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute);
        json["created"] = jsonString(date);
        if (!writeFloats(rawPath.string(), out) || !writeFlatJson(jsonPath.string(), json)) {
            std::fprintf(stderr, "cannot write %s\n", rawPath.string().c_str());
            return 1;
        }
        ++written;
        std::printf("%-48s written  GPU %7.2f ms  nonfinite %zu%s\n", run.id.c_str(), median(gpuMs), nonFinite,
                    neutral ? "" : "  WARNING: profiled render differs");
        if (!neutral || nonFinite) ++failed;
    }
    std::printf("\n%d written, %d kept, %d problems\n", written, kept, failed);
    return failed ? 1 : 0;
}
