// SCRATCH SPA controls for spektrafilm. See SpaParams.h and docs/CONTROLS.md.
//
// Port of the OFX plugin's parameter set (core/reference_ofx/SpektraFilmPlugin.cpp,
// "dev" flavour = full parameter set): describeInContext (labels, options, ranges,
// defaults), syncConditionalParamVisibility (what is hidden in which mode),
// instanceChanged (HDR presets, DIR stock calibration, printer-point gang/group)
// and readParams (control values -> spektrafilm::RenderParams).
//
// Layout: SCRATCH places controls on a grid of 6 columns; rows are global across
// pages, 7 per page (page k starts at row 7k). Automatic placement puts a page on
// ONE row and hides the rest, so every control is placed with PosRowCol. Each page
// is built from sections (a short label in column 0 followed by its controls);
// hidden controls are parked on the page's spare 7th row and the visible ones are
// packed again (Relayout), so a mode switch never leaves holes.

#include "SpaParams.h"

#include "SpektraProfileCurves.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

namespace spektraspa {

namespace {

constexpr int kCols = 6;
constexpr int kPageRows = 7;       // PosRowCol rows per page (global row = page * 7 + row)
constexpr int kUsableRows = 6;     // rows 0..5 are shown; row 6 parks hidden controls
constexpr const char *kVersion = "0.2.1";

// When a control is visible (ported from syncConditionalParamVisibility).
enum Vis : uint8_t {
  V_ALWAYS,
  V_NEVER,             // kept for saving / REST, never shown
  V_SCAN_INVERT,       // scan negative mode only
  V_NOT_RCM,
  V_RCM,
  V_SDR,
  V_HDR,
  V_CA,                // colour adaptation on
  V_CA_NOT_RCM,        // colour adaptation on and output role not RCM
  V_NOT_PROCNEG,       // hidden in Process negative
  V_NOT_SCAN,          // hidden in Scan negative (print stage)
  V_ENLARGER,          // hidden in Process negative and Scan negative
  V_PREFLASH,          // same as V_ENLARGER
  V_PREFLASH_MY,       // ... and with printer-density timing
  V_FILTERS,           // hidden in Scan negative and with printer-density timing
  V_PRINTER_POINTS,    // printer-density timing only, not in Scan negative
  V_SCANNER,           // hidden with RCM output
  V_GLARE,             // hidden with RCM output and in Scan negative
  V_SYNTH,             // grain model = Grain Synthesis (not in Process negative)
  V_SUBLAYER_COUNT,    // not in Process negative, and only when Sublayers is off
};

enum class Kind : uint8_t { Section, Note, Info, Option, Bool, Num, Int, Action };

struct Item {
  Kind kind = Kind::Num;
  std::string name;          // OFX name (+ component suffix); "" for labels
  SpaCtrlHandle h = 0;
  int page = 0;
  int section = -1;          // index of the section label item, -1 = none
  int w = 1;
  Vis vis = V_ALWAYS;
  bool visible = true;
  bool affectsImage = true;
  // value range (numerics) / option count, for clamping on read
  double def = 0.0, lo = 0.0, hi = 0.0;
  int optionCount = 0;
};

struct UiState {
  int process = 0;
  int role = 0;
  bool colorAdaptation = false;
  int grainModel = 0;
  bool sublayers = true;
  int printTiming = 0;
};

struct HdrPresetValues {
  int transfer;
  double referenceWhiteNits;
  double peakNits;
  int toneMapping;
};

HdrPresetValues hdrPresetValues(int preset) {
  switch (preset) {
    case 1: return {0, 203.0, 4000.0, 1};
    case 2: return {1, 203.0, 1000.0, 1};
    default: return {0, 203.0, 1000.0, 1};
  }
}

constexpr int kHdrPresetCustom = static_cast<int>(spektrafilm::HdrPreset::Custom);

// DIR coupler gamma components: control name suffix -> stock curve value.
struct DirGammaComponent {
  const char *name;
  int array;   // 0 sameLayerRgb, 1 RToGb, 2 GToRb, 3 BToRg
  int index;
  double ofxDefault;
};
constexpr DirGammaComponent kDirGammas[] = {
  {"dirGammaSameLayerRgb_r", 0, 0, 0.336}, {"dirGammaSameLayerRgb_g", 0, 1, 0.319}, {"dirGammaSameLayerRgb_b", 0, 2, 0.273},
  {"dirGammaRToGb_g", 1, 0, 0.353}, {"dirGammaRToGb_b", 1, 1, 0.302},
  {"dirGammaGToRb_r", 2, 0, 0.154}, {"dirGammaGToRb_b", 2, 1, 0.353},
  {"dirGammaBToRg_r", 3, 0, 0.168}, {"dirGammaBToRg_g", 3, 1, 0.226},
};

// Values of the controls whose changes trigger linked edits, as last seen. Diffing
// against this (instead of trusting the changed handle alone) makes the linked
// edits work for REST writes / undo too, and ignores the echo of our own writes.
struct SyncSnapshot {
  int hdrPreset = 0;
  double hdr[4] = {0, 0, 0, 0};
  double hdrExposureEv = 0.0;
  int film = 0;
  double dirGammas[std::size(kDirGammas)] = {};
  double printerLights[3] = {0, 0, 0};
  bool gang = false;
  bool group = false;
  bool valid = false;
};

} // namespace

struct ParamUi {
  SuiteCtrl *c = nullptr;
  SuiteLog *log = nullptr;
  std::vector<Item> items;
  std::vector<std::string> pageNames;
  std::unordered_map<std::string, int> byName;          // name -> item index
  std::unordered_map<SpaCtrlHandle, int> byHandle;       // handle -> item index
  SpaCtrlHandle newSeed = -1;
  SpaCtrlHandle calibrate = -1;
  int dirStatusItem = -1;
  SyncSnapshot snap;
  bool syncing = false;
  std::mt19937 rng{std::random_device{}()};
};

namespace {

// ---- value access ----------------------------------------------------------------

const Item *find(const ParamUi *ui, const char *name) {
  auto it = ui->byName.find(name);
  return it == ui->byName.end() ? nullptr : &ui->items[static_cast<size_t>(it->second)];
}

double getD(const ParamUi *ui, const char *name, double fallback) {
  const Item *it = find(ui, name);
  if (!it || !ui->c->GetDouble) return fallback;
  return ui->c->GetDouble(it->h);
}

int getI(const ParamUi *ui, const char *name, int fallback) {
  const Item *it = find(ui, name);
  if (!it) return fallback;
  if (it->kind == Kind::Option) {
    const int v = ui->c->GetInt ? ui->c->GetInt(it->h) : fallback;
    return std::clamp(v, 0, std::max(0, it->optionCount - 1));
  }
  if (!ui->c->GetDouble) return fallback;
  return static_cast<int>(std::lround(ui->c->GetDouble(it->h)));
}

bool getB(const ParamUi *ui, const char *name, bool fallback) {
  const Item *it = find(ui, name);
  if (!it || !ui->c->GetBool) return fallback;
  return ui->c->GetBool(it->h);
}

float getF(const ParamUi *ui, const char *name, double fallback) {
  return static_cast<float>(getD(ui, name, fallback));
}

void setD(ParamUi *ui, const char *name, double v) {
  const Item *it = find(ui, name);
  if (it && ui->c->SetDouble) ui->c->SetDouble(it->h, v);
}

void setI(ParamUi *ui, const char *name, int v) {
  const Item *it = find(ui, name);
  if (!it) return;
  if (it->kind == Kind::Option) {
    if (ui->c->SetInt) ui->c->SetInt(it->h, v);
  } else if (ui->c->SetDouble) {
    ui->c->SetDouble(it->h, static_cast<double>(v));
  }
}

void setB(ParamUi *ui, const char *name, bool v) {
  const Item *it = find(ui, name);
  if (it && ui->c->SetBool) ui->c->SetBool(it->h, v);
}

// ---- building ----------------------------------------------------------------------

// Option lists are comma separated in SPA: a label must not contain a comma.
std::string optionLabel(const char *label) {
  std::string s = label ? label : "";
  for (size_t p = s.find(','); p != std::string::npos; p = s.find(',', p)) {
    // "a, b" -> "a / b"
    const bool spaceAfter = p + 1 < s.size() && s[p + 1] == ' ';
    s.replace(p, spaceAfter ? 2 : 1, " / ");
  }
  return s;
}

std::string joinOptions(const std::vector<std::string> &labels) {
  std::string out;
  for (size_t i = 0; i < labels.size(); ++i) {
    if (i) out += ',';
    out += optionLabel(labels[i].c_str());
  }
  return out;
}

struct Builder {
  ParamUi *ui;
  SuiteCtrl *c;
  int page = -1;
  int section = -1;

  int add(Item it) {
    it.page = page;
    if (it.kind != Kind::Section && it.kind != Kind::Note && it.kind != Kind::Info) {
      it.section = section;
    }
    ui->items.push_back(std::move(it));
    const int index = static_cast<int>(ui->items.size() - 1);
    const Item &added = ui->items.back();
    if (!added.name.empty()) ui->byName[added.name] = index;
    if (added.h >= 0) ui->byHandle[added.h] = index;
    return index;
  }

