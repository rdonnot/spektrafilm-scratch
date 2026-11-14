// Shared by the measuring tools: effect parameter sets (profiler), the quality-gate case
// table, raw float image files and the tiny reference header format.
//
// Compiled against BOTH renderer cores (the frozen core_baseline/ for SpektraReferenceDump and
// core/ for SpektraQualityGate / SpektraBridgeHarness), so it only touches RenderParams fields
// that exist in both.
#pragma once

#include "SpektraParameters.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace spektratest {

enum class Grain { Off, Preview, Production, Synthesis };

struct EffectSet {
    bool halation = false;
    bool cameraDiffusion = false;
    bool printDiffusion = false;
    bool dir = false;
    bool scanner = false;
    bool halationBoost = false;   // halationBoostEv > 0 (frame-max boost before halation)
    Grain grain = Grain::Off;
    bool autoExposure = false;

    static EffectSet all(Grain grain) {
        EffectSet e;
        e.halation = e.cameraDiffusion = e.printDiffusion = e.dir = e.scanner = true;
        e.grain = grain;
        return e;
    }
};

inline const char *grainName(Grain g) {
    switch (g) {
    case Grain::Preview: return "preview";
    case Grain::Production: return "production";
    case Grain::Synthesis: return "synthesis";
    default: return "off";
    }
}

inline bool parseGrain(const std::string &text, Grain &out) {
    if (text == "off" || text == "none") out = Grain::Off;
    else if (text == "preview") out = Grain::Preview;
    else if (text == "production") out = Grain::Production;
    else if (text == "synthesis" || text == "grain_synthesis") out = Grain::Synthesis;
    else return false;
    return true;
}

// "all", "core", or a comma list of halation,camera_diffusion,print_diffusion,dir,scanner
// (grain is chosen separately with Grain).
inline bool parseEffects(const std::string &text, EffectSet &e) {
    const Grain keep = e.grain;
    e = EffectSet{};
    e.grain = keep;
    if (text == "core" || text == "none") return true;
    if (text == "all") {
        e = EffectSet::all(keep);
        return true;
    }
    std::stringstream stream(text);
    std::string item;
    while (std::getline(stream, item, ',')) {
        if (item == "halation") e.halation = true;
        else if (item == "camera_diffusion") e.cameraDiffusion = true;
        else if (item == "print_diffusion") e.printDiffusion = true;
        else if (item == "dir") e.dir = true;
        else if (item == "scanner" || item == "scanner_post") e.scanner = true;
        else if (item == "halation_boost") e.halation = e.halationBoost = true;
        else return false;
    }
    return true;
}

inline std::string describe(const EffectSet &e) {
    std::string s;
    auto add = [&](bool on, const char *name) {
        if (on) {
            if (!s.empty()) s += ",";
            s += name;
        }
    };
    add(e.halation, "halation");
    add(e.cameraDiffusion, "camera_diffusion");
    add(e.printDiffusion, "print_diffusion");
    add(e.dir, "dir");
    add(e.scanner, "scanner");
    if (e.halation && e.cameraDiffusion && e.printDiffusion && e.dir && e.scanner) s = "all effects";
    if (e.halationBoost) s += "+boost";
    if (s.empty()) s = "core";
    s += std::string(" + grain ") + grainName(e.grain);
    if (e.autoExposure) s += " + auto exposure";
    return s;
}

