// ParamsCheck: runs src/SpaParams.cpp against a fake SCRATCH Ctrl suite and checks
//  1. control ids / option lists / grid placement (every visibility state),
//  2. ReadParams() on defaults == what the OFX readParams() gives on OFX defaults,
//  3. non-default cases (modes, HDR presets, grain model, stocks, auto exposure,
//     DIR stock calibration) and the visibility rules,
//  4. every RenderParams field the OFX readParams sets is driven by some control.
// Usage: SpektraParamsCheck [--markdown <file>]   (writes the control table for docs)

#include "SpaParams.h"
#include "SpektraProfileCurves.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <type_traits>
#include <vector>

using namespace spektrafilm;

// ---- fake SuiteCtrl ------------------------------------------------------------------

namespace {

enum FakeType { F_PAGE = 1, F_LABEL = CTYPE_LABEL, F_ACTION = CTYPE_ACTION, F_OPTION = CTYPE_OPTION,
                F_BOOL = CTYPE_BOOLEAN, F_NUM = CTYPE_NUMERIC };

struct FakeCtrl {
  int type = 0;
  std::string uid, label, options;
  std::vector<std::string> optionList;
  double def = 0, lo = 0, hi = 0, inc = 0;
  bool animate = false;
  int page = -1;
  float row = -1, col = -1, w = 0, h = 0;
  bool shown = true;
  double value = 0;
  int placeCalls = 0;
};

std::vector<FakeCtrl> g;
int gPage = -1;
int gErrors = 0;
int gWarnings = 0;

double round5(double v) { return std::round(v * 1e5) / 1e5; }

SpaCtrlHandle addCtrl(FakeCtrl c) {
  c.page = gPage;
  g.push_back(c);
  return static_cast<SpaCtrlHandle>(g.size() - 1);
}

bool valid(SpaCtrlHandle h) { return h >= 0 && h < static_cast<int>(g.size()); }

SpaCtrlHandle fPage(const char *name) {
  ++gPage;
  FakeCtrl c; c.type = F_PAGE; c.label = name;
  return addCtrl(c);
}
SpaCtrlHandle fLabel(const char *label) { FakeCtrl c; c.type = F_LABEL; c.label = label; return addCtrl(c); }
SpaCtrlHandle fLabelUID(const char *label, const char *uid) { FakeCtrl c; c.type = F_LABEL; c.label = label; c.uid = uid; return addCtrl(c); }
SpaCtrlHandle fAction(const char *label) { FakeCtrl c; c.type = F_ACTION; c.label = label; return addCtrl(c); }
SpaCtrlHandle fActionUID(const char *label, const char *uid) { FakeCtrl c; c.type = F_ACTION; c.label = label; c.uid = uid; return addCtrl(c); }
SpaCtrlHandle fOption(const char *uid, const char *label, const char *options, int def) {
  FakeCtrl c; c.type = F_OPTION; c.uid = uid; c.label = label; c.options = options;
  std::string cur;
  for (const char *p = options;; ++p) {
    if (*p == ',' || *p == 0) { c.optionList.push_back(cur); cur.clear(); if (!*p) break; }
    else cur += *p;
  }
  c.def = c.value = def;
  return addCtrl(c);
}
SpaCtrlHandle fBoolean(const char *uid, const char *label, bool def, bool animate) {
  FakeCtrl c; c.type = F_BOOL; c.uid = uid; c.label = label; c.def = c.value = def ? 1 : 0; c.animate = animate;
  return addCtrl(c);
}
SpaCtrlHandle fNumeric(const char *uid, const char *label, double def, double lo, double hi, double inc, bool animate) {
  FakeCtrl c; c.type = F_NUM; c.uid = uid; c.label = label; c.lo = lo; c.hi = hi; c.inc = inc; c.animate = animate;
  c.def = c.value = round5(def);
  return addCtrl(c);
}
void fPosRowCol(SpaCtrlHandle h, float row, float col, float w, float hgt) {
  if (!valid(h)) { std::printf("ERROR: PosRowCol on invalid handle %d\n", h); ++gErrors; return; }
  FakeCtrl &c = g[static_cast<size_t>(h)];
  c.row = row; c.col = col; c.w = w; c.h = hgt; ++c.placeCalls;
}
void fShow(SpaCtrlHandle h, bool on) { if (valid(h)) g[static_cast<size_t>(h)].shown = on; }
void fEnable(SpaCtrlHandle, bool) {}
void fSetName(SpaCtrlHandle h, const char *name) { if (valid(h)) g[static_cast<size_t>(h)].label = name; }
double clampSet(FakeCtrl &c, double v) {
  if (c.type == F_OPTION) {
    int i = static_cast<int>(v);
    if (i < 0) i = 0;
    if (i >= static_cast<int>(c.optionList.size())) i = static_cast<int>(c.optionList.size()) - 1;
    return i;
  }
  if (c.type == F_BOOL) return v != 0 ? 1 : 0;
  if (c.type == F_NUM) return round5(v < c.lo ? c.lo : v > c.hi ? c.hi : v);
  return v;
}
bool fSet(SpaCtrlHandle h, double v) {
  if (!valid(h)) return false;
  FakeCtrl &c = g[static_cast<size_t>(h)];
  const double nv = clampSet(c, v);
  const bool changed = nv != c.value;
  c.value = nv;
  return changed;
}
int fGetInt(SpaCtrlHandle h) { return valid(h) ? static_cast<int>(g[static_cast<size_t>(h)].value) : 0; }
bool fSetInt(SpaCtrlHandle h, int v) { return fSet(h, v); }
bool fGetBool(SpaCtrlHandle h) { return valid(h) && g[static_cast<size_t>(h)].value != 0; }
bool fSetBool(SpaCtrlHandle h, bool v) { return fSet(h, v ? 1 : 0); }
double fGetDouble(SpaCtrlHandle h) { return valid(h) ? g[static_cast<size_t>(h)].value : 0; }
bool fSetDouble(SpaCtrlHandle h, double v) { return fSet(h, v); }
float fGetFloat(SpaCtrlHandle h) { return static_cast<float>(fGetDouble(h)); }
SPA_CTYPE fGetType(SpaCtrlHandle h) { return valid(h) ? static_cast<SPA_CTYPE>(g[static_cast<size_t>(h)].type) : CTYPE_LABEL; }

void logError(const char *fmt, ...) { std::printf("ERROR (plugin log): %s\n", fmt); ++gErrors; }
void logOther(const char *, ...) {}

SuiteCtrl makeSuite() {
  SuiteCtrl s{};
  s.Page = fPage; s.Label = fLabel; s.LabelUID = fLabelUID; s.Action = fAction; s.ActionUID = fActionUID;
  s.Option = fOption; s.Boolean = fBoolean; s.Numeric = fNumeric;
  s.PosRowCol = fPosRowCol; s.Show = fShow; s.Enable = fEnable; s.SetName = fSetName;
  s.GetInt = fGetInt; s.SetInt = fSetInt; s.GetBool = fGetBool; s.SetBool = fSetBool;
  s.GetDouble = fGetDouble; s.SetDouble = fSetDouble; s.GetFloat = fGetFloat; s.GetType = fGetType;
  return s;
}

SuiteLog makeLog() {
  SuiteLog l{};
  l.LogError = logError; l.LogInfo = logOther; l.LogWarn = logOther; l.LogDebug = logOther; l.LogCont = logOther;
  return l;
}

SpaCtrlHandle H(const std::string &uid) {
  for (size_t i = 0; i < g.size(); ++i) {
    if (g[i].uid == uid) return static_cast<SpaCtrlHandle>(i);
  }
  std::printf("ERROR: no control '%s'\n", uid.c_str());
  ++gErrors;
  return -1;
}
FakeCtrl &C(const std::string &uid) {
  static FakeCtrl dummy;
  const SpaCtrlHandle h = H(uid);
  return valid(h) ? g[static_cast<size_t>(h)] : dummy;
}

// user edit: set the value, then the host's ACTION_CTRL_UPDATE
void userSet(spektraspa::ParamUi *ui, const std::string &uid, double v) {
  fSet(H(uid), v);
  spektraspa::OnControlChanged(ui, H(uid));
}
// REST write: value changes, the plugin only gets a refresh
void restSet(spektraspa::ParamUi *ui, const std::string &uid, double v) {
  fSet(H(uid), v);
  spektraspa::RefreshUiState(ui);
}

void resetAllToDefaults(spektraspa::ParamUi *ui) {
  for (FakeCtrl &c : g) c.value = c.def;
  spektraspa::RefreshUiState(ui);
}

void check(bool ok, const std::string &what) {
  if (!ok) {
    std::printf("FAIL: %s\n", what.c_str());
    ++gErrors;
  }
}

// ---- RenderParams field list -------------------------------------------------------
// X(field, setByOfxReadParams)
#define RP_FIELDS(X) \
  X(process, 1) X(scanNegativeInvert, 1) X(renderOutput, 0) X(rgbToRawMethod, 1) X(inputColorSpace, 1) \
  X(outputColorSpace, 1) X(outputRole, 1) X(hdrPreset, 1) X(hdrTransfer, 1) X(hdrReferenceWhiteNits, 1) \
  X(hdrPeakNits, 1) X(hdrExposureEv, 1) X(hdrToneMapping, 1) X(colorAdaptation, 1) \
  X(colorAdaptationInputCompression, 1) X(colorAdaptationCurveSmoothing, 1) \
  X(colorAdaptationOutputLightnessCompression, 1) X(colorAdaptationOutputChromaCompression, 1) X(film, 1) \
  X(paper, 1) X(printTiming, 1) X(cameraUvFilterEnabled, 1) X(cameraUvCutNm, 1) X(cameraIrFilterEnabled, 1) \
  X(cameraIrCutNm, 1) X(filmExposureEv, 1) X(autoExposure, 1) X(autoExposureMethod, 1) X(printExposureEv, 1) \
  X(filmPushPullMode, 1) X(filmPushPullStops, 1) X(printPushPullStops, 1) X(negativeBleachBypassAmount, 1) \
  X(negativeLeucoCyanCoupling, 1) X(printBleachBypassAmount, 1) X(filmGamma, 1) X(printGamma, 1) \
  X(printShadowShape, 1) X(printHighlightShape, 1) X(filterC, 1) X(filterMShift, 1) X(filterYShift, 1) \
  X(enlargerScale, 1) X(enlargerOffsetXPercent, 1) X(enlargerOffsetYPercent, 1) X(preflashExposure, 1) \
  X(preflashMFilterShift, 1) X(preflashYFilterShift, 1) X(printerLightsR, 1) X(printerLightsG, 1) \
  X(printerLightsB, 1) X(printerLightsGang, 1) X(printerLightCalibration, 1) X(dirCouplersAmount, 1) \
  X(dirCouplersDiffusionUm, 1) X(dirCouplersDiffusionTailUm, 1) X(dirCouplersDiffusionTailWeight, 1) \
  X(dirCouplersInhibitionSameLayer, 1) X(dirCouplersInhibitionInterlayer, 1) X(dirCouplersGammaSameLayerR, 1) \
  X(dirCouplersGammaSameLayerG, 1) X(dirCouplersGammaSameLayerB, 1) X(dirCouplersGammaRToG, 1) \
  X(dirCouplersGammaRToB, 1) X(dirCouplersGammaGToR, 1) X(dirCouplersGammaGToB, 1) X(dirCouplersGammaBToR, 1) \
  X(dirCouplersGammaBToG, 1) X(grainEnabled, 1) X(grainModel, 1) X(filmFormat, 1) X(grainAmount, 1) \
  X(grainSaturation, 1) X(grainSublayersEnabled, 1) X(grainSubLayerCount, 1) X(grainParticleAreaUm2, 1) \
  X(grainParticleScaleR, 1) X(grainParticleScaleG, 1) X(grainParticleScaleB, 1) X(grainParticleScaleLayer0, 1) \
  X(grainParticleScaleLayer1, 1) X(grainParticleScaleLayer2, 1) X(grainDensityMinR, 1) X(grainDensityMinG, 1) \
  X(grainDensityMinB, 1) X(grainUniformityR, 1) X(grainUniformityG, 1) X(grainUniformityB, 1) \
  X(grainFinalBlurUm, 1) X(grainBlurDyeCloudsUm, 1) X(grainMicroStructureScale, 1) \
  X(grainMicroStructureSigmaNm, 1) X(grainSeed, 1) X(grainAnimate, 1) X(grainSynthesisSize, 1) \
  X(grainSynthesisAmount, 1) X(grainSynthesisSharpness, 1) X(grainSynthesisQuality, 1) \
  X(grainSynthesisSamples, 1) X(grainSynthesisMeanRadiusUm, 1) X(grainSynthesisRadiusStdDevRatio, 1) \
  X(grainSynthesisObservationSigmaUm, 1) X(grainSynthesisCellSizeRatio, 1) X(grainSynthesisMaxRadiusQuantile, 1) \
  X(grainSynthesisCoverageEpsilon, 1) X(grainSynthesisMaxGrainsPerCell, 1) X(grainSynthesisRadiusScaleR, 1) \
  X(grainSynthesisRadiusScaleG, 1) X(grainSynthesisRadiusScaleB, 1) X(grainSynthesisLayerScale0, 1) \
  X(grainSynthesisLayerScale1, 1) X(grainSynthesisLayerScale2, 1) X(grainSynthesisLayered, 1) \
  X(halationEnabled, 1) X(scatterAmount, 1) X(scatterScale, 1) X(halationAmount, 1) X(halationScale, 1) \
  X(halationStrengthR, 1) X(halationStrengthG, 1) X(halationStrengthB, 1) X(halationFirstSigmaUmR, 0) \
  X(halationFirstSigmaUmG, 0) X(halationFirstSigmaUmB, 0) X(halationBoostEv, 1) X(halationBoostRange, 1) \
  X(halationProtectEv, 1) X(cameraDiffusionEnabled, 1) X(cameraDiffusionFamily, 1) X(cameraDiffusionStrength, 1) \
  X(cameraDiffusionSpatialScale, 1) X(cameraDiffusionHaloWarmth, 1) X(cameraDiffusionCoreIntensity, 1) \
  X(cameraDiffusionCoreSize, 1) X(cameraDiffusionHaloIntensity, 1) X(cameraDiffusionHaloSize, 1) \
  X(cameraDiffusionBloomIntensity, 1) X(cameraDiffusionBloomSize, 1) X(printDiffusionEnabled, 1) \
  X(printDiffusionFamily, 1) X(printDiffusionStrength, 1) X(printDiffusionSpatialScale, 1) \
  X(printDiffusionHaloWarmth, 1) X(printDiffusionCoreIntensity, 1) X(printDiffusionCoreSize, 1) \
  X(printDiffusionHaloIntensity, 1) X(printDiffusionHaloSize, 1) X(printDiffusionBloomIntensity, 1) \
  X(printDiffusionBloomSize, 1) X(scannerEnabled, 1) X(scannerWhiteCorrection, 1) X(scannerBlackCorrection, 1) \
  X(scannerWhiteLevel, 1) X(scannerBlackLevel, 1) X(glarePercent, 1) X(glareRoughness, 1) X(glareBlur, 1) \
  X(scannerMtf50LpMm, 1) X(scannerUnsharpRadiusUm, 1) X(scannerUnsharpAmount, 1) X(gpuRenderTiling, 1)

template <typename T> double toD(T v) {
  if constexpr (std::is_enum_v<T>) return static_cast<double>(static_cast<long long>(v));
  else return static_cast<double>(v);
}

struct FieldValue { const char *name; double value; bool ofxSets; };

std::vector<FieldValue> fields(const RenderParams &p) {
  std::vector<FieldValue> out;
#define X(f, ofx) out.push_back({#f, toD(p.f), (ofx) != 0});
  RP_FIELDS(X)
#undef X
  return out;
}

int compareParams(const RenderParams &got, const RenderParams &want, const char *what, double tol = 1.1e-5) {
  const std::vector<FieldValue> a = fields(got), b = fields(want);
  int mismatches = 0;
  for (size_t i = 0; i < a.size(); ++i) {
    const double t = tol * std::max(1.0, std::fabs(b[i].value));
    if (std::fabs(a[i].value - b[i].value) > t) {
      std::printf("FAIL [%s]: %s = %.7g, expected %.7g\n", what, a[i].name, a[i].value, b[i].value);
      ++mismatches;
    }
  }
  gErrors += mismatches;
  return mismatches;
}

// What the OFX plugin's readParams() returns for a freshly created instance with
// factory defaults (kParamDefaults + describeInContext defaults, dev flavour,
// generated profile counts: printer density timing compiled out, so the printer
// point params do not exist and their readParams fallbacks apply).
RenderParams ofxDefaults() {
  RenderParams p{};
  p.process = ProcessMode::PrintSimulation;
  p.scanNegativeInvert = false;
  p.rgbToRawMethod = RgbToRawMethod::Hanatos2026;       // choice 0
  p.inputColorSpace = ColorSpace::ArriLogC4;            // choice 0
  p.outputRole = OutputRole::DisplaySdr;
  p.outputColorSpace = ColorSpace::Rec709Gamma24;        // sdrOutputColorSpace 8
  p.hdrPreset = HdrPreset::Pq1000;
  p.hdrTransfer = HdrTransfer::Pq;
  p.hdrReferenceWhiteNits = 203.0f;
  p.hdrPeakNits = 1000.0f;
  p.hdrExposureEv = 0.0f;
  p.hdrToneMapping = HdrToneMapping::HardClip;          // choice 1
  p.colorAdaptation = false;
  p.colorAdaptationInputCompression = true;
  p.colorAdaptationCurveSmoothing = true;
  p.colorAdaptationOutputLightnessCompression = true;
  p.colorAdaptationOutputChromaCompression = true;
  p.cameraUvFilterEnabled = false;
  p.cameraUvCutNm = 410.0f;
  p.cameraIrFilterEnabled = false;
  p.cameraIrCutNm = 675.0f;
  p.film = kSpektraDefaultFilmIndex;
  p.paper = kSpektraDefaultPaperIndex;
  p.printTiming = PrintTimingMode::FilteredEnlarger;
  p.filmExposureEv = 0.0f;
  p.autoExposure = false;
  p.autoExposureMethod = AutoExposureMethod::CenterWeighted;
  p.printExposureEv = 0.0f;
  p.filmPushPullMode = PushPullMode::Standard;
  p.filmPushPullStops = 0.0f;
  p.printPushPullStops = 0.0f;
  p.negativeBleachBypassAmount = 0.0f;
  p.negativeLeucoCyanCoupling = 1.0f;
  p.printBleachBypassAmount = 0.0f;
  p.filmGamma = 1.0f;
  p.printGamma = 1.0f;
  p.printShadowShape = 0.0f;
  p.printHighlightShape = 0.0f;
  p.filterC = 0.0f;
  p.filterMShift = 0.0f;
  p.filterYShift = 0.0f;
  p.enlargerScale = 1.0f;
  p.enlargerOffsetXPercent = 0.0f;
  p.enlargerOffsetYPercent = 0.0f;
  p.preflashExposure = 0.0f;
  p.preflashMFilterShift = 0.0f;
  p.preflashYFilterShift = 0.0f;
  p.printerLightsR = p.printerLightsG = p.printerLightsB = 0.0f;
  p.printerLightsGang = false;
  p.printerLightCalibration = true;
  p.dirCouplersAmount = 0.0f;
  p.dirCouplersDiffusionUm = 20.0f;
  p.dirCouplersDiffusionTailUm = 200.0f;
  p.dirCouplersDiffusionTailWeight = 0.06f;
  p.dirCouplersInhibitionSameLayer = 1.0f;
  p.dirCouplersInhibitionInterlayer = 1.0f;
  // createInstance(): dirUsesStockCalibration defaults to true -> applyDirStockCalibration()
  // writes the default stock's gammas into the params
  const ProfileCurveSet *curves = filmProfileCurves(kSpektraDefaultFilmIndex);
  if (curves && curves->dirGammaSameLayerRgb && curves->dirGammaRToGb && curves->dirGammaGToRb && curves->dirGammaBToRg) {
    p.dirCouplersGammaSameLayerR = curves->dirGammaSameLayerRgb[0];
    p.dirCouplersGammaSameLayerG = curves->dirGammaSameLayerRgb[1];
    p.dirCouplersGammaSameLayerB = curves->dirGammaSameLayerRgb[2];
    p.dirCouplersGammaRToG = curves->dirGammaRToGb[0];
    p.dirCouplersGammaRToB = curves->dirGammaRToGb[1];
    p.dirCouplersGammaGToR = curves->dirGammaGToRb[0];
    p.dirCouplersGammaGToB = curves->dirGammaGToRb[1];
    p.dirCouplersGammaBToR = curves->dirGammaBToRg[0];
    p.dirCouplersGammaBToG = curves->dirGammaBToRg[1];
  } else {
    p.dirCouplersGammaSameLayerR = 0.336f; p.dirCouplersGammaSameLayerG = 0.319f; p.dirCouplersGammaSameLayerB = 0.273f;
    p.dirCouplersGammaRToG = 0.353f; p.dirCouplersGammaRToB = 0.302f;
    p.dirCouplersGammaGToR = 0.154f; p.dirCouplersGammaGToB = 0.353f;
    p.dirCouplersGammaBToR = 0.168f; p.dirCouplersGammaBToG = 0.226f;
  }
  p.grainEnabled = false;
  p.grainModel = GrainModel::Preview;
  p.filmFormat = FilmFormat::Standard35;                // choice 4
  p.grainAmount = 1.0f;
  p.grainSaturation = 1.0f;
  p.grainSublayersEnabled = true;
  p.grainSubLayerCount = 1;
  p.grainParticleAreaUm2 = 0.1f;
  p.grainParticleScaleR = 1.2f; p.grainParticleScaleG = 1.0f; p.grainParticleScaleB = 2.5f;
  p.grainParticleScaleLayer0 = 6.0f; p.grainParticleScaleLayer1 = 1.0f; p.grainParticleScaleLayer2 = 0.4f;
  p.grainDensityMinR = 0.04f; p.grainDensityMinG = 0.05f; p.grainDensityMinB = 0.06f;
  p.grainUniformityR = 0.99f; p.grainUniformityG = 0.97f; p.grainUniformityB = 0.98f;
  p.grainFinalBlurUm = 7.17f;                            // OFX default, not RenderParams' 11.8
  p.grainBlurDyeCloudsUm = 1.0f;
  p.grainMicroStructureScale = 0.2f;
  p.grainMicroStructureSigmaNm = 30.0f;
  p.grainSeed = 0;            // OFX: random per new instance (randomGrainSeed); SPA: 0 + "New Seed"
  p.grainAnimate = true;      // OFX descriptor default (readParams' fallback false is never used)
  p.grainSynthesisSize = p.grainSynthesisAmount = p.grainSynthesisSharpness = p.grainSynthesisQuality = 1.0f;
  p.grainSynthesisSamples = 128;
  p.grainSynthesisMeanRadiusUm = 0.25f;
  p.grainSynthesisRadiusStdDevRatio = 0.0f;
  p.grainSynthesisObservationSigmaUm = 1.0f;
  p.grainSynthesisCellSizeRatio = 1.0f;
  p.grainSynthesisMaxRadiusQuantile = 0.999f;
  p.grainSynthesisCoverageEpsilon = 0.0001f;
  p.grainSynthesisMaxGrainsPerCell = 32;
  p.grainSynthesisRadiusScaleR = 1.2f; p.grainSynthesisRadiusScaleG = 1.0f; p.grainSynthesisRadiusScaleB = 2.5f;
  p.grainSynthesisLayerScale0 = 6.0f; p.grainSynthesisLayerScale1 = 1.0f; p.grainSynthesisLayerScale2 = 0.4f;
  p.grainSynthesisLayered = true;
  p.halationEnabled = false;
  p.scatterAmount = 1.0f;
  p.scatterScale = 1.0f;
  p.halationAmount = 1.0f;
  p.halationScale = 1.0f;
  p.halationStrengthR = 0.05f; p.halationStrengthG = 0.015f; p.halationStrengthB = 0.0f;
  p.halationBoostEv = 0.0f;
  p.halationBoostRange = 0.3f;
  p.halationProtectEv = 4.0f;
  p.cameraDiffusionEnabled = false;
  p.cameraDiffusionFamily = DiffusionFilterFamily::BlackProMist;
  p.cameraDiffusionStrength = 0.5f;
  p.cameraDiffusionSpatialScale = 1.0f;
  p.cameraDiffusionHaloWarmth = 0.0f;
  p.cameraDiffusionCoreIntensity = p.cameraDiffusionCoreSize = 1.0f;
  p.cameraDiffusionHaloIntensity = p.cameraDiffusionHaloSize = 1.0f;
  p.cameraDiffusionBloomIntensity = p.cameraDiffusionBloomSize = 1.0f;
  p.printDiffusionEnabled = false;
  p.printDiffusionFamily = DiffusionFilterFamily::BlackProMist;
  p.printDiffusionStrength = 0.5f;
  p.printDiffusionSpatialScale = 1.0f;
  p.printDiffusionHaloWarmth = 0.0f;
  p.printDiffusionCoreIntensity = p.printDiffusionCoreSize = 1.0f;
  p.printDiffusionHaloIntensity = p.printDiffusionHaloSize = 1.0f;
  p.printDiffusionBloomIntensity = p.printDiffusionBloomSize = 1.0f;
  p.scannerEnabled = false;
  p.scannerWhiteCorrection = false;
  p.scannerBlackCorrection = false;
  p.scannerWhiteLevel = 0.98f;
  p.scannerBlackLevel = 0.01f;
  p.glarePercent = 0.03f;
  p.glareRoughness = 0.7f;
  p.glareBlur = 0.5f;
  p.scannerMtf50LpMm = 60.0f;
  p.scannerUnsharpRadiusUm = 5.0f;
  p.scannerUnsharpAmount = 0.7f;
  p.gpuRenderTiling = GpuRenderTilingMode::LegacyFullFrame;   // gpuRenderTiling choice 0
  return p;
}

bool isValueCtrl(const FakeCtrl &c) { return c.type == F_OPTION || c.type == F_BOOL || c.type == F_NUM; }

// ---- 1. structure + layout ------------------------------------------------------------

void checkLayout(const char *state) {
  // per page, cell occupancy of visible controls
  std::map<int, std::vector<std::string>> cells;   // page*100 + row*10 + col -> who
  for (size_t i = 0; i < g.size(); ++i) {
    const FakeCtrl &c = g[i];
    if (c.type == F_PAGE) continue;
    const std::string who = c.uid.empty() ? ("label '" + c.label + "'") : c.uid;
    if (c.placeCalls == 0) { check(false, std::string(state) + ": never placed: " + who); continue; }
    const int row = static_cast<int>(c.row), col = static_cast<int>(c.col), w = static_cast<int>(c.w);
    check(row == c.row && col == c.col && w == c.w && c.h == 1.0f, std::string(state) + ": non-integer placement " + who);
    check(row / 7 == c.page, std::string(state) + ": placed on page " + std::to_string(row / 7) + " but created on page " +
          std::to_string(c.page) + ": " + who);
    check(col >= 0 && w >= 1 && col + w <= 6, std::string(state) + ": outside the 6 columns: " + who);
    if (!c.shown) {
      check(row % 7 == 6, std::string(state) + ": hidden control not parked on row 6: " + who);
      continue;
    }
    check(row % 7 < 6, std::string(state) + ": visible control on row 6 (overflow): " + who);
    for (int k = 0; k < w; ++k) {
      const int key = c.page * 100 + (row % 7) * 10 + col + k;
      if (!cells[key].empty()) check(false, std::string(state) + ": overlap " + who + " with " + cells[key].front());
      cells[key].push_back(who);
    }
  }
}

void checkStructure(int &controlCount, int &pageCount) {
  std::set<std::string> uids;
  controlCount = pageCount = 0;
  for (const FakeCtrl &c : g) {
    if (c.type == F_PAGE) { ++pageCount; continue; }
    if (c.type == F_LABEL) continue;
    ++controlCount;
    check(!c.uid.empty(), "control without uid: " + c.label);
    check(c.uid.rfind("sf_", 0) == 0, "uid does not start with sf_: " + c.uid);
    check(uids.insert(c.uid).second, "duplicate uid: " + c.uid);
    if (c.type == F_OPTION) {
      for (const std::string &o : c.optionList) check(!o.empty(), "empty option label in " + c.uid + ": '" + c.options + "'");
      check(c.def >= 0 && c.def < c.optionList.size(), "option default out of range: " + c.uid);
    }
    if (c.type == F_NUM) {
      check(c.lo < c.hi && c.def >= c.lo && c.def <= c.hi, "numeric default/range broken: " + c.uid);
      check(c.inc > 0 && c.inc >= 1e-5 - 1e-12, "numeric increment below SCRATCH's 5 decimals: " + c.uid);
      check(c.lo == 0 || std::fabs(c.lo) >= 1e-5, "numeric min not representable with 5 decimals: " + c.uid);
    }
  }
  // option lists that must match the OFX lists one to one (indices are what projects store)
  const std::pair<const char *, size_t> counts[] = {
    {"sf_process", 3}, {"sf_inputColorSpace", 26}, {"sf_rcmInputColorSpace", 16}, {"sf_outputRole", 3},
    {"sf_sdrOutputColorSpace", 9}, {"sf_hdrPreset", 4}, {"sf_hdrTransfer", 2}, {"sf_hdrToneMapping", 2},
    {"sf_rgbToRawMethod", 3}, {"sf_film", kSpektraFilmCount}, {"sf_filmFormat", 8}, {"sf_filmPushPullMode", 2},
    {"sf_autoExposureMethod", 2}, {"sf_paper", kSpektraPaperCount},
    {"sf_printTiming", kSpektraAcademyPrinterDensityEnabled ? 2u : 1u}, {"sf_grainModel", 3},
    {"sf_cameraDiffusionFamily", 4}, {"sf_printDiffusionFamily", 4},
  };
  for (const auto &oc : counts) {
    check(C(oc.first).optionList.size() == oc.second,
          std::string("option count of ") + oc.first + " = " + std::to_string(C(oc.first).optionList.size()) +
          ", OFX has " + std::to_string(oc.second));
  }
  for (uint32_t i = 0; i < kSpektraFilmCount; ++i) {
    const ProfileCurveSet *p = filmProfileCurves(static_cast<int32_t>(i));
    check(p && C("sf_film").optionList.size() > i && C("sf_film").optionList[i] == p->name,
          "film option " + std::to_string(i) + " label differs from the profile name");
  }
}

// ---- 4. which RenderParams fields each control drives ----------------------------------

std::map<std::string, std::set<std::string>> fieldsDrivenBy(spektraspa::ParamUi *ui, const char *baseState,
                                                             std::set<std::string> &covered) {
  std::map<std::string, std::set<std::string>> out;
  const std::vector<FieldValue> base = fields(spektraspa::ReadParams(ui, 0.0));
  for (FakeCtrl &c : g) {
    if (!isValueCtrl(c)) continue;
    const double keep = c.value;
    double v = keep;
    if (c.type == F_BOOL) v = keep != 0 ? 0 : 1;
    else if (c.type == F_OPTION) v = c.optionList.size() > 1 ? std::fmod(keep + 1, static_cast<double>(c.optionList.size())) : keep;
    else v = keep != c.hi ? c.hi : c.lo;
    c.value = v;   // raw write: no linked edits, the mapping alone
    const std::vector<FieldValue> got = fields(spektraspa::ReadParams(ui, 0.0));
    c.value = keep;
    for (size_t i = 0; i < got.size(); ++i) {
      if (got[i].value != base[i].value) {
        out[c.uid].insert(got[i].name);
        covered.insert(got[i].name);
      }
    }
  }
  (void)baseState;
  return out;
}

std::string fmtNum(double v) {
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.5f", v);
  std::string s = buf;
  while (!s.empty() && s.back() == '0') s.pop_back();
  if (!s.empty() && s.back() == '.') s.pop_back();
  return s;
}

void writeMarkdown(const char *path, const std::map<std::string, std::set<std::string>> &drives) {
  FILE *f = std::fopen(path, "w");
  if (!f) { std::printf("cannot write %s\n", path); return; }
  int page = -1;
  std::string section;
  for (const FakeCtrl &c : g) {
    if (c.type == F_PAGE) {
      ++page;
      std::fprintf(f, "\n### %d. %s\n\n| Control id | Label | Type | Range / options | Default | Anim | RenderParams |\n|---|---|---|---|---|---|---|\n",
                   page + 1, c.label.c_str());
      continue;
    }
    if (!isValueCtrl(c) && c.type != F_ACTION) continue;
    std::string type, range, def;
    if (c.type == F_OPTION) {
      type = "Option";
      for (size_t i = 0; i < c.optionList.size(); ++i) range += (i ? "; " : "") + std::to_string(i) + " " + c.optionList[i];
      if (c.optionList.size() > 10) range = std::to_string(c.optionList.size()) + " entries (OFX list order)";
      def = std::to_string(static_cast<int>(c.def)) + " " + c.optionList[static_cast<size_t>(c.def)];
    } else if (c.type == F_BOOL) {
      type = "Boolean"; def = c.def != 0 ? "on" : "off";
    } else if (c.type == F_NUM) {
      const bool isInt = c.uid == "sf_grainSubLayerCount" || c.uid == "sf_grainSeed" ||
                         c.uid == "sf_grainSynthesisSamples" || c.uid == "sf_grainSynthesisMaxGrainsPerCell";
      type = isInt ? "Numeric (int)" : "Numeric";
      range = fmtNum(c.lo) + " .. " + fmtNum(c.hi) + " (step " + fmtNum(c.inc) + ")";
      def = fmtNum(c.def);
    } else {
      type = "Action";
    }
    std::string fieldsStr;
    auto it = drives.find(c.uid);
    if (it != drives.end()) for (const std::string &s : it->second) fieldsStr += (fieldsStr.empty() ? "" : ", ") + s;
    std::fprintf(f, "| `%s` | %s | %s | %s | %s | %s | %s |\n", c.uid.c_str(), c.label.c_str(), type.c_str(), range.c_str(),
                 def.c_str(), c.animate ? "yes" : "", fieldsStr.c_str());
  }
  std::fclose(f);
  std::printf("wrote %s\n", path);
}

// prints each page's visible grid (rows 0..5, 6 columns)
void dumpGrid(const char *state) {
  std::printf("---- layout: %s\n", state);
  int pages = 0;
  for (const FakeCtrl &c : g) if (c.type == F_PAGE) ++pages;
  for (int p = 0; p < pages; ++p) {
    for (const FakeCtrl &c : g) if (c.type == F_PAGE && c.page == p) std::printf("[%s]\n", c.label.c_str());
    for (int r = 0; r < 6; ++r) {
      std::string line;
      for (int col = 0; col < 6; ++col) {
        std::string cell = ".";
        for (const FakeCtrl &c : g) {
          if (c.type == F_PAGE || !c.shown || c.page != p || static_cast<int>(c.row) % 7 != r) continue;
          const int c0 = static_cast<int>(c.col), w = static_cast<int>(c.w);
          if (col == c0) cell = c.label;
          else if (col > c0 && col < c0 + w) cell = "<";
        }
        if (cell.size() > 22) cell = cell.substr(0, 21) + "~";
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%-23s", cell.c_str());
        line += buf;
      }
      if (line.find_first_not_of(". ") != std::string::npos) std::printf("  %d %s\n", r, line.c_str());
    }
  }
}

} // namespace