  void Page(const char *name) {
    c->Page(name);
    ++page;
    section = -1;
    ui->pageNames.push_back(name);
    // shown instead of the page's controls when the current mode uses none of them
    Item note;
    note.kind = Kind::Note;
    note.h = c->Label("Not used with the current Mode / Output Role");
    note.w = 4;
    note.affectsImage = false;
    add(note);
  }

  void Section(const char *label) {
    Item it;
    it.kind = Kind::Section;
    it.h = c->Label(label);
    it.w = 1;
    it.affectsImage = false;
    section = add(it);
    ui->items[static_cast<size_t>(section)].section = section;
  }

  // a section without a heading label (controls start on a new row at column 0)
  void Break() {
    Item it;
    it.kind = Kind::Section;
    it.h = -1;
    it.w = 0;
    it.affectsImage = false;
    section = add(it);
    ui->items[static_cast<size_t>(section)].section = section;
  }

  void Info(const char *text, int w) {
    Item it;
    it.kind = Kind::Info;
    it.h = c->Label(text);
    it.w = w;
    it.affectsImage = false;
    add(it);
  }

  int Opt(const char *name, const char *label, const std::vector<std::string> &options, int def, Vis vis) {
    def = std::clamp(def, 0, static_cast<int>(options.size()) - 1);
    const std::string uid = std::string("sf_") + name;
    Item it;
    it.kind = Kind::Option;
    it.name = name;
    it.h = c->Option(uid.c_str(), label, joinOptions(options).c_str(), def);
    it.vis = vis;
    it.def = def;
    it.optionCount = static_cast<int>(options.size());
    return add(it);
  }

  int Bool(const char *name, const char *label, bool def, Vis vis) {
    const std::string uid = std::string("sf_") + name;
    Item it;
    it.kind = Kind::Bool;
    it.name = name;
    it.h = c->Boolean(uid.c_str(), label, def, false);
    it.vis = vis;
    it.def = def ? 1.0 : 0.0;
    return add(it);
  }

  int Num(const char *name, const char *label, double def, double lo, double hi, double inc, bool animate, Vis vis) {
    def = std::clamp(def, lo, hi);
    const std::string uid = std::string("sf_") + name;
    Item it;
    it.kind = Kind::Num;
    it.name = name;
    it.h = c->Numeric(uid.c_str(), label, def, lo, hi, inc, animate);
    it.vis = vis;
    it.def = def;
    it.lo = lo;
    it.hi = hi;
    return add(it);
  }

  int Int(const char *name, const char *label, int def, int lo, int hi, Vis vis) {
    const int index = Num(name, label, def, lo, hi, 1.0, false, vis);
    ui->items[static_cast<size_t>(index)].kind = Kind::Int;
    return index;
  }