// Effect settings of the OFX SpektraVulkanCopyHarness makeCoreHarnessParams() (the "full
// pipeline" the bridge harness also uses), switched per effect; grain animates with time.
inline spektrafilm::RenderParams makeEffectParams(const EffectSet &e) {
    spektrafilm::RenderParams params{};
    params.inputColorSpace = spektrafilm::ColorSpace::DisplayP3;
    params.rgbToRawMethod = spektrafilm::RgbToRawMethod::Hanatos2026;
    params.cameraUvFilterEnabled = true;
    params.cameraUvCutNm = 405.0f;
    params.cameraIrFilterEnabled = true;
    params.cameraIrCutNm = 680.0f;
    params.filmExposureEv = 0.5f;
    params.filmGamma = 1.15f;
    params.autoExposure = e.autoExposure;
    if (e.halation) {
        params.halationEnabled = true;
        params.scatterAmount = 0.55f;
        params.scatterScale = 0.65f;
        params.halationAmount = 0.45f;
        params.halationScale = 0.25f;
        params.halationStrengthR = 0.035f;
        params.halationStrengthG = 0.012f;
        params.halationStrengthB = 0.002f;
        if (e.halationBoost) {
            params.halationBoostEv = 1.5f;
            params.halationBoostRange = 0.3f;
            params.halationProtectEv = 2.0f;
        }
    }
    if (e.cameraDiffusion) {
        params.cameraDiffusionEnabled = true;
        params.cameraDiffusionStrength = 0.5f;
        params.cameraDiffusionSpatialScale = 0.55f;
        params.cameraDiffusionHaloWarmth = 0.2f;
    }
    if (e.printDiffusion) {
        params.printDiffusionEnabled = true;
        params.printDiffusionStrength = 0.45f;
        params.printDiffusionSpatialScale = 0.6f;
        params.printDiffusionHaloWarmth = 0.1f;
    }
    if (e.dir) {
        params.dirCouplersAmount = 0.85f;
        params.dirCouplersDiffusionUm = 18.0f;
        params.dirCouplersDiffusionTailUm = 160.0f;
        params.dirCouplersDiffusionTailWeight = 0.05f;
    }
    if (e.scanner) {
        params.scannerEnabled = true;
        params.glarePercent = 0.025f;
        params.glareRoughness = 0.5f;
        params.glareBlur = 1.2f;
        params.scannerMtf50LpMm = 80.0f;
        params.scannerUnsharpRadiusUm = 8.0f;
        params.scannerUnsharpAmount = 0.35f;
    }
    if (e.grain != Grain::Off) {
        const bool layered = e.grain != Grain::Preview;
        params.grainEnabled = true;
        params.grainModel = e.grain == Grain::Synthesis ? spektrafilm::GrainModel::GrainSynthesis
                          : e.grain == Grain::Production ? spektrafilm::GrainModel::Production
                                                         : spektrafilm::GrainModel::Preview;
        params.grainAmount = 0.85f;
        params.grainSaturation = 0.75f;
        params.grainSublayersEnabled = layered;
        if (!layered) params.grainSubLayerCount = 4;
        params.grainParticleAreaUm2 = 0.12f;
        params.grainFinalBlurUm = 6.5f;
        if (layered) params.grainBlurDyeCloudsUm = 1.0f;
        if (e.grain == Grain::Synthesis) {
            params.grainSynthesisQuality = 0.75f;
            params.grainSynthesisSamples = 64;
            params.grainSynthesisMeanRadiusUm = 0.22f;
            params.grainSynthesisObservationSigmaUm = 0.65f;
            params.grainSynthesisMaxGrainsPerCell = 24;
        }
        params.grainSeed = 37u;
        params.grainAnimate = true;
    }
    params.gpuRenderTiling = spektrafilm::GpuRenderTilingMode::LegacyFullFrame;
    return params;
}

// ---- Quality-gate cases (THE case list: edit here only) --------------------------------
//
// Inputs are raw float32 RGBA files written by tools/make_test_inputs.py into
// <build>/test_inputs/, linear Rec.2020 (the photo is converted from linear ProPhoto).
// Each HD case runs on both HD inputs at both kGateTimes; the UHD case at time 0 only.

struct GateInput {
    const char *name;   // file stem in test_inputs/: <name>.rgba32f
    int width;
    int height;
};

inline const GateInput kGateInputsHd[] = {
    {"synthetic_1920x1080", 1920, 1080},
    {"portrait_1920x1080", 1920, 1080},
};
inline const GateInput kGateInputUhd = {"synthetic_3840x2160", 3840, 2160};
inline const double kGateTimes[] = {0.0, 1.0};

