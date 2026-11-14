# Halation / diffusion / DIR / scanner-post optimisation plan (analysis 2026-11-14)

UHD 3840x2160, 35 mm → 9.115 µm/px, enlargerScale 1. Line numbers include the GPU-profiler SPA-EXT block and drift.

**Common pattern today:** every blur in all five effects is a naive direct Gaussian, one thread per pixel, separable X then Y.
- Radius `min(ceil(3σmax),256)`, clamp-to-edge.
- Weights use the exp ratio recurrence, renormalised by the truncated sum (scanner post calls exp() per tap).
- std430 vec4 fp32 (16 B/px, 133 MB/plane), 32x8 workgroups, full compute→compute barrier after every dispatch.
- Alpha is box/Gaussian-summed in every halation/diffusion/DIR tap but never read: the resolve/redevelop passes use `raw.a`.

Cost model: about 750 GB/s effective, so a simple full-frame pass costs 0.35–0.55 ms; each tap costs about 20 instructions.

## Current state
- **Halation** (`dispatchHalation` ~L6618, ~L6789+), 18 passes, ~9 ms, bandwidth/pass bound (~6 GB).
  - Scatter (ops BlurX=1, BlurYStore=2, Clear=0, BlurYAccumulate=3, ScatterResolve=4):
    - core σ ≈ 0.24 px, r = 1;
    - tail σ 0.57/1.62/2.95 px, r 2/5/9, weights 0.1633/0.6496/0.1870.
  - Bounce (Clear, 3×(X, YAcc), BounceResolveLog=5): σ 7.13/10.08/12.35 px, r 22/31/38, weights 0.5^k/1.75. B strength defaults to 0, so B is computed and then discarded.
- **Diffusion** (`dispatchDiffusionSequence` ~L6683), ~62 passes for camera+print, ~28 ms. BlackProMist has 27 components, clustered to 18 (`clusterDiffusionComponents` L2431, ratio 0.10):
  - full res: σ 0.63, 1.41, 1.78, 2.79, 3.24, 4.01, 5.59, 7.77, 8.94, 11.17;
  - s=2: 15.6; s=4: 25.4, 31.1, 46.5; s=8: 57.7, 85.7, 158, 289.
  - "auto" downsample (L2468) = box down, blur, bilinear UpsampleAccumulate (ops 7–13), no variance compensation. **This is part of the reference look.**
  - groupSize 2 → ~32 passes per instance, ~8.7 GB, ~640 taps/px. Accumulator read-modify-write; source alpha re-read every group; each group re-downsamples the full-res source.
- **DIR** (`dispatchDir` ~L6740), 11 passes, ~13 ms, ALU bound. The worst kernel.
  - CorrectionFromDensity(A) → base X/Y σ 2.19 px (r7) → C → TailClear(B=(1−w)C) → 3×(TailBlurX, TailYAcc) on A → Redevelop.
  - Tail σ 11.8/33.4/60.7 px, r 36/101/183, weight 0.06×(0.1633, 0.6496, 0.1870) (L2637). That is ~643 taps/px per direction at full res.
- **Scanner post** (`dispatchScannerPost` ~L6921), 9 passes, ~6 ms, pass/bandwidth bound.
  - GlareGenerate (hash lognormal), glare X/Y σ0.5 r2, GlareApply (uses .r only), scanner X/Y σ0.34 r2, unsharp X/Y σ0.55 r2, Finalize (encode + OKLch gamut compression).
- **Env flags** (~L3125–3195):
  - used: DIFFUSION_GROUP_SIZE (default 2; 1/2/4), BLUR_DOWNSAMPLE (auto; part of the look), DIFFUSION_CLUSTER_SIGMA (0.10; part of the look), GRAIN_BLUR_RECURRENCE (on);
  - inert in Vulkan: BLUR_BACKEND, DIR_TAIL_BACKEND, HALATION_GROUPED_TAIL, SCANNER_MPS, INTERMEDIATE_PRECISION, THREADGROUP. Metal "mps" is a different kernel; don't port it.

## Preserve in every new kernel
- Radius `min(ceil(3σ),256)` per component or per vec3 from the max channel σ.
- Per-channel renormalisation by the truncated weight sum.
- Clamp-to-edge on the tile-local width/height.
- Tile/activeRect semantics, `alignedReducedDimension` / `downsampleStart*`.
- Bilinear centre `(x+0.5)/s − 0.5`.
- Glare hash on `absolutePixel`.
- Keep old paths behind `SPEKTRAFILM_VULKAN_BLUR_IMPL=legacy` for A/B.

