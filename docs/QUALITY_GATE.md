# Quality gate: optimised renderer vs the original

Every GPU optimisation must keep the look. The gate renders a fixed set of cases with the
current renderer (`core/`) and compares them with golden references rendered by the ORIGINAL
renderer, frozen in `core_baseline/`. One run gives quality (PASS/FAIL per case) and speed
(GPU ms per case, current vs baseline).

## Run it

```bat
cmake --build build --config Release --target SpektraQualityGate && build\Release\SpektraQualityGate.exe
```

Exit code 0 = every check passed, 1 = at least one FAIL or a missing reference. About 4 minutes
on the RTX 5080 Laptop, most of it grain synthesis (3.5 s per HD frame in the baseline).

Useful options:

| Option | What |
|---|---|
| `--cases halation,grain_` | only runs whose id contains one of the substrings (ids: `--list`) |
| `--no-bridge` | skip the GL bridge (device) path |
| `--no-timing` | skip the timing renders |
| `--timing-runs N` | timing renders per case (default 5; 3 when a render takes > 1 s) |
| `--save-dir DIR` | also write the current outputs (`<id>.<path>.rgba32f`) for inspection |

One-time setup on a new machine or build folder (inputs and references are not in git):

```bat
python -I tools\make_test_inputs.py
cmake --build build --config Release --target SpektraReferenceDump
build\Release\baseline\SpektraReferenceDump.exe
```

## What is compared