struct GateCaseDef {
    const char *name;
    EffectSet effects;
    bool uhd;        // the single UHD case (synthetic input, time 0)
    bool bridge;     // also render through the GL bridge (device path)
};

inline EffectSet only(bool EffectSet::*field) {
    EffectSet e;
    e.*field = true;
    return e;
}
inline EffectSet halationBoostOnly() {
    EffectSet e;
    e.halation = e.halationBoost = true;
    return e;
}
inline EffectSet grainOnly(Grain g) {
    EffectSet e;
    e.grain = g;
    return e;
}
inline EffectSet coreAutoExposure() {
    EffectSet e;
    e.autoExposure = true;
    return e;
}

inline std::vector<GateCaseDef> gateCaseDefs() {
    return {
        {"core", EffectSet{}, false, false},
        {"halation", only(&EffectSet::halation), false, false},
        // halation boost (frame max): references from the baseline core, made separately
        // (not in the first reference set)
        {"halation_boost", halationBoostOnly(), false, false},
        {"camera_diffusion", only(&EffectSet::cameraDiffusion), false, false},
        {"print_diffusion", only(&EffectSet::printDiffusion), false, false},
        {"dir", only(&EffectSet::dir), false, false},
        {"scanner_post", only(&EffectSet::scanner), false, false},
        {"grain_preview", grainOnly(Grain::Preview), false, false},
        {"grain_production", grainOnly(Grain::Production), false, false},
        {"grain_synthesis", grainOnly(Grain::Synthesis), false, false},
        {"all_production", EffectSet::all(Grain::Production), false, true},
        {"all_synthesis", EffectSet::all(Grain::Synthesis), false, true},
        {"auto_exposure", coreAutoExposure(), false, true},
        {"uhd_all_production", EffectSet::all(Grain::Production), true, true},
    };
}

// One concrete render: case x input x time.
struct GateRun {
    std::string id;   // e.g. "halation@portrait_1920x1080@t1"
    GateCaseDef def;
    GateInput input;
    double time = 0.0;
    spektrafilm::RenderParams params;
    bool grain() const { return def.effects.grain != Grain::Off; }
};

inline std::vector<GateRun> gateRuns() {
    std::vector<GateRun> runs;
    for (const GateCaseDef &def : gateCaseDefs()) {
        auto add = [&](const GateInput &input, double time) {
            GateRun run;
            char timeText[32];
            std::snprintf(timeText, sizeof(timeText), "t%g", time);
            run.id = std::string(def.name) + "@" + input.name + "@" + timeText;
            run.def = def;
            run.input = input;
            run.time = time;
            run.params = makeEffectParams(def.effects);
            run.params.inputColorSpace = spektrafilm::ColorSpace::LinearRec2020;
            runs.push_back(run);
        };
        if (def.uhd) {
            add(kGateInputUhd, 0.0);
        } else {
            for (const GateInput &input : kGateInputsHd) {
                for (double time : kGateTimes) {
                    add(input, time);
                }
            }
        }
    }
    return runs;
}

inline bool matchesFilter(const std::string &id, const std::vector<std::string> &filters) {
    if (filters.empty()) return true;
    for (const std::string &f : filters) {
        if (id.find(f) != std::string::npos) return true;
    }
    return false;
}

// ---- Files ------------------------------------------------------------------------------

inline bool readFloats(const std::string &path, size_t count, std::vector<float> &out) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return false;
    const std::streamoff size = file.tellg();
    if (size != static_cast<std::streamoff>(count * sizeof(float))) return false;
    file.seekg(0);
    out.resize(count);
    return static_cast<bool>(file.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(count * 4u)));
}

inline bool writeFloats(const std::string &path, const std::vector<float> &data) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    return file && file.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size() * 4u));
}

inline uint64_t fnv1a(const void *data, size_t bytes) {
    const uint8_t *p = static_cast<const uint8_t *>(data);
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < bytes; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

inline std::string hex64(uint64_t v) {
    char text[24];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(v));
    return text;
}

