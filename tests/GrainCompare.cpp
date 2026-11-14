// SpektraGrainCompare: renders one grain configuration with the current core (CPU-image path)
// and writes the float32 RGBA result, for pixel-wise A/B of grain implementations
// (run it twice, once with SPEKTRAFILM_VULKAN_GRAIN_IMPL=legacy) and grain statistics.
//
// Usage: SpektraGrainCompare --input FILE --size WxH --out FILE
//            [--effects core|all|list] [--grain production|synthesis|preview]
//            [--time T] [--output final|density] [--enlarger S] [--dye-clouds UM]
//            [--micro-sigma-nm NM] [--micro-scale UM] [--final-blur UM] [--samples N]
//            [--syn-ratio R] [--syn-quality Q] [--syn-sharpness S] [--syn-unlayered]
//            [--gpu-ms]
// --output density renders the film density with grain (RenderOutputMode 2) instead of the
// display output. --gpu-ms prints the GPU time (Vulkan timestamps) of a second, profiled render.
#include "SpektraTestCases.h"
#include "SpektraVulkanRenderer.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace spektratest;

int main(int argc, char **argv) {
    std::string inputPath, outPath, sizeText = "1920x1080", effectsText = "core", grainText = "production";
    std::string outputMode = "final";
    double time = 0.0;
    float enlarger = -1.0f, dyeClouds = -1.0f, microSigmaNm = -1.0f, microScale = -1.0f, finalBlur = -1.0f;
    int samples = -1;
    float synRatio = -1.0f, synQuality = -1.0f, synSharpness = -1.0f;
    bool synUnlayered = false;
    bool gpuMs = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto next = [&]() { return std::string(i + 1 < argc ? argv[++i] : ""); };
        if (arg == "--input") inputPath = next();
        else if (arg == "--out") outPath = next();
        else if (arg == "--size") sizeText = next();
        else if (arg == "--effects") effectsText = next();
        else if (arg == "--grain") grainText = next();
        else if (arg == "--time") time = std::atof(next().c_str());
        else if (arg == "--output") outputMode = next();
        else if (arg == "--enlarger") enlarger = static_cast<float>(std::atof(next().c_str()));
        else if (arg == "--dye-clouds") dyeClouds = static_cast<float>(std::atof(next().c_str()));
        else if (arg == "--micro-sigma-nm") microSigmaNm = static_cast<float>(std::atof(next().c_str()));
        else if (arg == "--micro-scale") microScale = static_cast<float>(std::atof(next().c_str()));
        else if (arg == "--final-blur") finalBlur = static_cast<float>(std::atof(next().c_str()));
        else if (arg == "--samples") samples = std::atoi(next().c_str());
        else if (arg == "--syn-ratio") synRatio = static_cast<float>(std::atof(next().c_str()));
        else if (arg == "--syn-quality") synQuality = static_cast<float>(std::atof(next().c_str()));
        else if (arg == "--syn-sharpness") synSharpness = static_cast<float>(std::atof(next().c_str()));
        else if (arg == "--syn-unlayered") synUnlayered = true;
        else if (arg == "--gpu-ms") gpuMs = true;
        else {
            std::fprintf(stderr, "unknown argument %s\n", arg.c_str());
            return 2;
        }
    }
    int width = 0, height = 0;
    if (std::sscanf(sizeText.c_str(), "%dx%d", &width, &height) != 2 || width <= 0 || height <= 0 || inputPath.empty() ||
        outPath.empty()) {
        std::fprintf(stderr, "need --input, --out, --size WxH\n");
        return 2;
    }
    EffectSet effects;
    if (!parseGrain(grainText, effects.grain) || !parseEffects(effectsText, effects)) {
        std::fprintf(stderr, "bad --grain / --effects\n");
        return 2;
    }
    spektrafilm::RenderParams params = makeEffectParams(effects);
    if (outputMode == "density") params.renderOutput = spektrafilm::RenderOutputMode::FilmDensityCmyWithGrain;
    if (enlarger > 0.0f) params.enlargerScale = enlarger;
    if (dyeClouds >= 0.0f) params.grainBlurDyeCloudsUm = dyeClouds;
    if (microSigmaNm >= 0.0f) params.grainMicroStructureSigmaNm = microSigmaNm;
    if (microScale >= 0.0f) params.grainMicroStructureScale = microScale;
    if (finalBlur >= 0.0f) params.grainFinalBlurUm = finalBlur;
    if (samples > 0) params.grainSynthesisSamples = samples;
    if (synRatio >= 0.0f) params.grainSynthesisRadiusStdDevRatio = synRatio;
    if (synQuality > 0.0f) params.grainSynthesisQuality = synQuality;
    if (synSharpness > 0.0f) params.grainSynthesisSharpness = synSharpness;
    if (synUnlayered) params.grainSynthesisLayered = false;

    std::vector<float> input;
    if (!readFloats(inputPath, static_cast<size_t>(width) * height * 4u, input)) {
        std::fprintf(stderr, "cannot read %s\n", inputPath.c_str());
        return 1;
    }
    for (const std::string &e : spektrafilmEnvironment()) std::printf("note: environment %s\n", e.c_str());
    spektrafilm::VulkanRenderer renderer;
    if (!renderer.isAvailable()) {
        std::fprintf(stderr, "Vulkan renderer unavailable: %s\n", renderer.lastError().c_str());
        return 1;
    }
    std::vector<float> out(static_cast<size_t>(width) * height * 4u, 0.0f);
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
    renderer.setGpuProfiling(false);
    if (!renderer.render(source, destination, window, params, time)) {
        std::fprintf(stderr, "render failed: %s\n", renderer.lastError().c_str());
        return 1;
    }
    if (!writeFloats(outPath, out)) {
        std::fprintf(stderr, "cannot write %s\n", outPath.c_str());
        return 1;
    }
    if (gpuMs) {
        std::vector<float> again(out.size(), 0.0f);
        destination.data = again.data();
        renderer.setGpuProfiling(true);
        if (renderer.render(source, destination, window, params, time)) {
            const auto &d = renderer.lastDiagnostics();
            std::printf("gpu ms %.3f (rerun %s)\n", d.gpuCommandBufferMs, again == out ? "identical" : "DIFFERS");
        }
    }
    std::printf("wrote %s (%dx%d)\n", outPath.c_str(), width, height);
    return 0;
}