int main(int argc, char **argv) {
  const char *markdown = nullptr;
  bool dump = false;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--markdown") == 0 && i + 1 < argc) markdown = argv[i + 1];
    if (std::strcmp(argv[i], "--dump") == 0) dump = true;
  }

  SuiteCtrl suite = makeSuite();
  SuiteLog log = makeLog();
  spektraspa::ParamUi *ui = spektraspa::CreateParamUi(&suite, &log);
  if (!ui) { std::printf("FAIL: CreateParamUi returned null\n"); return 1; }

  // ---- 1. structure and layout in every visibility state
  int controls = 0, pages = 0;
  checkStructure(controls, pages);
  checkLayout("defaults");
  if (dump) {
    dumpGrid("defaults");
    fSet(H("sf_outputRole"), 1); fSet(H("sf_colorAdaptation"), 1); fSet(H("sf_grainModel"), 2);
    spektraspa::RefreshUiState(ui);
    dumpGrid("HDR, colour adaptation, grain synthesis");
    resetAllToDefaults(ui);
  }
  const int timings = kSpektraAcademyPrinterDensityEnabled ? 2 : 1;
  int states = 0;
  for (int process = 0; process < 3; ++process)
    for (int role = 0; role < 3; ++role)
      for (int ca = 0; ca < 2; ++ca)
        for (int model = 0; model < 3; ++model)
          for (int sub = 0; sub < 2; ++sub)
            for (int timing = 0; timing < timings; ++timing) {
              fSet(H("sf_process"), process); fSet(H("sf_outputRole"), role); fSet(H("sf_colorAdaptation"), ca);
              fSet(H("sf_grainModel"), model); fSet(H("sf_grainSublayersEnabled"), sub);
              fSet(H("sf_printTiming"), timing);
              spektraspa::RefreshUiState(ui);
              char name[96];
              std::snprintf(name, sizeof(name), "state p%d r%d ca%d m%d s%d t%d", process, role, ca, model, sub, timing);
              checkLayout(name);
              ++states;
            }
  resetAllToDefaults(ui);
  std::printf("[1] %d controls with ids on %d pages; layout checked in %d visibility states\n", controls, pages, states);

  // ---- 2. defaults == OFX readParams on OFX defaults
  {
    const int bad = compareParams(spektraspa::ReadParams(ui, 0.0), ofxDefaults(), "defaults");
    std::printf("[2] defaults vs OFX readParams: %s\n", bad ? "MISMATCH" : "equal (grainSeed: OFX randomises per instance, SPA uses 0)");
  }

  // ---- 3. non-default cases
  {
    // scan negative
    resetAllToDefaults(ui);
    userSet(ui, "sf_process", 1);
    userSet(ui, "sf_scanNegativeInvert", 1);
    RenderParams want = ofxDefaults();
    want.process = ProcessMode::ScanNegative;
    want.scanNegativeInvert = true;
    compareParams(spektraspa::ReadParams(ui, 0.0), want, "scan negative");
    check(C("sf_scanNegativeInvert").shown, "scan negative: Invert Negative Scan shown");
    check(!C("sf_paper").shown && !C("sf_printExposureEv").shown && !C("sf_enlargerScale").shown,
          "scan negative: print stage + enlarger hidden");
    check(!C("sf_printDiffusionEnabled").shown && C("sf_cameraDiffusionEnabled").shown, "scan negative: diffusion split");
    check(!C("sf_glarePercent").shown && C("sf_scannerEnabled").shown, "scan negative: glare hidden, scanner shown");

    // process negative: OFX forces the negative stage to neutral
    resetAllToDefaults(ui);
    userSet(ui, "sf_grainEnabled", 1);
    userSet(ui, "sf_film", 12);
    userSet(ui, "sf_rgbToRawMethod", 2);
    userSet(ui, "sf_filmExposureEv", 1.5);
    userSet(ui, "sf_halationEnabled", 1);
    userSet(ui, "sf_process", 2);
    RenderParams got = spektraspa::ReadParams(ui, 0.0);
    check(got.process == ProcessMode::ProcessNegative && !got.grainEnabled && !got.halationEnabled &&
          got.film == kSpektraDefaultFilmIndex && got.rgbToRawMethod == RgbToRawMethod::Hanatos2026 &&
          got.filmExposureEv == 0.0f, "process negative overrides");
    check(!C("sf_film").shown && !C("sf_grainEnabled").shown && !C("sf_cameraUvFilterEnabled").shown &&
          C("sf_paper").shown && C("sf_preflashExposure").shown == false, "process negative visibility");

    // RCM output
    resetAllToDefaults(ui);
    userSet(ui, "sf_outputRole", 2);
    userSet(ui, "sf_rcmInputColorSpace", 3);   // ACEScg
    got = spektraspa::ReadParams(ui, 0.0);
    check(got.outputRole == OutputRole::Rcm && got.inputColorSpace == ColorSpace::AcesCg &&
          got.outputColorSpace == ColorSpace::AcesCg, "RCM: input = output = ACEScg");
    check(C("sf_rcmInputColorSpace").shown && !C("sf_inputColorSpace").shown && !C("sf_sdrOutputColorSpace").shown &&
          !C("sf_scannerEnabled").shown, "RCM visibility");

    // HDR presets
    resetAllToDefaults(ui);
    userSet(ui, "sf_outputRole", 1);
    check(C("sf_hdrPreset").shown && C("sf_hdrPeakNits").shown && !C("sf_sdrOutputColorSpace").shown, "HDR visibility");
    userSet(ui, "sf_hdrPreset", 1);   // PQ 4000
    got = spektraspa::ReadParams(ui, 0.0);
    check(got.outputRole == OutputRole::DisplayHdr && got.hdrPreset == HdrPreset::Pq4000 && got.hdrPeakNits == 4000.0f &&
          got.hdrTransfer == HdrTransfer::Pq && got.hdrToneMapping == HdrToneMapping::HardClip, "HDR preset PQ 4000");
    // the host echoes a CTRL_UPDATE for the values the preset wrote: must not turn it into Custom
    spektraspa::OnControlChanged(ui, H("sf_hdrPeakNits"));
    check(C("sf_hdrPreset").value == 1, "HDR preset survives the echo of its own writes");
    userSet(ui, "sf_hdrPreset", 2);   // HLG 1000
    got = spektraspa::ReadParams(ui, 0.0);
    check(got.hdrTransfer == HdrTransfer::Hlg && got.hdrPeakNits == 1000.0f && got.hdrReferenceWhiteNits == 203.0f,
          "HDR preset HLG 1000");
    userSet(ui, "sf_hdrPeakNits", 2000);
    check(C("sf_hdrPreset").value == 3, "editing peak nits switches the preset to Custom");
    userSet(ui, "sf_hdrPreset", 0);
    check(C("sf_hdrPeakNits").value == 1000 && C("sf_hdrTransfer").value == 0, "back to PQ 1000");
    userSet(ui, "sf_hdrExposureEv", 0.5);
    check(C("sf_hdrPreset").value == 3, "HDR exposure edit -> Custom (as in the OFX plugin)");
    // REST write path (only a refresh reaches the plugin)
    restSet(ui, "sf_hdrPreset", 1);
    check(C("sf_hdrPeakNits").value == 4000, "HDR preset applied after a REST write + refresh");
    restSet(ui, "sf_hdrPeakNits", 1500);
    check(C("sf_hdrPreset").value == 3, "REST edit of peak nits -> Custom");
    // a loaded project (values arrive after init, then a refresh): PQ 1000 with an HDR
    // exposure offset is a legal OFX state and must not turn into Custom
    resetAllToDefaults(ui);
    fSet(H("sf_outputRole"), 1);
    fSet(H("sf_hdrExposureEv"), 0.5);
    spektraspa::RefreshUiState(ui);
    check(C("sf_hdrPreset").value == 0, "loaded PQ 1000 + exposure offset stays PQ 1000");

    // grain synthesis
    resetAllToDefaults(ui);
    check(!C("sf_grainSynthesisSize").shown, "synthesis controls hidden for Preview");
    userSet(ui, "sf_grainEnabled", 1);
    userSet(ui, "sf_grainModel", 2);
    userSet(ui, "sf_grainSynthesisSize", 2.0);
    got = spektraspa::ReadParams(ui, 0.0);
    check(got.grainEnabled && got.grainModel == GrainModel::GrainSynthesis && got.grainSynthesisSize == 2.0f,
          "grain synthesis model");
    check(C("sf_grainSynthesisSize").shown && C("sf_grainSynthesisSamples").shown, "synthesis controls shown");
    check(!C("sf_grainSubLayerCount").shown, "sub layer count hidden while Sublayers is on");
    userSet(ui, "sf_grainSublayersEnabled", 0);
    check(C("sf_grainSubLayerCount").shown, "sub layer count shown when Sublayers is off");
    // New Seed
    const double seed0 = C("sf_grainSeed").value;
    bool changed = false;
    for (int i = 0; i < 4 && !changed; ++i) {
      spektraspa::OnControlChanged(ui, H("sf_grainNewSeed"));
      changed = C("sf_grainSeed").value != seed0;
    }
    check(changed, "New Seed changes the seed");

    // film / paper stock + DIR stock calibration
    resetAllToDefaults(ui);
    userSet(ui, "sf_film", 17);
    userSet(ui, "sf_paper", 6);
    got = spektraspa::ReadParams(ui, 0.0);
    check(got.film == 17 && got.paper == 6, "film 17 (Kodachrome 64) / paper 6 (Vision 2383)");
    const ProfileCurveSet *kc64 = filmProfileCurves(17);
    if (kc64 && kc64->dirGammaSameLayerRgb && kc64->dirGammaSameLayerRgb[0] != filmProfileCurves(kSpektraDefaultFilmIndex)->dirGammaSameLayerRgb[0]) {
      check(std::fabs(got.dirCouplersGammaSameLayerR - kc64->dirGammaSameLayerRgb[0]) < 1e-5 &&
            std::fabs(got.dirCouplersGammaBToG - kc64->dirGammaBToRg[1]) < 1e-5,
            "film change applies the stock DIR calibration");
      userSet(ui, "sf_dirGammaSameLayerRgb_r", 0.5);
      check(C("sf_dirUsesStockCalibration").value == 0, "editing a gamma leaves stock calibration");
      userSet(ui, "sf_dirInhibitionSameLayer", 1.7);
      userSet(ui, "sf_film", 18);
      check(std::fabs(C("sf_dirGammaSameLayerRgb_r").value - 0.5) < 1e-9, "custom gammas kept on film change");
      spektraspa::OnControlChanged(ui, H("sf_dirCalibrateToStock"));
      const ProfileCurveSet *velvia = filmProfileCurves(18);
      check(std::fabs(C("sf_dirGammaSameLayerRgb_r").value - velvia->dirGammaSameLayerRgb[0]) < 1e-5 &&
            C("sf_dirUsesStockCalibration").value == 1 && C("sf_dirInhibitionSameLayer").value == 1.0,
            "Calibrate to Stock: stock gammas, multipliers reset");
      // echo of the calibration writes must not drop back to custom
      spektraspa::OnControlChanged(ui, H("sf_dirGammaRToGb_g"));
      check(C("sf_dirUsesStockCalibration").value == 1, "calibration survives the echo of its own writes");
      // a project whose values arrive one control at a time (gammas before the film)
      resetAllToDefaults(ui);
      restSet(ui, "sf_dirGammaSameLayerRgb_r", kc64->dirGammaSameLayerRgb[0]);
      restSet(ui, "sf_dirGammaSameLayerRgb_g", kc64->dirGammaSameLayerRgb[1]);
      restSet(ui, "sf_dirGammaSameLayerRgb_b", kc64->dirGammaSameLayerRgb[2]);
      restSet(ui, "sf_dirGammaRToGb_g", kc64->dirGammaRToGb[0]);
      restSet(ui, "sf_dirGammaRToGb_b", kc64->dirGammaRToGb[1]);
      restSet(ui, "sf_dirGammaGToRb_r", kc64->dirGammaGToRb[0]);
      restSet(ui, "sf_dirGammaGToRb_b", kc64->dirGammaGToRb[1]);
      restSet(ui, "sf_dirGammaBToRg_r", kc64->dirGammaBToRg[0]);
      restSet(ui, "sf_dirGammaBToRg_g", kc64->dirGammaBToRg[1]);
      restSet(ui, "sf_film", 17);
      check(C("sf_dirUsesStockCalibration").value == 1, "stock flag healed after a control-by-control load");
    } else {
      std::printf("note: film 17 has no distinct DIR calibration, stock-calibration checks skipped\n");
    }

    // auto exposure
    resetAllToDefaults(ui);
    userSet(ui, "sf_autoExposure", 1);
    userSet(ui, "sf_autoExposureMethod", 1);
    want = ofxDefaults();
    want.autoExposure = true;
    want.autoExposureMethod = AutoExposureMethod::Median;
    compareParams(spektraspa::ReadParams(ui, 0.0), want, "auto exposure");

    // colour adaptation sub-switches
    resetAllToDefaults(ui);
    check(!C("sf_colorAdaptationInputCompression").shown, "CA subs hidden when off");
    userSet(ui, "sf_colorAdaptation", 1);
    check(C("sf_colorAdaptationInputCompression").shown && C("sf_colorAdaptationOutputChromaCompression").shown, "CA subs shown");
    userSet(ui, "sf_outputRole", 2);
    check(C("sf_colorAdaptationInputCompression").shown && !C("sf_colorAdaptationOutputChromaCompression").shown,
          "CA output compression hidden with RCM");

    // page note: Film page in Process negative shows only its note
    resetAllToDefaults(ui);
    userSet(ui, "sf_process", 2);
    int filmPage = -1;
    for (const FakeCtrl &c : g) if (c.type == F_PAGE && c.label == "Film") filmPage = c.page;
    int shownOnFilm = 0;
    bool noteShown = false;
    for (const FakeCtrl &c : g) {
      if (c.page != filmPage || c.type == F_PAGE || !c.shown) continue;
      ++shownOnFilm;
      noteShown = noteShown || c.label.find("Not used") == 0;
    }
    check(shownOnFilm == 1 && noteShown, "Film page in Process negative shows only the note");

    std::printf("[3] non-default cases checked\n");
  }

  // ---- 4. field coverage
  std::set<std::string> covered;
  resetAllToDefaults(ui);
  auto drives = fieldsDrivenBy(ui, "defaults", covered);
  fSet(H("sf_outputRole"), 2);   // RCM: rcmInputColorSpace drives the colour spaces
  spektraspa::RefreshUiState(ui);
  auto drivesRcm = fieldsDrivenBy(ui, "rcm", covered);
  for (auto &kv : drivesRcm) {
    if (kv.first != "sf_outputRole" && kv.first != "sf_inputColorSpace" && kv.first != "sf_sdrOutputColorSpace") {
      drives[kv.first].insert(kv.second.begin(), kv.second.end());
    }
  }
  resetAllToDefaults(ui);
  {
    const std::set<std::string> knownSkips = kSpektraAcademyPrinterDensityEnabled
      ? std::set<std::string>{"gpuRenderTiling"}
      : std::set<std::string>{"gpuRenderTiling", "printTiming", "printerLightsR", "printerLightsG", "printerLightsB",
                              "printerLightsGang", "printerLightCalibration"};
    std::string skipped;
    for (const FieldValue &fv : fields(RenderParams{})) {
      if (!fv.ofxSets || covered.count(fv.name)) continue;
      if (knownSkips.count(fv.name)) { skipped += std::string(skipped.empty() ? "" : ", ") + fv.name; continue; }
      check(false, std::string("RenderParams field set by OFX readParams but by no SPA control: ") + fv.name);
    }
    for (const std::string &f : covered) {
      bool ofx = false;
      for (const FieldValue &fv : fields(RenderParams{})) if (f == fv.name) ofx = fv.ofxSets;
      check(ofx, "SPA sets a field the OFX readParams does not: " + f);
    }
    std::printf("[4] %zu RenderParams fields driven by controls; set by OFX but fixed here: %s\n", covered.size(),
                skipped.c_str());
    // every value control must drive something (except UI-only state)
    for (const FakeCtrl &c : g) {
      if (!isValueCtrl(c) || drives.count(c.uid)) continue;
      if (c.uid == "sf_dirUsesStockCalibration" || c.uid == "sf_printerLightsGroup") continue;
      if (c.type == F_OPTION && c.optionList.size() < 2) continue;
      check(false, "control drives no RenderParams field: " + c.uid);
    }
  }

  if (markdown) writeMarkdown(markdown, drives);
  spektraspa::DestroyParamUi(ui);

  std::printf("\n%s: %d error(s)\n", gErrors ? "FAILED" : "PASSED", gErrors);
  return gErrors ? 1 : 0;
}