// File-name safe id ('@' kept, '.' and ' ' replaced).
inline std::string fileStem(const std::string &id) {
    std::string s = id;
    for (char &c : s) {
        if (c == '.' || c == ' ' || c == '/' || c == '\\' || c == ':') c = '_';
    }
    return s;
}

// Flat JSON object of string/number values (what the reference header needs; no nesting).
using FlatJson = std::map<std::string, std::string>;   // value kept as its JSON text

inline std::string jsonString(const std::string &v) {
    std::string out = "\"";
    for (char c : v) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + "\"";
}

inline std::string jsonNumber(double v) {
    char text[64];
    std::snprintf(text, sizeof(text), "%.17g", v);
    return text;
}

inline bool writeFlatJson(const std::string &path, const FlatJson &json) {
    std::ofstream file(path, std::ios::trunc);
    if (!file) return false;
    file << "{\n";
    size_t index = 0;
    for (const auto &kv : json) {
        file << "  " << jsonString(kv.first) << ": " << kv.second << (++index < json.size() ? ",\n" : "\n");
    }
    file << "}\n";
    return static_cast<bool>(file);
}

inline bool readFlatJson(const std::string &path, FlatJson &json) {
    std::ifstream file(path);
    if (!file) return false;
    std::stringstream buffer;
    buffer << file.rdbuf();
    const std::string text = buffer.str();
    size_t pos = 0;
    while ((pos = text.find('"', pos)) != std::string::npos) {
        const size_t keyEnd = text.find('"', pos + 1);
        if (keyEnd == std::string::npos) break;
        const std::string key = text.substr(pos + 1, keyEnd - pos - 1);
        size_t colon = text.find(':', keyEnd);
        if (colon == std::string::npos) break;
        size_t v = text.find_first_not_of(" \t\r\n", colon + 1);
        if (v == std::string::npos) break;
        std::string value;
        if (text[v] == '"') {
            size_t e = v + 1;
            while (e < text.size() && text[e] != '"') {
                if (text[e] == '\\') ++e;
                ++e;
            }
            value = text.substr(v, e - v + 1);
            pos = e + 1;
        } else {
            size_t e = text.find_first_of(",}\n", v);
            value = text.substr(v, e - v);
            while (!value.empty() && (value.back() == ' ' || value.back() == '\r')) value.pop_back();
            pos = e;
        }
        json[key] = value;
    }
    return true;
}

inline std::string jsonGetString(const FlatJson &json, const std::string &key) {
    auto it = json.find(key);
    if (it == json.end() || it->second.size() < 2 || it->second.front() != '"') return std::string();
    std::string out;
    const std::string &v = it->second;
    for (size_t i = 1; i + 1 < v.size(); ++i) {
        if (v[i] == '\\' && i + 2 < v.size()) ++i;
        out += v[i];
    }
    return out;
}

inline double jsonGetNumber(const FlatJson &json, const std::string &key, double fallback = 0.0) {
    auto it = json.find(key);
    return it == json.end() ? fallback : std::atof(it->second.c_str());
}

// Timing runs for a case whose first render took firstMs: slow cases (grain synthesis takes
// seconds per HD frame) get at most 3 so a gate run stays in minutes.
inline int timingRunsFor(double firstMs, int requested) {
    return firstMs > 1000.0 ? std::min(requested, 3) : requested;
}

// One submit longer than the Windows TDR (TdrDelay, 2 s default, 10 s on the dev laptop)
// resets the GPU. Grain synthesis costs ~1.6 us/pixel on an RTX 5080 Laptop (2026-11-14), so
// the profiler refuses it above this size unless asked (--allow-long).
inline constexpr double kSynthesisMaxPixels = 2560.0 * 1440.0 * 1.2;

inline double median(std::vector<double> values) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    const size_t n = values.size();
    return n % 2 ? values[n / 2] : 0.5 * (values[n / 2 - 1] + values[n / 2]);
}

// ---- Profiler pass names ("effect/op<id>[/s<sigma>][/c<component>|/x<scale>]") --------------

// Effect group of a pass name (the part before the first '/').
inline std::string passGroup(const std::string &name) {
    return name.substr(0, name.find('/'));
}

