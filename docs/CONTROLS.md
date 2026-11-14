# SpektraFilm SPA controls

Port of the spektrafilm OFX plugin's parameters (`core/reference_ofx/SpektraFilmPlugin.cpp`,
dev flavour = full parameter set) to SCRATCH SPA controls. Code: `src/SpaParams.cpp`;
check: `tests/ParamsCheck.cpp` (target `SpektraParamsCheck`; `--dump` prints every page's
grid, `--markdown <file>` regenerates the tables below).

## Conventions

- **Control id** = `sf_` + the OFX parameter name. This is what the REST API shows and sets.
  OFX 2D / 3D / RGB parameters are split into one Numeric per component with a suffix:
  `_r/_g/_b` (RGB), `_0/_1/_2` (per layer), `_scale/_sigmaNm` (`grainMicroStructure`),
  `_g/_b`, `_r/_b`, `_r/_g` (the DIR cross gammas). Numerics are more precise than a SCRATCH
  Color control for values like 0.015, are stored to 5 decimals and animate per channel.
- **Option indices are the OFX indices** (projects store the index, REST uses the label), so
  the lists keep the OFX order. Film / paper lists come from the generated profiles at run time.
  No current label contains a comma; `optionLabel()` would turn `a, b` into `a / b`.
- **Animatable:** numerics are animatable like in OFX, except the ones the plugin writes
  itself (SCRATCH does not hold plugin writes to animated numerics): HDR reference white /
  peak nits, DIR inhibitions and gammas, printer points, and the integer controls (seed,
  sub layer count, samples, max grains). Options cannot animate in SPA; Booleans are created
  non-animated. The `time` argument of `ReadParams` is unused (SCRATCH evaluates the keys).
- **Ranges** are the OFX min/max. OFX parameters without a range (3D/2D grain parameters,
  halation strength) got a range here: see the tables. One deviation:
  `sf_grainSynthesisCoverageEpsilon` minimum is 1e-5 (OFX 1e-6), because SCRATCH stores
  numerics to 5 decimals.

## Pages and layout

13 pages, OFX group order: Color, Filtering, Film Plane, Film, Print, Couplers, Grain 1,
Grain 2, Grain Synth, Halation, Diffusion, Scanner, Info. (OFX "Grain" has 29 values after
splitting the 3D parameters, so it is split in two; "Manage" has nothing left, see below.)

Every control is placed with `PosRowCol` (6 columns, page k = rows 7k..7k+6). A page is a list
of sections: a short label in column 0, its controls to the right (wrapping under the label).
Controls the current mode does not use are hidden (`Show(false)`) and parked on the page's
spare row 6; the visible ones are packed again, so mode switches leave no holes. A page whose
controls are all hidden shows "Not used with the current Mode / Output Role". ParamsCheck
verifies the grid (no overlap, nothing past row 5) in all 108 combinations of Mode x Output
Role x Color Adaptation x Grain Model x Sublayers.

## Visibility (ported from `syncConditionalParamVisibility`)

| Hidden when | Controls |
|---|---|
| Mode is not Scan negative | Invert Negative Scan |
| Output Role = RCM | Input Color Space (camera list), Scanner page (all), Output Lightness / Chroma Compression |
| Output Role != RCM | Input Color Space (RCM list) |
| Output Role != SDR | Output Color Space |
| Output Role != HDR | HDR Exposure EV, HDR Preset / Transfer / Reference White / Peak Nits / Tone Mapping |
| Color Adaptation off | its four sub-switches |
| Mode = Process negative | Filtering, Film, Couplers, Grain 1/2, Grain Synth, Halation, camera Diffusion; Preflash Exposure |
| Mode = Scan negative | Print page (paper, timing, exposure, gamma, shape, filters, preflash), print Diffusion, Glare |
| Mode = Process or Scan negative | Film Plane (enlarger) |
| Grain Model != Grain Synthesis | Synthesis Size / Amount / Sharpness / Quality |
| Sublayers on | Sub Layer Count |
| Print Timing = Printer Density | C / M / Y filters, preflash M / Y (printer points shown instead) |
| always | `sf_dirUsesStockCalibration` (hidden state, as in OFX) |

The OFX "Grain Synth" group follows only Process negative (not the grain model); kept as is.

## Linked edits (ported from `instanceChanged`)