  SpaCtrlHandle Act(const char *uidName, const char *label, Vis vis) {
    const std::string uid = std::string("sf_") + uidName;
    Item it;
    it.kind = Kind::Action;
    it.name = uidName;
    it.h = c->ActionUID ? c->ActionUID(label, uid.c_str()) : c->Action(label);
    it.vis = vis;
    add(it);
    return it.h;
  }
};

std::vector<std::string> profileNames(bool film) {
  const uint32_t count = film ? spektrafilm::kSpektraFilmCount : spektrafilm::kSpektraPaperCount;
  std::vector<std::string> names;
  for (uint32_t i = 0; i < count; ++i) {
    const spektrafilm::ProfileCurveSet *p = film ? spektrafilm::filmProfileCurves(static_cast<int32_t>(i))
                                                 : spektrafilm::paperProfileCurves(static_cast<int32_t>(i));
    names.push_back(p && p->name ? p->name : (film ? "Unknown Film" : "Unknown Paper"));
  }
  return names;
}

const float *stockDirArray(const spektrafilm::ProfileCurveSet *curves, int array) {
  if (!curves) return nullptr;
  switch (array) {
    case 0: return curves->dirGammaSameLayerRgb;
    case 1: return curves->dirGammaRToGb;
    case 2: return curves->dirGammaGToRb;
    default: return curves->dirGammaBToRg;
  }
}

const spektrafilm::ProfileCurveSet *filmCurves(int film) {
  const spektrafilm::ProfileCurveSet *curves = spektrafilm::filmProfileCurves(film);
  return curves ? curves : spektrafilm::filmProfileCurves(spektrafilm::kSpektraDefaultFilmIndex);
}

bool stockDirGammas(int film, double (&out)[std::size(kDirGammas)]) {
  const spektrafilm::ProfileCurveSet *curves = filmCurves(film);
  for (int a = 0; a < 4; ++a) {
    if (!stockDirArray(curves, a)) return false;
  }
  for (size_t i = 0; i < std::size(kDirGammas); ++i) {
    out[i] = stockDirArray(curves, kDirGammas[i].array)[kDirGammas[i].index];
  }
  return true;
}

void buildControls(ParamUi *ui) {
  Builder b{ui, ui->c};
  const bool apd = spektrafilm::kSpektraAcademyPrinterDensityEnabled;

  // ---- Color --------------------------------------------------------------------
  b.Page("Color");
  b.Section("Input");
  b.Opt("process", "Mode", {"Print simulation", "Scan negative", "Process negative"}, 0, V_ALWAYS);
  b.Bool("scanNegativeInvert", "Invert Negative Scan", false, V_SCAN_INVERT);
  b.Opt("inputColorSpace", "Input Color Space",
        {"ARRI LogC4", "ARRI LogC3 EI800", "BMDFilm WideGamut Gen5", "DaVinci Intermediate WideGamut",
         "RED Log3G10 REDWideGamutRGB", "Sony S-Log3 S-Gamut3", "Sony S-Log3 S-Gamut3.Cine",
         "Canon Log2 CinemaGamut D55", "Canon Log3 CinemaGamut D55", "Panasonic V-Log V-Gamut", "ACES2065-1",
         "ACEScg", "ACEScct", "ACEScc", "Linear Rec.2020", "Linear Rec.709", "Linear P3-D65", "sRGB", "Display P3",
         "ProPhoto RGB", "Adobe RGB (1998)", "DCI-P3", "P3-D65 Gamma 2.2", "P3-D65 Gamma 2.6", "Rec.709 Gamma 2.2",
         "Rec.709 Gamma 2.4"},
        0, V_NOT_RCM);
  b.Opt("rcmInputColorSpace", "Input Color Space",
        {"DaVinci Intermediate WideGamut", "BMDFilm WideGamut Gen5", "ACES2065-1", "ACEScg", "ACEScct", "ACEScc",
         "Linear Rec.2020", "Linear Rec.709", "Linear P3-D65", "Rec.709 Gamma 2.4", "Rec.709 Gamma 2.2", "sRGB",
         "Display P3", "P3-D65 Gamma 2.2", "P3-D65 Gamma 2.6", "DCI-P3"},
        0, V_RCM);
  b.Section("Output");
  b.Opt("outputRole", "Output Role", {"Display Out SDR", "Display Out HDR", "RCM/ACES (Beta)"}, 0, V_ALWAYS);
  b.Opt("sdrOutputColorSpace", "Output Color Space",
        {"sRGB", "Display P3", "ProPhoto RGB", "Adobe RGB (1998)", "DCI-P3", "P3-D65 Gamma 2.2", "P3-D65 Gamma 2.6",
         "Rec.709 Gamma 2.2", "Rec.709 Gamma 2.4"},
        8, V_SDR);
  b.Num("hdrExposureEv", "HDR Exposure EV", 0.0, -8.0, 8.0, 0.01, true, V_HDR);
  b.Section("HDR");
  b.Opt("hdrPreset", "HDR Preset", {"PQ 1000", "PQ 4000", "HLG 1000", "Custom"}, 0, V_HDR);
  b.Opt("hdrTransfer", "HDR Transfer", {"Rec.2100 ST2084 (PQ)", "Rec.2100 HLG"}, 0, V_HDR);
  // written by the HDR preset: not animatable (SCRATCH drops plugin writes to animated numerics)
  b.Num("hdrReferenceWhiteNits", "Reference White Nits", 203.0, 48.0, 1000.0, 1.0, false, V_HDR);
  b.Num("hdrPeakNits", "Peak Nits", 1000.0, 100.0, 10000.0, 10.0, false, V_HDR);
  b.Opt("hdrToneMapping", "HDR Tone Mapping", {"Soft Rolloff", "Hard Clip"}, 1, V_HDR);
  b.Section("Adaptation");
  b.Bool("colorAdaptation", "Color Adaptation", false, V_ALWAYS);
  b.Bool("colorAdaptationInputCompression", "Input Compression", true, V_CA);
  b.Bool("colorAdaptationCurveSmoothing", "Curve Smoothing", true, V_CA);
  b.Bool("colorAdaptationOutputLightnessCompression", "Output Lightness Compression", true, V_CA_NOT_RCM);
  b.Bool("colorAdaptationOutputChromaCompression", "Output Chroma Compression", true, V_CA_NOT_RCM);

  // ---- Filtering ------------------------------------------------------------------
  b.Page("Filtering");
  b.Section("Camera");
  b.Bool("cameraUvFilterEnabled", "Filter UV", false, V_NOT_PROCNEG);
  b.Num("cameraUvCutNm", "UV Cut nm", 410.0, 380.0, 450.0, 1.0, true, V_NOT_PROCNEG);
  b.Bool("cameraIrFilterEnabled", "Filter IR", false, V_NOT_PROCNEG);
  b.Num("cameraIrCutNm", "IR Cut nm", 675.0, 600.0, 780.0, 1.0, true, V_NOT_PROCNEG);

  // ---- Film Plane (enlarger) ------------------------------------------------------
  b.Page("Film Plane");
  b.Section("Enlarger");
  b.Num("enlargerScale", "Scale", 1.0, 1.0, 32.0, 0.01, true, V_ENLARGER);
  b.Num("enlargerOffsetXPercent", "Offset X %", 0.0, -100.0, 100.0, 0.1, true, V_ENLARGER);
  b.Num("enlargerOffsetYPercent", "Offset Y %", 0.0, -100.0, 100.0, 0.1, true, V_ENLARGER);

  // ---- Film -----------------------------------------------------------------------
  b.Page("Film");
  b.Section("Stock");
  b.Opt("film", "Stock", profileNames(true), spektrafilm::kSpektraDefaultFilmIndex, V_NOT_PROCNEG);
  b.Opt("filmFormat", "Film Format", {"8mm", "Super 8", "16mm", "Super 16", "35mm", "Super 35", "65mm", "70mm / IMAX"}, 4,
        V_NOT_PROCNEG);
  b.Opt("rgbToRawMethod", "RGB to Raw", {"Hanatos 2026", "Hanatos 2025", "Mallett 2019"}, 0, V_NOT_PROCNEG);
  b.Section("Exposure");
  b.Num("filmExposureEv", "Exposure EV", 0.0, -8.0, 8.0, 0.01, true, V_NOT_PROCNEG);
  b.Bool("autoExposure", "Auto Exposure", false, V_NOT_PROCNEG);
  b.Opt("autoExposureMethod", "Auto Exposure Meter", {"Center weighted", "Median"}, 0, V_NOT_PROCNEG);
  b.Section("Develop");
  b.Opt("filmPushPullMode", "Push / Pull Mode", {"Standard", "Experimental"}, 0, V_NOT_PROCNEG);
  b.Num("filmPushPullStops", "Film Push / Pull Stops", 0.0, -2.0, 2.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("negativeBleachBypassAmount", "Negative Bleach Bypass", 0.0, 0.0, 1.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("negativeLeucoCyanCoupling", "Leuco-Cyan Coupling", 1.0, 0.0, 2.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("filmGamma", "Gamma", 1.0, 0.1, 2.0, 0.01, true, V_NOT_PROCNEG);

  // ---- Print ----------------------------------------------------------------------
  b.Page("Print");
  b.Section("Paper");
  b.Opt("paper", "Paper", profileNames(false), spektrafilm::kSpektraDefaultPaperIndex, V_NOT_SCAN);
  if (apd) {
    b.Opt("printTiming", "Print Timing", {"Filtered Enlarger", "Printer Density"}, 0, V_NOT_SCAN);
  } else {
    b.Opt("printTiming", "Print Timing", {"Filtered Enlarger"}, 0, V_NOT_SCAN);
  }
  b.Num("printExposureEv", "Exposure EV", 0.0, -5.0, 5.0, 0.01, true, V_NOT_SCAN);
  b.Num("printGamma", "Gamma", 1.0, 0.1, 2.0, 0.01, true, V_NOT_SCAN);
  b.Num("printPushPullStops", "Print Push / Pull Stops", 0.0, -2.0, 2.0, 0.01, true, V_NOT_SCAN);
  b.Section("Shape");
  b.Num("printBleachBypassAmount", "Print Bleach Bypass", 0.0, 0.0, 1.0, 0.01, true, V_NOT_SCAN);
  b.Num("printShadowShape", "Shadow Shape", 0.0, -1.0, 1.0, 0.01, true, V_NOT_SCAN);
  b.Num("printHighlightShape", "Highlight Shape", 0.0, -1.0, 1.0, 0.01, true, V_NOT_SCAN);
  b.Section("Filters");
  b.Num("filterC", "C Filter", 0.0, 0.0, 120.0, 0.1, true, V_FILTERS);
  b.Num("filterMShift", "M Filter Shift", 0.0, -60.0, 60.0, 0.1, true, V_FILTERS);
  b.Num("filterYShift", "Y Filter Shift", 0.0, -60.0, 60.0, 0.1, true, V_FILTERS);
  b.Section("Preflash");
  b.Num("preflashExposure", "Preflash Exposure", 0.0, 0.0, 1.0, 0.001, true, V_PREFLASH);
  b.Num("preflashMFilterShift", "Preflash M Filter Shift", 0.0, -60.0, 60.0, 0.1, true, V_PREFLASH_MY);
  b.Num("preflashYFilterShift", "Preflash Y Filter Shift", 0.0, -60.0, 60.0, 0.1, true, V_PREFLASH_MY);
  if (apd) {
    // linked by Gang / Group (the plugin rewrites them): not animatable
    b.Section("Printer Pts");
    b.Num("printerLightR", "Printer Point R", 0.0, -24.0, 24.0, 0.1, false, V_PRINTER_POINTS);
    b.Num("printerLightG", "Printer Point G", 0.0, -24.0, 24.0, 0.1, false, V_PRINTER_POINTS);
    b.Num("printerLightB", "Printer Point B", 0.0, -24.0, 24.0, 0.1, false, V_PRINTER_POINTS);
    b.Bool("printerLightCalibration", "Printer Point Calibration", true, V_PRINTER_POINTS);
    b.Bool("printerLightsGang", "Gang Printer Points", false, V_PRINTER_POINTS);
    const int group = b.Bool("printerLightsGroup", "Group Printer Points", false, V_PRINTER_POINTS);
    ui->items[static_cast<size_t>(group)].affectsImage = false;   // UI linking only
  }

  // ---- Couplers (DIR) -------------------------------------------------------------
  b.Page("Couplers");
  b.Section("DIR");
  b.Num("dirAmount", "Amount", 0.0, 0.0, 2.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("dirDiffusionUm", "Diffusion um", 20.0, 0.0, 100.0, 0.1, true, V_NOT_PROCNEG);
  b.Num("dirDiffusionTailUm", "Tail um", 200.0, 0.0, 1000.0, 1.0, true, V_NOT_PROCNEG);
  b.Num("dirDiffusionTailWeight", "Tail Weight", 0.06, 0.0, 1.0, 0.001, true, V_NOT_PROCNEG);
  b.Section("Inhibition");
  // reset by Calibrate to Stock: not animatable
  b.Num("dirInhibitionSameLayer", "Same-Layer Inhibition", 1.0, 0.0, 2.0, 0.01, false, V_NOT_PROCNEG);
  b.Num("dirInhibitionInterlayer", "Interlayer Inhibition", 1.0, 0.0, 2.0, 0.01, false, V_NOT_PROCNEG);
  ui->calibrate = b.Act("dirCalibrateToStock", "Calibrate to Stock", V_NOT_PROCNEG);
  {
    Item status;
    status.kind = Kind::Info;
    status.h = ui->c->Label("Gammas: stock");
    status.w = 2;
    status.vis = V_NOT_PROCNEG;
    status.affectsImage = false;
    ui->dirStatusItem = b.add(status);
    ui->items[static_cast<size_t>(ui->dirStatusItem)].section = b.section;
  }
  // gamma defaults = the default stock's calibration (the OFX plugin applies it when an
  // instance is created); written on film change / Calibrate: not animatable
  double stock[std::size(kDirGammas)];
  const bool haveStock = stockDirGammas(spektrafilm::kSpektraDefaultFilmIndex, stock);
  auto gammaDefault = [&](size_t i) { return std::clamp(haveStock ? stock[i] : kDirGammas[i].ofxDefault, 0.0, 1.0); };
  b.Section("Same-Layer");
  b.Num("dirGammaSameLayerRgb_r", "Same-Layer Gamma R", gammaDefault(0), 0.0, 1.0, 0.001, false, V_NOT_PROCNEG);
  b.Num("dirGammaSameLayerRgb_g", "Same-Layer Gamma G", gammaDefault(1), 0.0, 1.0, 0.001, false, V_NOT_PROCNEG);
  b.Num("dirGammaSameLayerRgb_b", "Same-Layer Gamma B", gammaDefault(2), 0.0, 1.0, 0.001, false, V_NOT_PROCNEG);
  b.Section("R -> G/B");
  b.Num("dirGammaRToGb_g", "R -> G Gamma", gammaDefault(3), 0.0, 1.0, 0.001, false, V_NOT_PROCNEG);
  b.Num("dirGammaRToGb_b", "R -> B Gamma", gammaDefault(4), 0.0, 1.0, 0.001, false, V_NOT_PROCNEG);
  b.Section("G -> R/B");
  b.Num("dirGammaGToRb_r", "G -> R Gamma", gammaDefault(5), 0.0, 1.0, 0.001, false, V_NOT_PROCNEG);
  b.Num("dirGammaGToRb_b", "G -> B Gamma", gammaDefault(6), 0.0, 1.0, 0.001, false, V_NOT_PROCNEG);
  b.Section("B -> R/G");
  b.Num("dirGammaBToRg_r", "B -> R Gamma", gammaDefault(7), 0.0, 1.0, 0.001, false, V_NOT_PROCNEG);
  b.Num("dirGammaBToRg_g", "B -> G Gamma", gammaDefault(8), 0.0, 1.0, 0.001, false, V_NOT_PROCNEG);
  {
    // hidden state (OFX defineHiddenBool): gammas follow the stock until edited
    const int i = b.Bool("dirUsesStockCalibration", "Uses Stock Calibration", true, V_NEVER);
    ui->items[static_cast<size_t>(i)].affectsImage = false;
  }

  // ---- Grain (two pages) ----------------------------------------------------------
  const int grainModels = 3;   // dev flavour: Preview, Production, Grain Synthesis
  const std::vector<std::string> grainModelOptions = {"Preview", "Production", "Grain Synthesis"};
  b.Page("Grain 1");
  b.Section("Grain");
  b.Bool("grainEnabled", "Enabled", false, V_NOT_PROCNEG);
  b.Opt("grainModel", "Model", std::vector<std::string>(grainModelOptions.begin(), grainModelOptions.begin() + grainModels),
        0, V_NOT_PROCNEG);
  b.Num("grainAmount", "Amount", 1.0, 0.0, 2.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("grainSaturation", "Saturation", 1.0, 0.0, 1.0, 0.01, true, V_NOT_PROCNEG);
  b.Bool("grainAnimate", "Animate", true, V_NOT_PROCNEG);
  b.Section("Particles");
  b.Num("grainParticleAreaUm2", "Particle Area um2", 0.1, 0.01, 5.0, 0.01, true, V_NOT_PROCNEG);
  b.Bool("grainSublayersEnabled", "Sublayers", true, V_NOT_PROCNEG);
  b.Int("grainSubLayerCount", "Sub Layer Count", 1, 1, 8, V_SUBLAYER_COUNT);
  // the OFX plugin randomises the seed per new instance; here: fixed default + New Seed
  b.Int("grainSeed", "Seed", 0, 0, 1000000, V_NOT_PROCNEG);
  ui->newSeed = b.Act("grainNewSeed", "New Seed", V_NOT_PROCNEG);
  b.Section("Synthesis");
  b.Num("grainSynthesisSize", "Synthesis Size", 1.0, 0.25, 4.0, 0.01, true, V_SYNTH);
  b.Num("grainSynthesisAmount", "Synthesis Amount", 1.0, 0.0, 3.0, 0.01, true, V_SYNTH);
  b.Num("grainSynthesisSharpness", "Synthesis Sharpness", 1.0, 0.25, 4.0, 0.01, true, V_SYNTH);
  b.Num("grainSynthesisQuality", "Synthesis Quality", 1.0, 0.25, 4.0, 0.01, true, V_SYNTH);
  b.Section("Blur");
  b.Num("grainFinalBlurUm", "Final Grain Blur", 7.17, 0.0, 25.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("grainBlurDyeCloudsUm", "Dye Cloud Blur um", 1.0, 0.0, 10.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("grainMicroStructure_scale", "Micro Structure Scale", 0.2, 0.0, 10.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("grainMicroStructure_sigmaNm", "Micro Structure Sigma nm", 30.0, 0.0, 500.0, 0.1, true, V_NOT_PROCNEG);

  b.Page("Grain 2");
  b.Section("Particle Scale");
  b.Num("grainParticleScale_r", "Particle Scale R", 1.2, 0.01, 10.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("grainParticleScale_g", "Particle Scale G", 1.0, 0.01, 10.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("grainParticleScale_b", "Particle Scale B", 2.5, 0.01, 10.0, 0.01, true, V_NOT_PROCNEG);
  b.Section("Layer Scale");
  b.Num("grainParticleScaleLayers_0", "Layer Scale 1", 6.0, 0.01, 20.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("grainParticleScaleLayers_1", "Layer Scale 2", 1.0, 0.01, 20.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("grainParticleScaleLayers_2", "Layer Scale 3", 0.4, 0.01, 20.0, 0.01, true, V_NOT_PROCNEG);
  b.Section("Density Min");
  b.Num("grainDensityMin_r", "Density Min R", 0.04, 0.0, 1.0, 0.001, true, V_NOT_PROCNEG);
  b.Num("grainDensityMin_g", "Density Min G", 0.05, 0.0, 1.0, 0.001, true, V_NOT_PROCNEG);
  b.Num("grainDensityMin_b", "Density Min B", 0.06, 0.0, 1.0, 0.001, true, V_NOT_PROCNEG);
  b.Section("Uniformity");
  b.Num("grainUniformity_r", "Uniformity R", 0.99, 0.0, 1.0, 0.001, true, V_NOT_PROCNEG);
  b.Num("grainUniformity_g", "Uniformity G", 0.97, 0.0, 1.0, 0.001, true, V_NOT_PROCNEG);
  b.Num("grainUniformity_b", "Uniformity B", 0.98, 0.0, 1.0, 0.001, true, V_NOT_PROCNEG);

  // ---- Grain Synth ----------------------------------------------------------------
  b.Page("Grain Synth");
  b.Section("Sampling");
  b.Int("grainSynthesisSamples", "Samples", 128, 1, 2048, V_NOT_PROCNEG);
  b.Int("grainSynthesisMaxGrainsPerCell", "Max Grains Per Cell", 32, 1, 128, V_NOT_PROCNEG);
  b.Num("grainSynthesisCellSizeRatio", "Cell Size Ratio", 1.0, 0.25, 2.0, 0.01, true, V_NOT_PROCNEG);
  // OFX min 1e-6; SCRATCH stores numerics to 5 decimals, so the floor is 1e-5 here
  b.Num("grainSynthesisCoverageEpsilon", "Coverage Epsilon", 0.0001, 0.00001, 0.01, 0.00001, true, V_NOT_PROCNEG);
  b.Bool("grainSynthesisLayered", "Layered", true, V_NOT_PROCNEG);
  b.Section("Radius");
  b.Num("grainSynthesisMeanRadiusUm", "Mean Radius um", 0.25, 0.05, 10.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("grainSynthesisRadiusStdDevRatio", "Radius StdDev Ratio", 0.0, 0.0, 1.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("grainSynthesisMaxRadiusQuantile", "Max Radius Quantile", 0.999, 0.95, 0.9999, 0.0001, true, V_NOT_PROCNEG);
  b.Num("grainSynthesisObservationSigmaUm", "Observation Aperture Sigma um", 1.0, 0.0, 20.0, 0.01, true, V_NOT_PROCNEG);
  b.Section("Radius Scale");
  b.Num("grainSynthesisRadiusScale_r", "Radius Scale R", 1.2, 0.01, 10.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("grainSynthesisRadiusScale_g", "Radius Scale G", 1.0, 0.01, 10.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("grainSynthesisRadiusScale_b", "Radius Scale B", 2.5, 0.01, 10.0, 0.01, true, V_NOT_PROCNEG);
  b.Section("Layer Scale");
  b.Num("grainSynthesisLayerScale_0", "Layer Scale 1", 6.0, 0.01, 20.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("grainSynthesisLayerScale_1", "Layer Scale 2", 1.0, 0.01, 20.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("grainSynthesisLayerScale_2", "Layer Scale 3", 0.4, 0.01, 20.0, 0.01, true, V_NOT_PROCNEG);

  // ---- Halation -------------------------------------------------------------------
  b.Page("Halation");
  b.Section("Halation");
  b.Bool("halationEnabled", "Enabled", false, V_NOT_PROCNEG);
  b.Num("halationAmount", "Amount", 1.0, 0.0, 4.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("halationScale", "Scale", 1.0, 0.0, 4.0, 0.01, true, V_NOT_PROCNEG);
  b.Section("Strength");
  b.Num("halationStrength_r", "Strength R", 0.05, 0.0, 1.0, 0.001, true, V_NOT_PROCNEG);
  b.Num("halationStrength_g", "Strength G", 0.015, 0.0, 1.0, 0.001, true, V_NOT_PROCNEG);
  b.Num("halationStrength_b", "Strength B", 0.0, 0.0, 1.0, 0.001, true, V_NOT_PROCNEG);
  b.Section("Boost");
  b.Num("halationBoostEv", "Boost EV", 0.0, 0.0, 20.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("halationBoostRange", "Boost Range", 0.3, 0.0, 1.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("halationProtectEv", "Protect EV", 4.0, 0.0, 10.0, 0.01, true, V_NOT_PROCNEG);
  b.Section("Scatter");
  b.Num("scatterAmount", "Scatter Amount", 1.0, 0.0, 2.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("scatterScale", "Scatter Scale", 1.0, 0.0, 4.0, 0.01, true, V_NOT_PROCNEG);

  // ---- Diffusion ------------------------------------------------------------------
  const std::vector<std::string> families = {"Glimmerglass", "Black Pro-Mist", "Pro-Mist", "CineBloom"};
  b.Page("Diffusion");
  b.Section("Camera");
  b.Bool("cameraDiffusionEnabled", "Camera Enabled", false, V_NOT_PROCNEG);
  b.Opt("cameraDiffusionFamily", "Camera Family", families, 1, V_NOT_PROCNEG);
  b.Num("cameraDiffusionStrength", "Camera Strength", 0.5, 0.0, 2.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("cameraDiffusionSpatialScale", "Camera Spatial Scale", 1.0, 0.0, 4.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("cameraDiffusionHaloWarmth", "Camera Halo Warmth", 0.0, -1.5, 1.5, 0.01, true, V_NOT_PROCNEG);
  b.Section("Core / Halo");
  b.Num("cameraDiffusionCoreIntensity", "Camera Core Intensity", 1.0, 0.0, 4.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("cameraDiffusionCoreSize", "Camera Core Size", 1.0, 0.1, 4.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("cameraDiffusionHaloIntensity", "Camera Halo Intensity", 1.0, 0.0, 4.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("cameraDiffusionHaloSize", "Camera Halo Size", 1.0, 0.1, 4.0, 0.01, true, V_NOT_PROCNEG);
  b.Section("Bloom");
  b.Num("cameraDiffusionBloomIntensity", "Camera Bloom Intensity", 1.0, 0.0, 4.0, 0.01, true, V_NOT_PROCNEG);
  b.Num("cameraDiffusionBloomSize", "Camera Bloom Size", 1.0, 0.1, 4.0, 0.01, true, V_NOT_PROCNEG);
  b.Section("Print");
  b.Bool("printDiffusionEnabled", "Print Enabled", false, V_NOT_SCAN);
  b.Opt("printDiffusionFamily", "Print Family", families, 1, V_NOT_SCAN);
  b.Num("printDiffusionStrength", "Print Strength", 0.5, 0.0, 2.0, 0.01, true, V_NOT_SCAN);
  b.Num("printDiffusionSpatialScale", "Print Spatial Scale", 1.0, 0.0, 4.0, 0.01, true, V_NOT_SCAN);
  b.Num("printDiffusionHaloWarmth", "Print Halo Warmth", 0.0, -1.5, 1.5, 0.01, true, V_NOT_SCAN);
  b.Section("Core / Halo");
  b.Num("printDiffusionCoreIntensity", "Print Core Intensity", 1.0, 0.0, 4.0, 0.01, true, V_NOT_SCAN);
  b.Num("printDiffusionCoreSize", "Print Core Size", 1.0, 0.1, 4.0, 0.01, true, V_NOT_SCAN);
  b.Num("printDiffusionHaloIntensity", "Print Halo Intensity", 1.0, 0.0, 4.0, 0.01, true, V_NOT_SCAN);
  b.Num("printDiffusionHaloSize", "Print Halo Size", 1.0, 0.1, 4.0, 0.01, true, V_NOT_SCAN);
  b.Section("Bloom");
  b.Num("printDiffusionBloomIntensity", "Print Bloom Intensity", 1.0, 0.0, 4.0, 0.01, true, V_NOT_SCAN);
  b.Num("printDiffusionBloomSize", "Print Bloom Size", 1.0, 0.1, 4.0, 0.01, true, V_NOT_SCAN);

  // ---- Scanner --------------------------------------------------------------------
  b.Page("Scanner");
  b.Section("Scanner");
  b.Bool("scannerEnabled", "Enabled", false, V_SCANNER);
  b.Num("scannerMtf50LpMm", "MTF50 lp/mm", 60.0, 0.0, 300.0, 0.1, true, V_SCANNER);
  b.Num("scannerUnsharpRadiusUm", "Unsharp Radius um", 5.0, 0.0, 100.0, 0.1, true, V_SCANNER);
  b.Num("scannerUnsharpAmount", "Unsharp Amount", 0.7, 0.0, 4.0, 0.01, true, V_SCANNER);
  b.Section("Levels");
  b.Bool("scannerWhiteCorrection", "White Correction", false, V_SCANNER);
  b.Num("scannerWhiteLevel", "White Level", 0.98, 0.0, 1.0, 0.001, true, V_SCANNER);
  b.Bool("scannerBlackCorrection", "Black Correction", false, V_SCANNER);
  b.Num("scannerBlackLevel", "Black Level", 0.01, 0.0, 1.0, 0.001, true, V_SCANNER);
  b.Section("Glare");
  b.Num("glarePercent", "Glare Percent", 0.03, 0.0, 0.2, 0.001, true, V_GLARE);
  b.Num("glareRoughness", "Glare Roughness", 0.7, 0.0, 4.0, 0.01, true, V_GLARE);
  b.Num("glareBlur", "Glare Blur", 0.5, 0.0, 32.0, 0.01, true, V_GLARE);

  // ---- Info -----------------------------------------------------------------------
  b.Page("Info");
  b.Break();
  const std::string version = std::string("spektrafilm ") + kVersion + " (SCRATCH SPA port)";
  b.Info(version.c_str(), kCols);
  b.Break();
  b.Info("Created by: Aedan Diez", kCols);
  b.Break();
  b.Info("Based on work by: Andrea Volpato & Johannes Hanika", kCols);
}

// ---- visibility and layout -----------------------------------------------------------

UiState readState(const ParamUi *ui) {
  UiState s;
  s.process = getI(ui, "process", 0);
  s.role = getI(ui, "outputRole", 0);
  s.colorAdaptation = getB(ui, "colorAdaptation", false);
  s.grainModel = getI(ui, "grainModel", 0);
  s.sublayers = getB(ui, "grainSublayersEnabled", true);
  s.printTiming = getI(ui, "printTiming", 0);
  return s;
}

bool visibleIn(Vis v, const UiState &s) {
  const bool scan = s.process == static_cast<int>(spektrafilm::ProcessMode::ScanNegative);
  const bool procNeg = s.process == static_cast<int>(spektrafilm::ProcessMode::ProcessNegative);
  const bool sdr = s.role == static_cast<int>(spektrafilm::OutputRole::DisplaySdr);
  const bool hdr = s.role == static_cast<int>(spektrafilm::OutputRole::DisplayHdr);
  const bool rcm = s.role == static_cast<int>(spektrafilm::OutputRole::Rcm);
  const bool apd = spektrafilm::kSpektraAcademyPrinterDensityEnabled &&
    s.printTiming == static_cast<int>(spektrafilm::PrintTimingMode::ApdPrinterDensity);
  switch (v) {
    case V_ALWAYS: return true;
    case V_NEVER: return false;
    case V_SCAN_INVERT: return scan;
    case V_NOT_RCM: return !rcm;
    case V_RCM: return rcm;
    case V_SDR: return sdr;
    case V_HDR: return hdr;
    case V_CA: return s.colorAdaptation;
    case V_CA_NOT_RCM: return s.colorAdaptation && !rcm;
    case V_NOT_PROCNEG: return !procNeg;
    case V_NOT_SCAN: return !scan;
    case V_ENLARGER: return !procNeg && !scan;
    case V_PREFLASH: return !procNeg && !scan;
    case V_PREFLASH_MY: return !procNeg && !scan && !apd;
    case V_FILTERS: return !scan && !apd;
    case V_PRINTER_POINTS: return !scan && apd;
    case V_SCANNER: return !rcm;
    case V_GLARE: return !rcm && !scan;
    case V_SYNTH: return !procNeg && s.grainModel == static_cast<int>(spektrafilm::GrainModel::GrainSynthesis);
    case V_SUBLAYER_COUNT: return !procNeg && !s.sublayers;
  }
  return true;
}

void place(ParamUi *ui, const Item &it, int row, int col, int w) {
  if (it.h < 0 || !ui->c->PosRowCol) return;
  ui->c->PosRowCol(it.h, static_cast<float>(it.page * kPageRows + row), static_cast<float>(col),
                   static_cast<float>(w), 1.0f);
}

void show(ParamUi *ui, const Item &it, bool on) {
  if (it.h < 0) return;
  if (ui->c->Show) {
    ui->c->Show(it.h, on);
  } else if (ui->c->Enable) {
    ui->c->Enable(it.h, on);
  }
}

void applyVisibility(ParamUi *ui) {
  const UiState s = readState(ui);
  // controls first, then section labels (shown when any of their controls is),
  // then each page's note (shown when the page has nothing to show)
  for (Item &it : ui->items) {
    if (it.kind != Kind::Section && it.kind != Kind::Note) it.visible = visibleIn(it.vis, s);
  }
  for (Item &it : ui->items) {
    if (it.kind != Kind::Section) continue;
    bool any = false;
    for (const Item &other : ui->items) {
      if (&other != &it && other.section == it.section && other.kind != Kind::Section && other.visible) any = true;
    }
    it.visible = any;
  }
  for (Item &it : ui->items) {
    if (it.kind != Kind::Note) continue;
    bool any = false;
    for (const Item &other : ui->items) {
      if (other.page == it.page && other.kind != Kind::Note && other.kind != Kind::Section && other.visible) any = true;
    }
    it.visible = !any;
  }
}

// Packs the visible controls of every page; hidden ones go to the page's spare row.
void relayout(ParamUi *ui) {
  int page = -1, row = 0, col = 0, indent = 0;
  for (const Item &it : ui->items) {
    if (it.page != page) {
      page = it.page;
      row = col = indent = 0;
    }
    if (!it.visible) {
      place(ui, it, kUsableRows, 0, 1);
      show(ui, it, false);
      continue;
    }
    if (it.kind == Kind::Section) {
      if (col > 0) {
        ++row;
        col = 0;
      }
      indent = it.w;
      if (it.h >= 0) place(ui, it, row, col, it.w);
      col += it.w;
      show(ui, it, true);
      continue;
    }
    if (col + it.w > kCols) {
      ++row;
      col = std::min(indent, kCols - it.w);
    }
    if (row >= kUsableRows && ui->log && ui->log->LogError) {
      ui->log->LogError("SpektraFilm: UI page '%s' has more than %d rows", ui->pageNames[static_cast<size_t>(page)].c_str(),
                        kUsableRows);
    }
    place(ui, it, row, col, it.w);
    col += it.w;
    show(ui, it, true);
  }
}

// ---- linked edits (instanceChanged) ------------------------------------------------

SyncSnapshot takeSnapshot(const ParamUi *ui) {
  SyncSnapshot s;
  s.hdrPreset = getI(ui, "hdrPreset", 0);
  s.hdr[0] = getI(ui, "hdrTransfer", 0);
  s.hdr[1] = getD(ui, "hdrReferenceWhiteNits", 203.0);
  s.hdr[2] = getD(ui, "hdrPeakNits", 1000.0);
  s.hdr[3] = getI(ui, "hdrToneMapping", 1);
  s.hdrExposureEv = getD(ui, "hdrExposureEv", 0.0);
  s.film = getI(ui, "film", spektrafilm::kSpektraDefaultFilmIndex);
  for (size_t i = 0; i < std::size(kDirGammas); ++i) s.dirGammas[i] = getD(ui, kDirGammas[i].name, kDirGammas[i].ofxDefault);
  s.printerLights[0] = getD(ui, "printerLightR", 0.0);
  s.printerLights[1] = getD(ui, "printerLightG", 0.0);
  s.printerLights[2] = getD(ui, "printerLightB", 0.0);
  s.gang = getB(ui, "printerLightsGang", false);
  s.group = getB(ui, "printerLightsGroup", false);
  s.valid = true;
  return s;
}

bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

// numerics are stored to 5 decimals by SCRATCH
constexpr double kStoreTol = 2.0e-5;

bool hdrMatchesPreset(const SyncSnapshot &s, int preset) {
  const HdrPresetValues v = hdrPresetValues(preset);
  return static_cast<int>(s.hdr[0]) == v.transfer && near(s.hdr[1], v.referenceWhiteNits, 1e-3) &&
    near(s.hdr[2], v.peakNits, 1e-3) && static_cast<int>(s.hdr[3]) == v.toneMapping;
}

bool gammasMatchStock(const SyncSnapshot &s) {
  double stock[std::size(kDirGammas)];
  if (!stockDirGammas(s.film, stock)) return true;
  for (size_t i = 0; i < std::size(kDirGammas); ++i) {
    if (!near(s.dirGammas[i], std::clamp(stock[i], 0.0, 1.0), kStoreTol)) return false;
  }
  return true;
}

bool applyDirStockCalibration(ParamUi *ui, bool resetMultipliers) {
  double stock[std::size(kDirGammas)];
  if (!stockDirGammas(getI(ui, "film", spektrafilm::kSpektraDefaultFilmIndex), stock)) return false;
  if (resetMultipliers) {
    setD(ui, "dirInhibitionSameLayer", 1.0);
    setD(ui, "dirInhibitionInterlayer", 1.0);
  }
  for (size_t i = 0; i < std::size(kDirGammas); ++i) setD(ui, kDirGammas[i].name, stock[i]);
  setB(ui, "dirUsesStockCalibration", true);
  return true;
}

void updateDirStatus(ParamUi *ui) {
  if (ui->dirStatusItem < 0 || !ui->c->SetName) return;
  const bool stock = getB(ui, "dirUsesStockCalibration", true);
  ui->c->SetName(ui->items[static_cast<size_t>(ui->dirStatusItem)].h, stock ? "Gammas: stock" : "Gammas: custom");
}

// Applies the OFX plugin's instanceChanged rules.
//  - Rules that are safe to re-run on any state (HDR preset -> values, HDR values ->
//    Custom, film -> stock DIR gammas, gammas -> custom) work by diffing the controls
//    against the last snapshot, so they also cover REST writes, undo and values that
//    arrive after ACTION_INIT, and they ignore the echo of their own writes.
//  - Rules that would corrupt a state being loaded (HDR exposure -> Custom, printer
//    point Gang / Group) only run for a user edit of that control (known `changed`).
void syncLinked(ParamUi *ui, SpaCtrlHandle changed) {
  if (ui->syncing) return;
  ui->syncing = true;
  const SyncSnapshot prev = ui->snap.valid ? ui->snap : takeSnapshot(ui);
  const SyncSnapshot cur = takeSnapshot(ui);
  auto found = ui->byHandle.find(changed);
  const std::string changedName =
    found == ui->byHandle.end() ? std::string() : ui->items[static_cast<size_t>(found->second)].name;

  // HDR preset: a preset writes its values; editing one of them makes it Custom
  if (cur.hdrPreset != prev.hdrPreset) {
    if (cur.hdrPreset != kHdrPresetCustom) {
      const HdrPresetValues v = hdrPresetValues(cur.hdrPreset);
      setI(ui, "hdrTransfer", v.transfer);
      setD(ui, "hdrReferenceWhiteNits", v.referenceWhiteNits);
      setD(ui, "hdrPeakNits", v.peakNits);
      setI(ui, "hdrToneMapping", v.toneMapping);
    }
  } else if (cur.hdrPreset != kHdrPresetCustom) {
    bool valuesEdited = false;
    for (int i = 0; i < 4; ++i) valuesEdited = valuesEdited || !near(cur.hdr[i], prev.hdr[i], 1e-9);
    // values equal to the preset are the echo of the preset's own writes
    const bool valueRule = valuesEdited && !hdrMatchesPreset(cur, cur.hdrPreset);
    const bool exposureRule = changedName == "hdrExposureEv";
    if (valueRule || exposureRule) setI(ui, "hdrPreset", kHdrPresetCustom);
  }

  // DIR coupler gammas follow the stock until edited by hand
  bool gammaEdited = false;
  for (size_t i = 0; i < std::size(kDirGammas); ++i) gammaEdited = gammaEdited || !near(cur.dirGammas[i], prev.dirGammas[i], 1e-9);
  const bool usesStock = getB(ui, "dirUsesStockCalibration", true);
  if (cur.film != prev.film && usesStock) {
    applyDirStockCalibration(ui, false);
  } else if (gammaEdited || cur.film != prev.film) {
    const bool stock = gammasMatchStock(cur);
    // custom once they differ from the stock; back to stock when they equal it again
    // (also heals the flag when a project's values arrive one control at a time)
    if (usesStock != stock) setB(ui, "dirUsesStockCalibration", stock);
  }

  // printer points: Gang = all equal, Group = move together (offsets kept)
  const char *names[3] = {"printerLightR", "printerLightG", "printerLightB"};
  int movedIndex = -1;
  for (int i = 0; i < 3; ++i) {
    if (changedName == names[i]) movedIndex = i;
  }
  const bool gangChanged = changedName == "printerLightsGang";
  const bool groupChanged = changedName == "printerLightsGroup";
  if (find(ui, "printerLightR") && find(ui, "printerLightsGang") && (movedIndex >= 0 || gangChanged || groupChanged)) {
    const double *current = cur.printerLights;
    bool gang = cur.gang, group = cur.group;
    if (gangChanged && gang && group) {
      setB(ui, "printerLightsGroup", false);
      group = false;
    } else if (groupChanged && group && gang) {
      setB(ui, "printerLightsGang", false);
      gang = false;
    }
    if (gang) {
      const double linked = movedIndex >= 0 ? current[movedIndex] : (current[0] + current[1] + current[2]) / 3.0;
      for (int i = 0; i < 3; ++i) {
        if (!near(current[i], linked, 1e-9)) setD(ui, names[i], linked);
      }
    } else if (group && movedIndex >= 0) {
      const double delta = current[movedIndex] - prev.printerLights[movedIndex];
      for (int i = 0; i < 3; ++i) {
        if (i == movedIndex || std::fabs(delta) <= 1e-9) continue;
        const double v = std::clamp(prev.printerLights[i] + delta, -24.0, 24.0);
        if (!near(current[i], v, 1e-9)) setD(ui, names[i], v);
      }
    }
  }

  ui->snap = takeSnapshot(ui);
  ui->syncing = false;
}

void refresh(ParamUi *ui, SpaCtrlHandle changed) {
  syncLinked(ui, changed);
  updateDirStatus(ui);
  applyVisibility(ui);
  relayout(ui);
}

} // namespace

// ---- API ---------------------------------------------------------------------------

ParamUi *CreateParamUi(SuiteCtrl *ctrl, SuiteLog *log) {
  if (!ctrl || !ctrl->Page || !ctrl->Label || !ctrl->Option || !ctrl->Boolean || !ctrl->Numeric) return nullptr;
  ParamUi *ui = new ParamUi();
  ui->c = ctrl;
  ui->log = log;
  buildControls(ui);
  ui->snap = takeSnapshot(ui);
  RefreshUiState(ui);
  return ui;
}

void DestroyParamUi(ParamUi *ui) {
  delete ui;
}

spektrafilm::RenderParams ReadParams(ParamUi *ui, double /*time: SCRATCH evaluates animation itself*/) {
  using namespace spektrafilm;
  constexpr ColorSpace kSdrOutputColorSpaces[] = {
    ColorSpace::Srgb, ColorSpace::DisplayP3, ColorSpace::ProPhotoRgb, ColorSpace::AdobeRgb1998, ColorSpace::DciP3,
    ColorSpace::P3D65Gamma22, ColorSpace::P3D65Gamma26, ColorSpace::Rec709Gamma22, ColorSpace::Rec709Gamma24,
  };
  constexpr ColorSpace kRcmInputColorSpaces[] = {
    ColorSpace::DavinciIntermediateWideGamut, ColorSpace::BmdFilmWideGamutGen5, ColorSpace::Aces2065_1,
    ColorSpace::AcesCg, ColorSpace::AcesCct, ColorSpace::AcesCc, ColorSpace::LinearRec2020, ColorSpace::LinearRec709,
    ColorSpace::LinearP3D65, ColorSpace::Rec709Gamma24, ColorSpace::Rec709Gamma22, ColorSpace::Srgb,
    ColorSpace::DisplayP3, ColorSpace::P3D65Gamma22, ColorSpace::P3D65Gamma26, ColorSpace::DciP3,
  };

  RenderParams p{};
  if (!ui) return p;

  switch (getI(ui, "process", 0)) {
    case 1: p.process = ProcessMode::ScanNegative; break;
    case 2: p.process = ProcessMode::ProcessNegative; break;
    default: p.process = ProcessMode::PrintSimulation; break;
  }
  switch (getI(ui, "rgbToRawMethod", 0)) {
    case 1: p.rgbToRawMethod = RgbToRawMethod::Hanatos2025; break;
    case 2: p.rgbToRawMethod = RgbToRawMethod::Mallett2019; break;
    default: p.rgbToRawMethod = RgbToRawMethod::Hanatos2026; break;
  }
  p.inputColorSpace = static_cast<ColorSpace>(getI(ui, "inputColorSpace", 0));
  switch (getI(ui, "outputRole", 0)) {
    case 1: p.outputRole = OutputRole::DisplayHdr; break;
    case 2: p.outputRole = OutputRole::Rcm; break;
    default: p.outputRole = OutputRole::DisplaySdr; break;
  }
  if (p.outputRole == OutputRole::Rcm) {
    const int i = std::clamp(getI(ui, "rcmInputColorSpace", 0), 0, static_cast<int>(std::size(kRcmInputColorSpaces)) - 1);
    p.inputColorSpace = kRcmInputColorSpaces[i];
    p.outputColorSpace = kRcmInputColorSpaces[i];
  } else {
    const int i = std::clamp(getI(ui, "sdrOutputColorSpace", 8), 0, static_cast<int>(std::size(kSdrOutputColorSpaces)) - 1);
    p.outputColorSpace = kSdrOutputColorSpaces[i];
  }
  p.scanNegativeInvert = getB(ui, "scanNegativeInvert", false);
  p.hdrPreset = static_cast<HdrPreset>(getI(ui, "hdrPreset", 0));
  p.hdrTransfer = static_cast<HdrTransfer>(getI(ui, "hdrTransfer", 0));
  p.hdrReferenceWhiteNits = getF(ui, "hdrReferenceWhiteNits", 203.0);
  p.hdrPeakNits = getF(ui, "hdrPeakNits", 1000.0);
  p.hdrExposureEv = getF(ui, "hdrExposureEv", 0.0);
  p.hdrToneMapping = static_cast<HdrToneMapping>(getI(ui, "hdrToneMapping", 1));
  p.colorAdaptation = getB(ui, "colorAdaptation", false);
  p.colorAdaptationInputCompression = getB(ui, "colorAdaptationInputCompression", true);
  p.colorAdaptationCurveSmoothing = getB(ui, "colorAdaptationCurveSmoothing", true);
  p.colorAdaptationOutputLightnessCompression = getB(ui, "colorAdaptationOutputLightnessCompression", true);
  p.colorAdaptationOutputChromaCompression = getB(ui, "colorAdaptationOutputChromaCompression", true);
  p.cameraUvFilterEnabled = getB(ui, "cameraUvFilterEnabled", false);
  p.cameraUvCutNm = getF(ui, "cameraUvCutNm", 410.0);
  p.cameraIrFilterEnabled = getB(ui, "cameraIrFilterEnabled", false);
  p.cameraIrCutNm = getF(ui, "cameraIrCutNm", 675.0);
  p.film = getI(ui, "film", kSpektraDefaultFilmIndex);
  p.paper = getI(ui, "paper", kSpektraDefaultPaperIndex);
  p.printTiming = kSpektraAcademyPrinterDensityEnabled ? static_cast<PrintTimingMode>(getI(ui, "printTiming", 0))
                                                       : PrintTimingMode::FilteredEnlarger;
  p.filmExposureEv = getF(ui, "filmExposureEv", 0.0);
  p.autoExposure = getB(ui, "autoExposure", false);
  p.autoExposureMethod = static_cast<AutoExposureMethod>(getI(ui, "autoExposureMethod", 0));
  p.printExposureEv = getF(ui, "printExposureEv", 0.0);
  p.filmPushPullMode = static_cast<PushPullMode>(getI(ui, "filmPushPullMode", 0));
  p.filmPushPullStops = getF(ui, "filmPushPullStops", 0.0);
  p.printPushPullStops = getF(ui, "printPushPullStops", 0.0);
  p.negativeBleachBypassAmount = getF(ui, "negativeBleachBypassAmount", 0.0);
  p.negativeLeucoCyanCoupling = getF(ui, "negativeLeucoCyanCoupling", 1.0);
  p.printBleachBypassAmount = getF(ui, "printBleachBypassAmount", 0.0);
  p.filmGamma = getF(ui, "filmGamma", 1.0);
  p.printGamma = getF(ui, "printGamma", 1.0);
  p.printShadowShape = getF(ui, "printShadowShape", 0.0);
  p.printHighlightShape = getF(ui, "printHighlightShape", 0.0);
  p.filterC = getF(ui, "filterC", 0.0);
  p.filterMShift = getF(ui, "filterMShift", 0.0);
  p.filterYShift = getF(ui, "filterYShift", 0.0);
  p.enlargerScale = getF(ui, "enlargerScale", 1.0);
  p.enlargerOffsetXPercent = getF(ui, "enlargerOffsetXPercent", 0.0);
  p.enlargerOffsetYPercent = getF(ui, "enlargerOffsetYPercent", 0.0);
  p.preflashExposure = getF(ui, "preflashExposure", 0.0);
  p.preflashMFilterShift = getF(ui, "preflashMFilterShift", 0.0);
  p.preflashYFilterShift = getF(ui, "preflashYFilterShift", 0.0);
  p.printerLightsR = getF(ui, "printerLightR", 0.0);
  p.printerLightsG = getF(ui, "printerLightG", 0.0);
  p.printerLightsB = getF(ui, "printerLightB", 0.0);
  p.printerLightsGang = getB(ui, "printerLightsGang", false);
  p.printerLightCalibration = getB(ui, "printerLightCalibration", true);
  p.dirCouplersAmount = getF(ui, "dirAmount", 0.0);
  p.dirCouplersDiffusionUm = getF(ui, "dirDiffusionUm", 20.0);
  p.dirCouplersDiffusionTailUm = getF(ui, "dirDiffusionTailUm", 200.0);
  p.dirCouplersDiffusionTailWeight = getF(ui, "dirDiffusionTailWeight", 0.06);
  p.dirCouplersInhibitionSameLayer = getF(ui, "dirInhibitionSameLayer", 1.0);
  p.dirCouplersInhibitionInterlayer = getF(ui, "dirInhibitionInterlayer", 1.0);
  p.dirCouplersGammaSameLayerR = getF(ui, "dirGammaSameLayerRgb_r", 0.336);
  p.dirCouplersGammaSameLayerG = getF(ui, "dirGammaSameLayerRgb_g", 0.319);
  p.dirCouplersGammaSameLayerB = getF(ui, "dirGammaSameLayerRgb_b", 0.273);
  p.dirCouplersGammaRToG = getF(ui, "dirGammaRToGb_g", 0.353);
  p.dirCouplersGammaRToB = getF(ui, "dirGammaRToGb_b", 0.302);
  p.dirCouplersGammaGToR = getF(ui, "dirGammaGToRb_r", 0.154);
  p.dirCouplersGammaGToB = getF(ui, "dirGammaGToRb_b", 0.353);
  p.dirCouplersGammaBToR = getF(ui, "dirGammaBToRg_r", 0.168);
  p.dirCouplersGammaBToG = getF(ui, "dirGammaBToRg_g", 0.226);
  p.grainEnabled = getB(ui, "grainEnabled", false);
  p.grainModel = static_cast<GrainModel>(getI(ui, "grainModel", 0));
  p.filmFormat = static_cast<FilmFormat>(getI(ui, "filmFormat", 4));
  p.grainAmount = getF(ui, "grainAmount", 1.0);
  p.grainSaturation = getF(ui, "grainSaturation", 1.0);
  p.grainSublayersEnabled = getB(ui, "grainSublayersEnabled", true);
  p.grainSubLayerCount = getI(ui, "grainSubLayerCount", 1);
  p.grainParticleAreaUm2 = getF(ui, "grainParticleAreaUm2", 0.1);
  p.grainParticleScaleR = getF(ui, "grainParticleScale_r", 1.2);
  p.grainParticleScaleG = getF(ui, "grainParticleScale_g", 1.0);
  p.grainParticleScaleB = getF(ui, "grainParticleScale_b", 2.5);
  p.grainParticleScaleLayer0 = getF(ui, "grainParticleScaleLayers_0", 6.0);
  p.grainParticleScaleLayer1 = getF(ui, "grainParticleScaleLayers_1", 1.0);
  p.grainParticleScaleLayer2 = getF(ui, "grainParticleScaleLayers_2", 0.4);
  p.grainDensityMinR = getF(ui, "grainDensityMin_r", 0.04);
  p.grainDensityMinG = getF(ui, "grainDensityMin_g", 0.05);
  p.grainDensityMinB = getF(ui, "grainDensityMin_b", 0.06);
  p.grainUniformityR = getF(ui, "grainUniformity_r", 0.99);
  p.grainUniformityG = getF(ui, "grainUniformity_g", 0.97);
  p.grainUniformityB = getF(ui, "grainUniformity_b", 0.98);
  p.grainFinalBlurUm = getF(ui, "grainFinalBlurUm", 7.17);
  p.grainBlurDyeCloudsUm = getF(ui, "grainBlurDyeCloudsUm", 1.0);
  p.grainMicroStructureScale = getF(ui, "grainMicroStructure_scale", 0.2);
  p.grainMicroStructureSigmaNm = getF(ui, "grainMicroStructure_sigmaNm", 30.0);
  p.grainSeed = static_cast<uint32_t>(getI(ui, "grainSeed", 1));
  p.grainAnimate = getB(ui, "grainAnimate", false);
  p.grainSynthesisSize = getF(ui, "grainSynthesisSize", 1.0);
  p.grainSynthesisAmount = getF(ui, "grainSynthesisAmount", 1.0);
  p.grainSynthesisSharpness = getF(ui, "grainSynthesisSharpness", 1.0);
  p.grainSynthesisQuality = getF(ui, "grainSynthesisQuality", 1.0);
  p.grainSynthesisSamples = getI(ui, "grainSynthesisSamples", 128);
  p.grainSynthesisMeanRadiusUm = getF(ui, "grainSynthesisMeanRadiusUm", 0.25);
  p.grainSynthesisRadiusStdDevRatio = getF(ui, "grainSynthesisRadiusStdDevRatio", 0.0);
  p.grainSynthesisObservationSigmaUm = getF(ui, "grainSynthesisObservationSigmaUm", 1.0);
  p.grainSynthesisCellSizeRatio = getF(ui, "grainSynthesisCellSizeRatio", 1.0);
  p.grainSynthesisMaxRadiusQuantile = getF(ui, "grainSynthesisMaxRadiusQuantile", 0.999);
  p.grainSynthesisCoverageEpsilon = getF(ui, "grainSynthesisCoverageEpsilon", 0.0001);
  p.grainSynthesisMaxGrainsPerCell = getI(ui, "grainSynthesisMaxGrainsPerCell", 32);
  p.grainSynthesisRadiusScaleR = getF(ui, "grainSynthesisRadiusScale_r", 1.2);
  p.grainSynthesisRadiusScaleG = getF(ui, "grainSynthesisRadiusScale_g", 1.0);
  p.grainSynthesisRadiusScaleB = getF(ui, "grainSynthesisRadiusScale_b", 2.5);
  p.grainSynthesisLayerScale0 = getF(ui, "grainSynthesisLayerScale_0", 6.0);
  p.grainSynthesisLayerScale1 = getF(ui, "grainSynthesisLayerScale_1", 1.0);
  p.grainSynthesisLayerScale2 = getF(ui, "grainSynthesisLayerScale_2", 0.4);
  p.grainSynthesisLayered = getB(ui, "grainSynthesisLayered", true);
  p.halationEnabled = getB(ui, "halationEnabled", false);
  p.scatterAmount = getF(ui, "scatterAmount", 1.0);
  p.scatterScale = getF(ui, "scatterScale", 1.0);
  p.halationAmount = getF(ui, "halationAmount", 1.0);
  p.halationScale = getF(ui, "halationScale", 1.0);
  p.halationStrengthR = getF(ui, "halationStrength_r", 0.05);
  p.halationStrengthG = getF(ui, "halationStrength_g", 0.015);
  p.halationStrengthB = getF(ui, "halationStrength_b", 0.0);
  p.halationBoostEv = getF(ui, "halationBoostEv", 0.0);
  p.halationBoostRange = getF(ui, "halationBoostRange", 0.3);
  p.halationProtectEv = getF(ui, "halationProtectEv", 4.0);
  p.cameraDiffusionEnabled = getB(ui, "cameraDiffusionEnabled", false);
  p.cameraDiffusionFamily = static_cast<DiffusionFilterFamily>(getI(ui, "cameraDiffusionFamily", 1));
  p.cameraDiffusionStrength = getF(ui, "cameraDiffusionStrength", 0.5);
  p.cameraDiffusionSpatialScale = getF(ui, "cameraDiffusionSpatialScale", 1.0);
  p.cameraDiffusionHaloWarmth = getF(ui, "cameraDiffusionHaloWarmth", 0.0);
  p.cameraDiffusionCoreIntensity = getF(ui, "cameraDiffusionCoreIntensity", 1.0);
  p.cameraDiffusionCoreSize = getF(ui, "cameraDiffusionCoreSize", 1.0);
  p.cameraDiffusionHaloIntensity = getF(ui, "cameraDiffusionHaloIntensity", 1.0);
  p.cameraDiffusionHaloSize = getF(ui, "cameraDiffusionHaloSize", 1.0);
  p.cameraDiffusionBloomIntensity = getF(ui, "cameraDiffusionBloomIntensity", 1.0);
  p.cameraDiffusionBloomSize = getF(ui, "cameraDiffusionBloomSize", 1.0);
  p.printDiffusionEnabled = getB(ui, "printDiffusionEnabled", false);
  p.printDiffusionFamily = static_cast<DiffusionFilterFamily>(getI(ui, "printDiffusionFamily", 1));
  p.printDiffusionStrength = getF(ui, "printDiffusionStrength", 0.5);
  p.printDiffusionSpatialScale = getF(ui, "printDiffusionSpatialScale", 1.0);
  p.printDiffusionHaloWarmth = getF(ui, "printDiffusionHaloWarmth", 0.0);
  p.printDiffusionCoreIntensity = getF(ui, "printDiffusionCoreIntensity", 1.0);
  p.printDiffusionCoreSize = getF(ui, "printDiffusionCoreSize", 1.0);
  p.printDiffusionHaloIntensity = getF(ui, "printDiffusionHaloIntensity", 1.0);
  p.printDiffusionHaloSize = getF(ui, "printDiffusionHaloSize", 1.0);
  p.printDiffusionBloomIntensity = getF(ui, "printDiffusionBloomIntensity", 1.0);
  p.printDiffusionBloomSize = getF(ui, "printDiffusionBloomSize", 1.0);
  p.scannerEnabled = getB(ui, "scannerEnabled", false);
  p.scannerWhiteCorrection = getB(ui, "scannerWhiteCorrection", false);
  p.scannerBlackCorrection = getB(ui, "scannerBlackCorrection", false);
  p.scannerWhiteLevel = getF(ui, "scannerWhiteLevel", 0.98);
  p.scannerBlackLevel = getF(ui, "scannerBlackLevel", 0.01);
  p.glarePercent = getF(ui, "glarePercent", 0.03);
  p.glareRoughness = getF(ui, "glareRoughness", 0.7);
  p.glareBlur = getF(ui, "glareBlur", 0.5);
  p.scannerMtf50LpMm = getF(ui, "scannerMtf50LpMm", 60.0);
  p.scannerUnsharpRadiusUm = getF(ui, "scannerUnsharpRadiusUm", 5.0);
  p.scannerUnsharpAmount = getF(ui, "scannerUnsharpAmount", 0.7);
  // the SPA always renders the full frame (no OFX gpuRenderTiling control)
  p.gpuRenderTiling = GpuRenderTilingMode::LegacyFullFrame;

  if (p.process == ProcessMode::ProcessNegative) {
    p.rgbToRawMethod = RgbToRawMethod::Hanatos2026;
    p.film = static_cast<int32_t>(kSpektraDefaultFilmIndex);
    p.filmFormat = FilmFormat::Standard35;
    p.cameraUvFilterEnabled = false;
    p.cameraIrFilterEnabled = false;
    p.filmExposureEv = 0.0f;
    p.autoExposure = false;
    p.filmPushPullMode = PushPullMode::Standard;
    p.filmPushPullStops = 0.0f;
    p.negativeBleachBypassAmount = 0.0f;
    p.negativeLeucoCyanCoupling = 1.0f;
    p.filmGamma = 1.0f;
    p.enlargerScale = 1.0f;
    p.enlargerOffsetXPercent = 0.0f;
    p.enlargerOffsetYPercent = 0.0f;
    p.dirCouplersAmount = 0.0f;
    p.grainEnabled = false;
    p.halationEnabled = false;
    p.cameraDiffusionEnabled = false;
  }
  return p;
}

bool OnControlChanged(ParamUi *ui, SpaCtrlHandle changed) {
  if (!ui) return false;
  auto found = ui->byHandle.find(changed);
  const Item *it = found == ui->byHandle.end() ? nullptr : &ui->items[static_cast<size_t>(found->second)];
  bool affects = it ? it->affectsImage : true;   // unknown handle: assume it matters

  if (it && it->kind == Kind::Action) {
    if (changed == ui->newSeed) {
      std::uniform_int_distribution<int> seeds(0, 1000000);
      setI(ui, "grainSeed", seeds(ui->rng));
    } else if (changed == ui->calibrate) {
      ui->syncing = true;
      applyDirStockCalibration(ui, true);
      ui->syncing = false;
    }
    ui->snap = takeSnapshot(ui);
    affects = true;
  }
  refresh(ui, changed);
  return affects;
}

void RefreshUiState(ParamUi *ui) {
  if (ui) refresh(ui, -1);
}

} // namespace spektraspa