inline const char *groupTitle(const std::string &group) {
    if (group == "core") return "core (exposure + develop)";
    if (group == "print_scan") return "print/scan";
    if (group == "halation") return "halation";
    if (group == "camera_diffusion") return "camera diffusion";
    if (group == "print_diffusion") return "print diffusion";
    if (group == "dir") return "DIR couplers";
    if (group == "scanner_post") return "scanner post";
    if (group == "grain") return "grain";
    if (group == "io") return "I/O copies";
    return "other";
}

// Readable operation for a pass name (op ids are the renderer's k<Effect>Op* constants).
inline std::string describePass(const std::string &name) {
    static const std::map<std::string, std::vector<const char *>> ops = {
        {"halation", {"clear", "blur_x", "blur_y_store", "blur_y_accumulate", "scatter_resolve", "bounce_resolve_log",
                      "raw_to_log", "boost_max", "boost_reduce_max", "boost_apply", "fused_scatter",
                      "fused_bounce_x", "fused_bounce_y", "boost_max_parallel", "boost_info"}},
        {"camera_diffusion", {"clear", "blur_x", "blur_y_accumulate", "resolve", "raw_to_log", "group_blur_x",
                              "group_blur_y_accumulate", "downsample", "downsample_blur_x", "downsample_blur_y",
                              "downsample_upsample_accumulate", "downsample_group_blur_x", "downsample_group_blur_y",
                              "downsample_group_upsample_accumulate", "fast_pyramid", "fast_blur_x", "fast_blur_y"}},
        {"print_scan", {"print_scan_full", "print_raw", "final_from_print_raw", "frame_constants",
                        "print_raw_from_negative_light"}},
        {"dir", {"correction_from_density", "blur_x", "blur_y_store", "tail_clear", "tail_blur_x",
                 "tail_blur_y_accumulate", "redevelop", "fast_blur_x", "fast_blur_y", "fast_direct", "fast_redevelop", "fast_correction", "-", "-",
                 "tail_pyramid", "tail_blur_x", "tail_blur_y"}},
        {"scanner_post", {"glare_generate", "glare_blur_x", "glare_blur_y", "glare_apply", "scanner_blur_x",
                          "scanner_blur_y", "unsharp_blur_x", "unsharp_blur_y", "finalize", "fused"}},
        {"grain", {"preview", "production_layers", "layer_blur_x", "layer_blur_y", "micro_source", "micro_blur_x",
                   "micro_blur_y", "resolve_density", "density_blur_x", "density_blur_y", "apply_controls",
                   "synthesis_layers", "synthesis_resolve_density", "copy_density", "production_fused",
                   "density_tile_blur_apply", "production_fused_tile", "synthesis_layers_fast"}},
    };
    std::string group = passGroup(name);
    if (group == "print_diffusion") group = "camera_diffusion";   // same op table
    const size_t opPos = name.find("/op");
    if (opPos == std::string::npos) return name.substr(name.find('/') + 1);
    const int op = std::atoi(name.c_str() + opPos + 3);
    std::string text = "?";
    auto it = ops.find(group);
    if (it != ops.end() && op >= 0 && op < static_cast<int>(it->second.size())) text = it->second[op];
    if (passGroup(name) == "halation") {
        if (name.find("/s0") != std::string::npos) text += " (scatter core)";
        if (name.find("/s1") != std::string::npos) text += " (scatter tail)";
        if (name.find("/s2") != std::string::npos) text += " (bounce)";
    }
    return text;
}

// SPEKTRAFILM_* environment variables change renderer paths; the tools print them so a run
// with a stray override is visible (SPEKTRAFILM_GPU_PROFILE does not change the output).
inline std::vector<std::string> spektrafilmEnvironment() {
    std::vector<std::string> out;
    for (char **env = _environ; env && *env; ++env) {
        if (std::strncmp(*env, "SPEKTRAFILM_", 12) == 0) out.push_back(*env);
    }
    return out;
}

} // namespace spektratest