- **HDR Preset** (PQ 1000 / PQ 4000 / HLG 1000) writes transfer, reference white, peak nits and
  tone mapping. Changing one of those to a value that differs from the preset, or a user edit
  of HDR Exposure EV, switches the preset to Custom (OFX behaviour).
- **DIR stock calibration:** the gammas follow the stock's calibration (also on a film change)
  until one is edited; then they are custom (status label "Gammas: custom"). "Calibrate to
  Stock" writes the stock gammas again and resets both inhibitions to 1. The gamma defaults
  are the default stock's calibration (what OFX writes into a new instance). Unlike OFX, gammas
  edited back to exactly the stock values count as stock again (this heals the flag when a
  project's values arrive one control at a time).
- **Printer points** Gang (all equal) / Group (move together, mutually exclusive): ported, but
  only compiled in when `kSpektraAcademyPrinterDensityEnabled` is true. It is **false** in the
  current generated profiles, so the printer-point controls do not exist and Print Timing has
  one entry (same as the OFX build). This path is not exercised by ParamsCheck.
- **New Seed** (Action) draws a random seed. The OFX plugin randomises the seed of every new
  instance; here the default is 0 (a random value set at init could replace a stored seed).

The value-diff rules (HDR preset/values, film/gammas) run on every `OnControlChanged` and
`RefreshUiState`, so they also apply to REST writes / undo, and they ignore the echo of their
own writes. The rules that would corrupt a project being loaded (HDR exposure -> Custom,
printer-point Gang/Group) only run for a user edit of that control (`OnControlChanged` with
its handle).

## Left out of v1

| OFX parameter(s) | Why |
|---|---|
| `presetName`, `presetSelection`, `savePreset`, `loadPreset` | presets save/load (dynamic option list of preset files); use SCRATCH's own node presets |
| `copyParams`, `pasteParams` | clipboard copy/paste of parameters |
| `saveDefaults`, `resetDefaults` | user defaults file |
| `openUserManual` | opens the bundled manual |
| `lutSize`, `lutDestination`, `lutIdentifier`, `exportLut` | LUT export |
| `gpuRenderTiling` | the SPA always renders the full frame; `ReadParams` sets `LegacyFullFrame` |
| `sceneOutputColorSpace` | one option, always hidden in OFX and not read by `readParams` |
| Metal / macOS-only paths | not applicable (Windows / Vulkan) |
| `infoCreatedBy`, `infoBasedOn`, `infoVersion` | kept, as plain labels on the Info page (no ids) |

RenderParams fields the OFX `readParams` sets that no SPA control drives in this build:
`gpuRenderTiling` (fixed full-frame), and `printTiming`, `printerLightsR/G/B`,
`printerLightsGang`, `printerLightCalibration` (printer density compiled out: fixed to the same
values the OFX build uses). `renderOutput` and `halationFirstSigmaUm*` are not set by either.

## Controls

### 1. Color

| Control id | Label | Type | Range / options | Default | Anim | RenderParams |
|---|---|---|---|---|---|---|
| `sf_process` | Mode | Option | 0 Print simulation; 1 Scan negative; 2 Process negative | 0 Print simulation |  | process |
| `sf_scanNegativeInvert` | Invert Negative Scan | Boolean |  | off |  | scanNegativeInvert |
| `sf_inputColorSpace` | Input Color Space | Option | 26 entries (OFX list order) | 0 ARRI LogC4 |  | inputColorSpace |
| `sf_rcmInputColorSpace` | Input Color Space | Option | 16 entries (OFX list order) | 0 DaVinci Intermediate WideGamut |  | inputColorSpace, outputColorSpace |
| `sf_outputRole` | Output Role | Option | 0 Display Out SDR; 1 Display Out HDR; 2 RCM/ACES (Beta) | 0 Display Out SDR |  | outputRole |
| `sf_sdrOutputColorSpace` | Output Color Space | Option | 0 sRGB; 1 Display P3; 2 ProPhoto RGB; 3 Adobe RGB (1998); 4 DCI-P3; 5 P3-D65 Gamma 2.2; 6 P3-D65 Gamma 2.6; 7 Rec.709 Gamma 2.2; 8 Rec.709 Gamma 2.4 | 8 Rec.709 Gamma 2.4 |  | outputColorSpace |
| `sf_hdrExposureEv` | HDR Exposure EV | Numeric | -8 .. 8 (step 0.01) | 0 | yes | hdrExposureEv |
| `sf_hdrPreset` | HDR Preset | Option | 0 PQ 1000; 1 PQ 4000; 2 HLG 1000; 3 Custom | 0 PQ 1000 |  | hdrPreset |
| `sf_hdrTransfer` | HDR Transfer | Option | 0 Rec.2100 ST2084 (PQ); 1 Rec.2100 HLG | 0 Rec.2100 ST2084 (PQ) |  | hdrTransfer |
| `sf_hdrReferenceWhiteNits` | Reference White Nits | Numeric | 48 .. 1000 (step 1) | 203 |  | hdrReferenceWhiteNits |
| `sf_hdrPeakNits` | Peak Nits | Numeric | 100 .. 10000 (step 10) | 1000 |  | hdrPeakNits |
| `sf_hdrToneMapping` | HDR Tone Mapping | Option | 0 Soft Rolloff; 1 Hard Clip | 1 Hard Clip |  | hdrToneMapping |
| `sf_colorAdaptation` | Color Adaptation | Boolean |  | off |  | colorAdaptation |
| `sf_colorAdaptationInputCompression` | Input Compression | Boolean |  | on |  | colorAdaptationInputCompression |
| `sf_colorAdaptationCurveSmoothing` | Curve Smoothing | Boolean |  | on |  | colorAdaptationCurveSmoothing |
| `sf_colorAdaptationOutputLightnessCompression` | Output Lightness Compression | Boolean |  | on |  | colorAdaptationOutputLightnessCompression |
| `sf_colorAdaptationOutputChromaCompression` | Output Chroma Compression | Boolean |  | on |  | colorAdaptationOutputChromaCompression |

### 2. Filtering

| Control id | Label | Type | Range / options | Default | Anim | RenderParams |
|---|---|---|---|---|---|---|
| `sf_cameraUvFilterEnabled` | Filter UV | Boolean |  | off |  | cameraUvFilterEnabled |
| `sf_cameraUvCutNm` | UV Cut nm | Numeric | 380 .. 450 (step 1) | 410 | yes | cameraUvCutNm |
| `sf_cameraIrFilterEnabled` | Filter IR | Boolean |  | off |  | cameraIrFilterEnabled |
| `sf_cameraIrCutNm` | IR Cut nm | Numeric | 600 .. 780 (step 1) | 675 | yes | cameraIrCutNm |

### 3. Film Plane

| Control id | Label | Type | Range / options | Default | Anim | RenderParams |
|---|---|---|---|---|---|---|
| `sf_enlargerScale` | Scale | Numeric | 1 .. 32 (step 0.01) | 1 | yes | enlargerScale |
| `sf_enlargerOffsetXPercent` | Offset X % | Numeric | -100 .. 100 (step 0.1) | 0 | yes | enlargerOffsetXPercent |
| `sf_enlargerOffsetYPercent` | Offset Y % | Numeric | -100 .. 100 (step 0.1) | 0 | yes | enlargerOffsetYPercent |

### 4. Film

| Control id | Label | Type | Range / options | Default | Anim | RenderParams |
|---|---|---|---|---|---|---|
| `sf_film` | Stock | Option | 20 entries (OFX list order) | 2 Kodak Portra 400 |  | film |
| `sf_filmFormat` | Film Format | Option | 0 8mm; 1 Super 8; 2 16mm; 3 Super 16; 4 35mm; 5 Super 35; 6 65mm; 7 70mm / IMAX | 4 35mm |  | filmFormat |
| `sf_rgbToRawMethod` | RGB to Raw | Option | 0 Hanatos 2026; 1 Hanatos 2025; 2 Mallett 2019 | 0 Hanatos 2026 |  | rgbToRawMethod |
| `sf_filmExposureEv` | Exposure EV | Numeric | -8 .. 8 (step 0.01) | 0 | yes | filmExposureEv |
| `sf_autoExposure` | Auto Exposure | Boolean |  | off |  | autoExposure |
| `sf_autoExposureMethod` | Auto Exposure Meter | Option | 0 Center weighted; 1 Median | 0 Center weighted |  | autoExposureMethod |
| `sf_filmPushPullMode` | Push / Pull Mode | Option | 0 Standard; 1 Experimental | 0 Standard |  | filmPushPullMode |
| `sf_filmPushPullStops` | Film Push / Pull Stops | Numeric | -2 .. 2 (step 0.01) | 0 | yes | filmPushPullStops |
| `sf_negativeBleachBypassAmount` | Negative Bleach Bypass | Numeric | 0 .. 1 (step 0.01) | 0 | yes | negativeBleachBypassAmount |
| `sf_negativeLeucoCyanCoupling` | Leuco-Cyan Coupling | Numeric | 0 .. 2 (step 0.01) | 1 | yes | negativeLeucoCyanCoupling |
| `sf_filmGamma` | Gamma | Numeric | 0.1 .. 2 (step 0.01) | 1 | yes | filmGamma |

### 5. Print

| Control id | Label | Type | Range / options | Default | Anim | RenderParams |
|---|---|---|---|---|---|---|
| `sf_paper` | Paper | Option | 0 Kodak Professional Endura Premier; 1 Kodak Professional Ultra Endura; 2 Kodak Ektacolor Edge; 3 Kodak Professional Supra Endura; 4 Kodak Professional Portra Endura; 5 Fujifilm Crystal Archive Type II; 6 Kodak Vision 2383; 7 Kodak Vision Premier 2393 | 4 Kodak Professional Portra Endura |  | paper |
| `sf_printTiming` | Print Timing | Option | 0 Filtered Enlarger | 0 Filtered Enlarger |  |  |
| `sf_printExposureEv` | Exposure EV | Numeric | -5 .. 5 (step 0.01) | 0 | yes | printExposureEv |
| `sf_printGamma` | Gamma | Numeric | 0.1 .. 2 (step 0.01) | 1 | yes | printGamma |
| `sf_printPushPullStops` | Print Push / Pull Stops | Numeric | -2 .. 2 (step 0.01) | 0 | yes | printPushPullStops |
| `sf_printBleachBypassAmount` | Print Bleach Bypass | Numeric | 0 .. 1 (step 0.01) | 0 | yes | printBleachBypassAmount |
| `sf_printShadowShape` | Shadow Shape | Numeric | -1 .. 1 (step 0.01) | 0 | yes | printShadowShape |
| `sf_printHighlightShape` | Highlight Shape | Numeric | -1 .. 1 (step 0.01) | 0 | yes | printHighlightShape |
| `sf_filterC` | C Filter | Numeric | 0 .. 120 (step 0.1) | 0 | yes | filterC |
| `sf_filterMShift` | M Filter Shift | Numeric | -60 .. 60 (step 0.1) | 0 | yes | filterMShift |
| `sf_filterYShift` | Y Filter Shift | Numeric | -60 .. 60 (step 0.1) | 0 | yes | filterYShift |
| `sf_preflashExposure` | Preflash Exposure | Numeric | 0 .. 1 (step 0.001) | 0 | yes | preflashExposure |
| `sf_preflashMFilterShift` | Preflash M Filter Shift | Numeric | -60 .. 60 (step 0.1) | 0 | yes | preflashMFilterShift |
| `sf_preflashYFilterShift` | Preflash Y Filter Shift | Numeric | -60 .. 60 (step 0.1) | 0 | yes | preflashYFilterShift |

### 6. Couplers

| Control id | Label | Type | Range / options | Default | Anim | RenderParams |
|---|---|---|---|---|---|---|
| `sf_dirAmount` | Amount | Numeric | 0 .. 2 (step 0.01) | 0 | yes | dirCouplersAmount |
| `sf_dirDiffusionUm` | Diffusion um | Numeric | 0 .. 100 (step 0.1) | 20 | yes | dirCouplersDiffusionUm |
| `sf_dirDiffusionTailUm` | Tail um | Numeric | 0 .. 1000 (step 1) | 200 | yes | dirCouplersDiffusionTailUm |
| `sf_dirDiffusionTailWeight` | Tail Weight | Numeric | 0 .. 1 (step 0.001) | 0.06 | yes | dirCouplersDiffusionTailWeight |
| `sf_dirInhibitionSameLayer` | Same-Layer Inhibition | Numeric | 0 .. 2 (step 0.01) | 1 |  | dirCouplersInhibitionSameLayer |
| `sf_dirInhibitionInterlayer` | Interlayer Inhibition | Numeric | 0 .. 2 (step 0.01) | 1 |  | dirCouplersInhibitionInterlayer |
| `sf_dirCalibrateToStock` | Calibrate to Stock | Action |  |  |  |  |
| `sf_dirGammaSameLayerRgb_r` | Same-Layer Gamma R | Numeric | 0 .. 1 (step 0.001) | 0.336 |  | dirCouplersGammaSameLayerR |
| `sf_dirGammaSameLayerRgb_g` | Same-Layer Gamma G | Numeric | 0 .. 1 (step 0.001) | 0.319 |  | dirCouplersGammaSameLayerG |
| `sf_dirGammaSameLayerRgb_b` | Same-Layer Gamma B | Numeric | 0 .. 1 (step 0.001) | 0.273 |  | dirCouplersGammaSameLayerB |
| `sf_dirGammaRToGb_g` | R -> G Gamma | Numeric | 0 .. 1 (step 0.001) | 0.353 |  | dirCouplersGammaRToG |
| `sf_dirGammaRToGb_b` | R -> B Gamma | Numeric | 0 .. 1 (step 0.001) | 0.302 |  | dirCouplersGammaRToB |
| `sf_dirGammaGToRb_r` | G -> R Gamma | Numeric | 0 .. 1 (step 0.001) | 0.154 |  | dirCouplersGammaGToR |
| `sf_dirGammaGToRb_b` | G -> B Gamma | Numeric | 0 .. 1 (step 0.001) | 0.353 |  | dirCouplersGammaGToB |
| `sf_dirGammaBToRg_r` | B -> R Gamma | Numeric | 0 .. 1 (step 0.001) | 0.168 |  | dirCouplersGammaBToR |
| `sf_dirGammaBToRg_g` | B -> G Gamma | Numeric | 0 .. 1 (step 0.001) | 0.226 |  | dirCouplersGammaBToG |
| `sf_dirUsesStockCalibration` | Uses Stock Calibration | Boolean |  | on |  |  |

### 7. Grain 1

| Control id | Label | Type | Range / options | Default | Anim | RenderParams |
|---|---|---|---|---|---|---|
| `sf_grainEnabled` | Enabled | Boolean |  | off |  | grainEnabled |
| `sf_grainModel` | Model | Option | 0 Preview; 1 Production; 2 Grain Synthesis | 0 Preview |  | grainModel |
| `sf_grainAmount` | Amount | Numeric | 0 .. 2 (step 0.01) | 1 | yes | grainAmount |
| `sf_grainSaturation` | Saturation | Numeric | 0 .. 1 (step 0.01) | 1 | yes | grainSaturation |
| `sf_grainAnimate` | Animate | Boolean |  | on |  | grainAnimate |
| `sf_grainParticleAreaUm2` | Particle Area um2 | Numeric | 0.01 .. 5 (step 0.01) | 0.1 | yes | grainParticleAreaUm2 |
| `sf_grainSublayersEnabled` | Sublayers | Boolean |  | on |  | grainSublayersEnabled |
| `sf_grainSubLayerCount` | Sub Layer Count | Numeric (int) | 1 .. 8 (step 1) | 1 |  | grainSubLayerCount |
| `sf_grainSeed` | Seed | Numeric (int) | 0 .. 1000000 (step 1) | 0 |  | grainSeed |
| `sf_grainNewSeed` | New Seed | Action |  |  |  |  |
| `sf_grainSynthesisSize` | Synthesis Size | Numeric | 0.25 .. 4 (step 0.01) | 1 | yes | grainSynthesisSize |
| `sf_grainSynthesisAmount` | Synthesis Amount | Numeric | 0 .. 3 (step 0.01) | 1 | yes | grainSynthesisAmount |
| `sf_grainSynthesisSharpness` | Synthesis Sharpness | Numeric | 0.25 .. 4 (step 0.01) | 1 | yes | grainSynthesisSharpness |
| `sf_grainSynthesisQuality` | Synthesis Quality | Numeric | 0.25 .. 4 (step 0.01) | 1 | yes | grainSynthesisQuality |
| `sf_grainFinalBlurUm` | Final Grain Blur | Numeric | 0 .. 25 (step 0.01) | 7.17 | yes | grainFinalBlurUm |
| `sf_grainBlurDyeCloudsUm` | Dye Cloud Blur um | Numeric | 0 .. 10 (step 0.01) | 1 | yes | grainBlurDyeCloudsUm |
| `sf_grainMicroStructure_scale` | Micro Structure Scale | Numeric | 0 .. 10 (step 0.01) | 0.2 | yes | grainMicroStructureScale |
| `sf_grainMicroStructure_sigmaNm` | Micro Structure Sigma nm | Numeric | 0 .. 500 (step 0.1) | 30 | yes | grainMicroStructureSigmaNm |

### 8. Grain 2

| Control id | Label | Type | Range / options | Default | Anim | RenderParams |
|---|---|---|---|---|---|---|
| `sf_grainParticleScale_r` | Particle Scale R | Numeric | 0.01 .. 10 (step 0.01) | 1.2 | yes | grainParticleScaleR |
| `sf_grainParticleScale_g` | Particle Scale G | Numeric | 0.01 .. 10 (step 0.01) | 1 | yes | grainParticleScaleG |
| `sf_grainParticleScale_b` | Particle Scale B | Numeric | 0.01 .. 10 (step 0.01) | 2.5 | yes | grainParticleScaleB |
| `sf_grainParticleScaleLayers_0` | Layer Scale 1 | Numeric | 0.01 .. 20 (step 0.01) | 6 | yes | grainParticleScaleLayer0 |
| `sf_grainParticleScaleLayers_1` | Layer Scale 2 | Numeric | 0.01 .. 20 (step 0.01) | 1 | yes | grainParticleScaleLayer1 |
| `sf_grainParticleScaleLayers_2` | Layer Scale 3 | Numeric | 0.01 .. 20 (step 0.01) | 0.4 | yes | grainParticleScaleLayer2 |
| `sf_grainDensityMin_r` | Density Min R | Numeric | 0 .. 1 (step 0.001) | 0.04 | yes | grainDensityMinR |
| `sf_grainDensityMin_g` | Density Min G | Numeric | 0 .. 1 (step 0.001) | 0.05 | yes | grainDensityMinG |
| `sf_grainDensityMin_b` | Density Min B | Numeric | 0 .. 1 (step 0.001) | 0.06 | yes | grainDensityMinB |
| `sf_grainUniformity_r` | Uniformity R | Numeric | 0 .. 1 (step 0.001) | 0.99 | yes | grainUniformityR |
| `sf_grainUniformity_g` | Uniformity G | Numeric | 0 .. 1 (step 0.001) | 0.97 | yes | grainUniformityG |
| `sf_grainUniformity_b` | Uniformity B | Numeric | 0 .. 1 (step 0.001) | 0.98 | yes | grainUniformityB |

### 9. Grain Synth

| Control id | Label | Type | Range / options | Default | Anim | RenderParams |
|---|---|---|---|---|---|---|
| `sf_grainSynthesisSamples` | Samples | Numeric (int) | 1 .. 2048 (step 1) | 128 |  | grainSynthesisSamples |
| `sf_grainSynthesisMaxGrainsPerCell` | Max Grains Per Cell | Numeric (int) | 1 .. 128 (step 1) | 32 |  | grainSynthesisMaxGrainsPerCell |
| `sf_grainSynthesisCellSizeRatio` | Cell Size Ratio | Numeric | 0.25 .. 2 (step 0.01) | 1 | yes | grainSynthesisCellSizeRatio |
| `sf_grainSynthesisCoverageEpsilon` | Coverage Epsilon | Numeric | 0.00001 .. 0.01 (step 0.00001) | 0.0001 | yes | grainSynthesisCoverageEpsilon |
| `sf_grainSynthesisLayered` | Layered | Boolean |  | on |  | grainSynthesisLayered |
| `sf_grainSynthesisMeanRadiusUm` | Mean Radius um | Numeric | 0.05 .. 10 (step 0.01) | 0.25 | yes | grainSynthesisMeanRadiusUm |
| `sf_grainSynthesisRadiusStdDevRatio` | Radius StdDev Ratio | Numeric | 0 .. 1 (step 0.01) | 0 | yes | grainSynthesisRadiusStdDevRatio |
| `sf_grainSynthesisMaxRadiusQuantile` | Max Radius Quantile | Numeric | 0.95 .. 0.9999 (step 0.0001) | 0.999 | yes | grainSynthesisMaxRadiusQuantile |
| `sf_grainSynthesisObservationSigmaUm` | Observation Aperture Sigma um | Numeric | 0 .. 20 (step 0.01) | 1 | yes | grainSynthesisObservationSigmaUm |
| `sf_grainSynthesisRadiusScale_r` | Radius Scale R | Numeric | 0.01 .. 10 (step 0.01) | 1.2 | yes | grainSynthesisRadiusScaleR |
| `sf_grainSynthesisRadiusScale_g` | Radius Scale G | Numeric | 0.01 .. 10 (step 0.01) | 1 | yes | grainSynthesisRadiusScaleG |
| `sf_grainSynthesisRadiusScale_b` | Radius Scale B | Numeric | 0.01 .. 10 (step 0.01) | 2.5 | yes | grainSynthesisRadiusScaleB |
| `sf_grainSynthesisLayerScale_0` | Layer Scale 1 | Numeric | 0.01 .. 20 (step 0.01) | 6 | yes | grainSynthesisLayerScale0 |
| `sf_grainSynthesisLayerScale_1` | Layer Scale 2 | Numeric | 0.01 .. 20 (step 0.01) | 1 | yes | grainSynthesisLayerScale1 |
| `sf_grainSynthesisLayerScale_2` | Layer Scale 3 | Numeric | 0.01 .. 20 (step 0.01) | 0.4 | yes | grainSynthesisLayerScale2 |

### 10. Halation

| Control id | Label | Type | Range / options | Default | Anim | RenderParams |
|---|---|---|---|---|---|---|
| `sf_halationEnabled` | Enabled | Boolean |  | off |  | halationEnabled |
| `sf_halationAmount` | Amount | Numeric | 0 .. 4 (step 0.01) | 1 | yes | halationAmount |
| `sf_halationScale` | Scale | Numeric | 0 .. 4 (step 0.01) | 1 | yes | halationScale |
| `sf_halationStrength_r` | Strength R | Numeric | 0 .. 1 (step 0.001) | 0.05 | yes | halationStrengthR |
| `sf_halationStrength_g` | Strength G | Numeric | 0 .. 1 (step 0.001) | 0.015 | yes | halationStrengthG |
| `sf_halationStrength_b` | Strength B | Numeric | 0 .. 1 (step 0.001) | 0 | yes | halationStrengthB |
| `sf_halationBoostEv` | Boost EV | Numeric | 0 .. 20 (step 0.01) | 0 | yes | halationBoostEv |
| `sf_halationBoostRange` | Boost Range | Numeric | 0 .. 1 (step 0.01) | 0.3 | yes | halationBoostRange |
| `sf_halationProtectEv` | Protect EV | Numeric | 0 .. 10 (step 0.01) | 4 | yes | halationProtectEv |
| `sf_scatterAmount` | Scatter Amount | Numeric | 0 .. 2 (step 0.01) | 1 | yes | scatterAmount |
| `sf_scatterScale` | Scatter Scale | Numeric | 0 .. 4 (step 0.01) | 1 | yes | scatterScale |

### 11. Diffusion

| Control id | Label | Type | Range / options | Default | Anim | RenderParams |
|---|---|---|---|---|---|---|
| `sf_cameraDiffusionEnabled` | Camera Enabled | Boolean |  | off |  | cameraDiffusionEnabled |
| `sf_cameraDiffusionFamily` | Camera Family | Option | 0 Glimmerglass; 1 Black Pro-Mist; 2 Pro-Mist; 3 CineBloom | 1 Black Pro-Mist |  | cameraDiffusionFamily |
| `sf_cameraDiffusionStrength` | Camera Strength | Numeric | 0 .. 2 (step 0.01) | 0.5 | yes | cameraDiffusionStrength |
| `sf_cameraDiffusionSpatialScale` | Camera Spatial Scale | Numeric | 0 .. 4 (step 0.01) | 1 | yes | cameraDiffusionSpatialScale |
| `sf_cameraDiffusionHaloWarmth` | Camera Halo Warmth | Numeric | -1.5 .. 1.5 (step 0.01) | 0 | yes | cameraDiffusionHaloWarmth |
| `sf_cameraDiffusionCoreIntensity` | Camera Core Intensity | Numeric | 0 .. 4 (step 0.01) | 1 | yes | cameraDiffusionCoreIntensity |
| `sf_cameraDiffusionCoreSize` | Camera Core Size | Numeric | 0.1 .. 4 (step 0.01) | 1 | yes | cameraDiffusionCoreSize |
| `sf_cameraDiffusionHaloIntensity` | Camera Halo Intensity | Numeric | 0 .. 4 (step 0.01) | 1 | yes | cameraDiffusionHaloIntensity |
| `sf_cameraDiffusionHaloSize` | Camera Halo Size | Numeric | 0.1 .. 4 (step 0.01) | 1 | yes | cameraDiffusionHaloSize |
| `sf_cameraDiffusionBloomIntensity` | Camera Bloom Intensity | Numeric | 0 .. 4 (step 0.01) | 1 | yes | cameraDiffusionBloomIntensity |
| `sf_cameraDiffusionBloomSize` | Camera Bloom Size | Numeric | 0.1 .. 4 (step 0.01) | 1 | yes | cameraDiffusionBloomSize |
| `sf_printDiffusionEnabled` | Print Enabled | Boolean |  | off |  | printDiffusionEnabled |
| `sf_printDiffusionFamily` | Print Family | Option | 0 Glimmerglass; 1 Black Pro-Mist; 2 Pro-Mist; 3 CineBloom | 1 Black Pro-Mist |  | printDiffusionFamily |
| `sf_printDiffusionStrength` | Print Strength | Numeric | 0 .. 2 (step 0.01) | 0.5 | yes | printDiffusionStrength |
| `sf_printDiffusionSpatialScale` | Print Spatial Scale | Numeric | 0 .. 4 (step 0.01) | 1 | yes | printDiffusionSpatialScale |
| `sf_printDiffusionHaloWarmth` | Print Halo Warmth | Numeric | -1.5 .. 1.5 (step 0.01) | 0 | yes | printDiffusionHaloWarmth |
| `sf_printDiffusionCoreIntensity` | Print Core Intensity | Numeric | 0 .. 4 (step 0.01) | 1 | yes | printDiffusionCoreIntensity |
| `sf_printDiffusionCoreSize` | Print Core Size | Numeric | 0.1 .. 4 (step 0.01) | 1 | yes | printDiffusionCoreSize |
| `sf_printDiffusionHaloIntensity` | Print Halo Intensity | Numeric | 0 .. 4 (step 0.01) | 1 | yes | printDiffusionHaloIntensity |
| `sf_printDiffusionHaloSize` | Print Halo Size | Numeric | 0.1 .. 4 (step 0.01) | 1 | yes | printDiffusionHaloSize |
| `sf_printDiffusionBloomIntensity` | Print Bloom Intensity | Numeric | 0 .. 4 (step 0.01) | 1 | yes | printDiffusionBloomIntensity |
| `sf_printDiffusionBloomSize` | Print Bloom Size | Numeric | 0.1 .. 4 (step 0.01) | 1 | yes | printDiffusionBloomSize |

### 12. Scanner

| Control id | Label | Type | Range / options | Default | Anim | RenderParams |
|---|---|---|---|---|---|---|
| `sf_scannerEnabled` | Enabled | Boolean |  | off |  | scannerEnabled |
| `sf_scannerMtf50LpMm` | MTF50 lp/mm | Numeric | 0 .. 300 (step 0.1) | 60 | yes | scannerMtf50LpMm |
| `sf_scannerUnsharpRadiusUm` | Unsharp Radius um | Numeric | 0 .. 100 (step 0.1) | 5 | yes | scannerUnsharpRadiusUm |
| `sf_scannerUnsharpAmount` | Unsharp Amount | Numeric | 0 .. 4 (step 0.01) | 0.7 | yes | scannerUnsharpAmount |
| `sf_scannerWhiteCorrection` | White Correction | Boolean |  | off |  | scannerWhiteCorrection |
| `sf_scannerWhiteLevel` | White Level | Numeric | 0 .. 1 (step 0.001) | 0.98 | yes | scannerWhiteLevel |
| `sf_scannerBlackCorrection` | Black Correction | Boolean |  | off |  | scannerBlackCorrection |
| `sf_scannerBlackLevel` | Black Level | Numeric | 0 .. 1 (step 0.001) | 0.01 | yes | scannerBlackLevel |
| `sf_glarePercent` | Glare Percent | Numeric | 0 .. 0.2 (step 0.001) | 0.03 | yes | glarePercent |
| `sf_glareRoughness` | Glare Roughness | Numeric | 0 .. 4 (step 0.01) | 0.7 | yes | glareRoughness |
| `sf_glareBlur` | Glare Blur | Numeric | 0 .. 32 (step 0.01) | 0.5 | yes | glareBlur |

### 13. Info

Read-only labels (no ids): "spektrafilm 0.2.1 (SCRATCH SPA port)", "Created by: Aedan Diez",
"Based on work by: Andrea Volpato & Johannes Hanika".