## Plan (implementation order)
1. **Diffusion group size 4.** Exact, −4 to −5 ms. Default "2" → "4" at ~L3130. Full-res groups 5→3; s4 and s8 in one group each; downsample/upsample 5→3; ~−20 passes. Same fp32 accumulation order. Temp memory 4 planes (533 MB).
2. **DIR tail on a pyramid.** −9 to −11 ms, error ≪ 1/255.
   - Treat DIR as a 4-component diffusion over A: {2.19, (1−w)}, {11.8, 0.06·0.1633}, {33.4, 0.06·0.6496}, {60.7, 0.06·0.1870}.
   - Map 11.8→s2, 33.4→s4, 60.7→s8, with variance-compensated reduced σ `σr = sqrt(σ² − (s²−1)/4)/s` and reduced radius `min(ceil(3σ),256)/s`.
   - Add a kOpResolveSum op (the existing Resolve clamps scatter ≤ 0.99).
   - Estimated error ~1e-4 density.
   - Later: correction on the fly; Redevelop fused with base Y + bilinear tail sum, giving ~3 full-res passes, ~1.5–2 ms.
3. **Diffusion restructure.** Exact up to fp reordering, a further −12 to −16 ms for camera + print.
   - a) One pyramid pass: one thread per s8 cell emits the 16 L2, 4 L4 and 1 L8 averages. Clamped box sums decompose exactly.
   - b) Per level: X for all components, then Y for all components, writing Σ w_k·B_k into one rgb sum buffer per level. Valid because the upsample is linear.
   - c) Full-res X, all components in one dispatch:
     - workgroup 256×1, shared row strip (256+2r_max) rgb fp32;
     - normalised weight tables in a small SSBO, built on the CPU with the same recurrence;
     - writes N packed rgb planes.
   - d) Full-res Y, all components:
     - register-blocked vertically (8 rows per thread);
     - add bilinear samples of the level sums;
     - resolve `mix(raw, acc, scatter)` with raw.a;
     - fuse kOpRawToLog when halation is off.
   - Result: ~32 passes become ~9, ~2.6 GB, ~3.5–4 ms per instance. Batch N in chunks of 5 if memory is tight.
4. **Halation fusion.** −6 to −6.5 ms; 18 passes become 3, ~2.5 ms.
   - a) Scatter as one 2D shared-memory pass:
     - 32×16 tile, apron 9;
     - source region 50×34 rgb plus an X intermediate;
     - 4 kernels with per-channel weight tables;
     - ScatterResolve in place.
   - b) Bounce X: 3 σ from one shared row strip (apron 38), written as 3 rgb planes; skip zero-strength channels.
   - c) Bounce Y: register-blocked, weights 0.5^k/1.75, resolve, log10 → halationLogRaw. Optionally fuse CurveDevelop.
   - Apron rows/columns must be loaded at **clamped** coordinates, so the separable clamp semantics match exactly.
5. **Scanner post as one tiled pass (or two).** −4.5 to −5 ms.
   - 32×16 tile: glare noise scalar in shared memory (apron 6) → glare X/Y → Apply (apron 4) → scanner X/Y (apron 2) → unsharp X/Y → Finalize.
   - Every stage reads neighbours through image-clamped coordinates. Out-of-image positions must equal the clamped pixel's value, not be recomputed there, because the hash differs.
   - Keep alpha through the scanner blur: Finalize outputs the blurred alpha.
   - Shared memory under 40 KB. Fallback with 2 passes: (glare + apply + scanner blur) → S, then (unsharp + finalize).
6. **Pipeline specialisation.** Exact, −1 to −3 ms overall.
   - Today one pipeline per shader branches on `operation`, so blur ops inherit the register footprint of Finalize (OKLch) and curve develop, which lowers occupancy.
   - Fix: `layout(constant_id)` op, one pipeline per op (createCorePipelines ~L1815).
7. **Smaller items.**
   - Halation boost (only when halationBoostEv > 0):
     - the CPU fence wait in computeHalationBoostMilestone (L7400) runs only in tiled mode;
     - in full frame, BoostMax is a 256-px serial chunk per thread, then a single-thread loop over ~32K chunks;
     - fix: subgroupMax + atomicMax(floatBitsToUint) in film exposure (reset with vkCmdFillBuffer), apply inline. Bit-exact.
   - Write the final pass directly into the SPA output buffer instead of the 133 MB vkCmdCopyBuffer at ~L7033: −0.3 ms.
   - Drop barriers between independent dispatches.
   - Descriptor writes and command recording every frame cost ~0.1 ms CPU.
   - Transient memory: ~20×133 MB at UHD. Eviction applies only to other renderer instances.

**Optional, with some risk to the look:**
- Downsample diffusion σ∈[6,12) at s=2 with variance compensation: ~−2 ms per instance, edge error ~0.3/255; measure on HDR specular frames.
- fp16 intermediates: need a range guard (overflow above 65504).
- Not recommended: Deriche/Young recursive Gaussians (untruncated, conflicts with the renormalised 3σ baseline); the bilinear linear-sampling trick (needs VkImages, NVIDIA's 8-bit filter weights).

**Expected:** halation 9→2.5 ms, diffusion 28→7–8 ms, DIR 13→2 ms, scanner post 6→1 ms. That is ~−43 ms; the full pipeline goes from ~92 to ~50 ms before the grain work.
