# Grain optimisation plan (analysis 2026-11-14, read-only review of SpektraGrain.comp + renderer)

Assumptions: UHD 3840x2160 = 8.29 Mpx, 35 mm film, enlarger 1 → film pixel = 35000/3840 = 9.11 µm (renderer :4917).
Layer buffer = 8.29M·9·4 B = 298 MB; vec4 buffer = 133 MB. Line numbers are as of the analysis and may drift.

## Current production path (renderer :6684-6695), local_size 32x8, global barrier after every dispatch
| # | op | depth | does | traffic |
|---|---|---|---|---|
| 1 | ProductionLayers (1) | 9 | thread per (pixel, component); reloads source vec4; `interpDensityLayer` binary search over exposureCount (9x per pixel); `filmCellSeed` hash; `gaussian` (2 hashes, log, sqrt, cos); normal-approx particle model (:372); writes `grainLayerA[pixel*9+c]` | 9x133 MB source; stride-36 B writes → ~2.7 GB + RMW |
| 2 | LayerBlurX (2) | 9 | dye-cloud blur σ=blurDyeCloudsUm·sqrt(odParticle)/px, radius ceil(3σ)≤64, per-pixel weight setup; A→B | ~2.7+2.7 GB (8x sector amplification) |
| 3 | LayerBlurY (3) | 9 | B→A | same |
| 4 | MicroSource (4) | 1 | microσpx = 0.0033 ≤ 0.05 → writes vec4(1) | 133 MB |
| 5–6 | MicroBlurX/Y | 1 | σ 0.022 ≤ 0.4 → plain copies | 2x266 MB |
| 7 | ResolveDensity (7) | 1 | sum 3 layers · micro − densityMin | ~700 MB |
| 8–9 | DensityBlurX/Y | 1 | σ=1.295 px, r=4, clamp | 266 MB each |
| 10 | ApplyControls (10) | 1 | amount/saturation vs unblurred base → grainFinal | 400 MB |

Dye-cloud σ at defaults ≈ 0.16–0.23 px (neighbour weight ~8e-5) → passes 2–3 are effectively no-ops at UHD (≈0.47 px at 8K, 0.12 at HD).
Grain synthesis: same structure but pass 1 = `grainSynthesisLayerFromDensity` (32–128 MC samples × ~4 cells, per cell `grainSynthesisDensityAtUm` = source load + binary search, Poisson product loop, per-grain hashes) — ALU heavy; resolve op 12, last op CopyDensity 13.
Preview = 1 pass, cheap. Python samples Poisson→Binomial exactly; the GPU production path already uses one clamped Gaussian with matching mean/variance — keep it (it IS the current look).

Estimated split of 33 ms: pass 1 5–8 ms, passes 2+3 12–18 ms, micro 0.8 ms, 7–10 1.8 ms.

## Plan (best gain/risk first)
0. **Component-planar layer layout (bit-exact, ~15–20 ms).** index `c*pixelCount + pixel` instead of `pixel*9+c`. Touch: sampleLayerA/B (:244-254), writes :1067, :1081, :1089, :1097, resolveGrainSynthesisDensity (:740-748), ResolveDensity (:1138-1150). Expect max diff 0.
1. **CPU-decided skips.** Micro: if !sublayers || microSigmaPx ≤ 0.05 || microScale ≤ 0 → skip ops 4–6, frameInt microActive=0, ResolveDensity (:1152) and op 12 (:751) use 1.0 (bump kCoreFrameIntCount :1318). Layer blur: replicate grainLayerBlurSigma (:802) on the CPU (staticFilm.curves->densityCurveLayerMaxima, same float formulas); skip ops 2–3 if for all 9 components σ ≤ 1e-4 or exp(−0.5/σ²) < 1e-3 (σ < 0.268) — std change ≤ 0.2%, mean 0, values ≤ 1e-5 OD. Do NOT skip at σ < 0.4 (≈8% std change).
2. **Fused generation op 14 kOpProductionFused (depth 1).** Thread/pixel: load source once; 3 binary searches (one per channel), lerp the 3 layers from the same lo/hi (exact); loop 9 components with IDENTICAL seeds (`filmCellSeed(filmUm, sqrt(particleArea), baseSeed ^ ch*0x85ebca6b ^ layer*0xc2b2ae35)`; non-sublayer branch uses subLayer*0x9e3779b9 (:776)); sum layers in order 0,1,2; multiply micro inline when active and micro blur σ ≤ 0.4 (seeds as :1108-1119); minus densityMin; write fp32 vec4 to grainDensityA, alpha = source.a (descriptor set 1). When layer blur radius R ≤ 2: 32x16 workgroup, shared-memory tile regenerated at clamped coords ((32+2R)x(16+2R)) per component (noise is a pure hash of film position → exact), blur X then Y in shared, accumulate. Fallback to step-0 chain when R > 2 or micro blur > 0.4. Skip allocating grainLayerA/B, grainMicroA/B (:5276-5281) on this path (~860 MB VRAM). Expect ≤ 1e-5 OD vs old path (float order only).
3. **Fused density blur X+Y + ApplyControls, op 15 (set 4).** Shared-memory separable tile, r ≤ 8 (32x8 output, ~30 KB), read grainDensityA with apron, clamp-to-edge; blur all 4 channels incl. alpha (ApplyControls outputs BLURRED alpha, :1176 — preserve); applyGrainControls(source.rgb, blurred.rgb) → auxA. Fallback to 8/9/10 when r > 8. Weights must match the recurrence path (grainBlurRecurrence default true, :2870). No pyramid needed (σ 1.3–2.2 px).
4. **Per-frame constants on the CPU.** frameFloats (raise kCoreFrameFloatCount :1317): per (layer, channel) particles, layerDensityMin/Max, cellSize = sqrt(particleArea), dye σ; normalised final-blur weights. Removes per-thread layerDensityMaxTotal, grainLayerBlurSigma, makeGaussianBlurInfo (:281). Same float formulas.
5. **Tidy.** Drop duplicate barrier at :6712; real grain radius instead of fixed kVulkanGrainSpatialRadiusPx=64 (:1188, :1233, :5116 — tiled only); check grain buffers are DEVICE_LOCAL (ensurePrivateScratchBuffer :3756-3762 permanently falls back to host-visible after one failed allocation — catastrophic if it happens).
6. **Grain synthesis.** Gets step 0 for free; dispatch depth 3 instead of 9 when !layered; precompute per-pixel layer densities once (9-component pre-pass or shared tile with apron = maxRadius + 3·obs σ px) so grainSynthesisDensityAtUm becomes a load (exact; likely 3–5x faster). Keep poissonSample (exact <8, Gaussian above).

Not recommended: fp16 grained density (~2e-3 OD at D≈3); fp16 fallback layers (fine but low value); cheaper RNG (hash already 2-multiply lowbias32; using Box-Muller's sin changes the stream — optional, last).

## Must stay exactly
baseSeed = grainSeed ^ frameSeed, frameSeed = floor(time·24 + 0.5) when animating (:5513); all hash constants; filmCellSeed in film-µm coords (outputPixelFilmUm incl. enlarger scale/offset); gaussian u1 clamp ≥ 1e-6; particleDevelopedDensity + clamp; layerFraction, densityMin split, interpDensityLayer incl. positive-film flip; gates (micro σ > 0.05 noise, blur > 0.4; final blur skip σ ≤ 0 with sublayers or ≤ 0.4 without); radius ceil(3σ) cap 64; clamp-to-edge; applyControls on the unblurred base; output alpha = blurred alpha.

Expected: production grain ~33 → ~1.5–2.5 ms at UHD.