- **Baseline**: `core_baseline/src` + `core_baseline/shaders`, a copy of `core/` taken
  2026-11-14 right after the GPU-profiler patch and before any optimisation (upstream
  `95950a6` + device I/O + profiler; the profiler does not change the output, see below). It
  defines the same `spektrafilm::VulkanRenderer` as `core/`, so it is built into its own exe
  (`SpektraReferenceDump`, library `SpektraCoreBaseline`) in `build\Release\baseline\` with its
  own `shaders\`. `core/generated/` (profile curves and tables) is shared, not copied. Never
  edit `core_baseline/`.
- **Inputs** (`tools/make_test_inputs.py` -> `build/test_inputs/`, float32 RGBA, values rounded to
  half precision so the half and float paths see the same pixels, linear Rec.2020):
  - `synthetic_1920x1080` / `synthetic_3840x2160`: neutral linear and log ramps up to 20,
    hue sweeps at three exposures, R/G/B/C/M/Y ramps, a zone plate, 1/2/4 px lines and
    checkers, flat patches (grain statistics), and a dark field with small spots up to 20
    linear plus a bright line and disc (halation, diffusion, glare).
  - `portrait_1920x1080`: spektrafilm's `img/test/portrait_leaves_32bit_linear_prophoto_rgb.tif` (`--photo` or `SPEKTRAFILM_TEST_PHOTO`)
    converted from linear ProPhoto (D50) to linear Rec.2020 (Bradford to D65), +2 EV (the scan
    is dark), scaled to 1080 lines, padded with 0.18 grey. The renderer has no linear ProPhoto
    input, so the input colour space is `LinearRec2020` for every case.
- **Cases** (the one table is `gateCaseDefs()` in `tests/SpektraTestCases.h`): core only;
  each effect alone (halation, camera diffusion, print diffusion, DIR, scanner post, grain
  preview, grain production, grain synthesis); all effects with production grain; all effects
  with grain synthesis; auto exposure on. Each runs on both HD inputs at time 0 and 1.0 (grain
  animates with time), plus one all-effects production-grain case at 3840x2160 (synthetic,
  time 0). 49 renders. Effect settings are those of the OFX `SpektraVulkanCopyHarness`
  ("full pipeline"), seed 37.
- **Paths**: every case through the CPU-image path (`VulkanRenderer::render`, legacy full
  frame); the all-effects, auto-exposure and UHD cases also through the GL bridge
  (`renderDevice` via `GlVkBridge`, GL RGBA32F texture in, FBO out, the bridge meters auto
  exposure itself). Both are compared with the same reference.
- **References** (`build/reference/<id>.rgba32f` + `<id>.json`): baseline CPU-path output, the
  hash of the input it was made from (the gate fails a case whose input changed), and the
  baseline GPU time.

## Rules and thresholds

All thresholds live in `kThresholds` at the top of `tests/QualityGate.cpp`. Metrics are on the
RGB channels of the display-referred output (Rec.709 gamma 2.4, nominally 0..1).

| Rule | PASS when |
|---|---|
| deterministic (every case) | max abs diff <= 1/255 AND PSNR (peak 1.0) >= 50 dB, no new non-finite values |
| grain (grain cases only, alternative) | high-pass std ratio within +-2 % per channel AND every spectrum band within +-5 % AND PSNR of the 8 px blurred images >= 45 dB |

A case reported `exact` has max abs diff 0.

Why these numbers:

- **1/255 max, 50 dB**: an 8-bit display cannot show a smaller difference, and 50 dB PSNR is a
  mean squared error of 1e-5 (an RMS error of 0.8 % of a code value): reordered float
  arithmetic, fused passes, FMA or a different reduction order stay far below it; a real
  change in a blur, a curve or a constant does not.
- **Grain rule**: an optimisation may legitimately change the random sequence (another hash,
  another sample order). Then pixel diffs are as large as the grain itself, so the gate checks
  that the grain has the same character instead:
  - high-pass = image minus its 5x5 box blur; its standard deviation per channel is the grain
    amplitude: within +-2 %;
  - radially averaged power spectrum of the high-pass (Hann-windowed 512x512 tiles averaged;
    16 bands from tile/64 to Nyquist, the lowest band below tile/64 is dropped because the 5x5
    high-pass leaves almost no power there and its estimate is noise): grain size and
    sharpness, every band within +-5 %;
  - PSNR of both images blurred with a Gaussian of sigma 8 px >= 45 dB: the picture under the
    grain (tone, colour, halation, diffusion) is unchanged.
  The grain statistics are only computed when a grain case is not bit-exact.
- The thresholds are a floor, not a target: the optimisation work aims at `exact` wherever the
  maths allows, and an intentional look change is not something this gate approves.

Other columns: `GPU ms` is the median over the timing renders (GPU profiling on, Vulkan
timestamps first -> last) of the current renderer, `base` the baseline's from the reference
header, `speed` their ratio, `rerun` the max abs diff between a profiled render and the
unprofiled one (expected 0: the profiler must not change the output and the renderer is
deterministic).

## Refreshing the references

Never automatic. The gate only reads `build/reference/`; `SpektraReferenceDump` keeps existing
references unless `--force` is given. Refresh only when the baseline itself must change
(a new upstream sync, a deliberate look change agreed with the user), and then:

1. update `core_baseline/` from the new reference core (and say so in `core/UPSTREAM.md`);
2. `build\Release\baseline\SpektraReferenceDump.exe --force` (or `--cases ... --force`);
3. run the gate on the unmodified matching core: it must report every check `exact`.

New inputs (`make_test_inputs.py` changed) also need new references: the gate refuses a case
whose input hash differs from the one stored with its reference.

## Known blind spot

The grain rule is an alternative, so in a grain case a deterministic change that is local
(for example around a few highlights) can pass on `grain stats`: the high-pass std, the
spectrum and the 8 px blurred PSNR barely move. Such changes are caught by the grain-free
cases (every effect is also tested alone, without grain). So judge the whole run, not one row,
and look twice at any `grain stats` PASS whose max abs is above 1/255 when the RNG was not
meant to change: an optimisation that keeps the random sequence should give
`exact`/`deterministic` there too.

## Verification (2026-11-14, RTX 5080 Laptop, driver 595.79, on AC)

1. **Current core vs baseline: 62 of 62 checks `exact`** (49 CPU-path renders + 13 bridge
   renders, max abs diff 0 everywhere, `rerun` 0 everywhere, so GPU profiling on vs off gives
   the same bytes). `core/` and `core_baseline/` were byte-identical (`diff -r`) for the run.
   Gate wall time 4 min 19 s.
2. **It catches changes** (each made in `core/shaders`, rebuilt, gate run, reverted):

   | Perturbation | Result |
   |---|---|
   | halation strength x1.01 (`SpektraHalation.comp`, bounce resolve) | FAIL: `halation@synthetic` t0/t1, max abs 0.020, PSNR 91.9 dB. Portrait halation cases pass (max 0.0008: no strong highlights there). The all-effects cases pass on `grain stats` (max abs 0.010; see the blind spot above). Exit code 1. |
   | grain density blur sigma x1.1 in X (`SpektraGrain.comp`, `kFrameGrainFinalBlurSigmaPx`) | FAIL: grain production on the portrait (hp std ratio 0.970, spectrum 9.1 %), grain synthesis (hp std 0.966, blurred PSNR 40.3 dB), all-effects portrait (spectrum 9.1 %), UHD (hp std 0.934, spectrum 39 %). Grain production on the synthetic input passes narrowly (hp std 0.984, spectrum 4.4 %, blurred 71 dB). Exit code 1. |

   After reverting, the affected cases are `exact` again.
3. **Timing artefact found and fixed**: with the bridge render between the CPU-path renders,
   the following UHD CPU-path timing read 9.6 s instead of 93 ms (the GPU is shared with
   SCRATCH, Unreal and others, 10.9 of 16 GB in use). The gate now renders all bridge cases in a
   second pass after every CPU-path render and timing.
