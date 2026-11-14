# GPU profile baseline (before optimisation)

Per-pass GPU times of the ORIGINAL renderer (`core/` at commit `285d314`, identical to the
frozen `core_baseline/`), the reference point for the optimisation of grain, halation,
diffusion, DIR and scanner post. Quality is checked separately by the quality gate
(`docs/QUALITY_GATE.md`), which also prints GPU ms per case against this baseline.

- Machine: NVIDIA GeForce RTX 5080 Laptop GPU (16 GB), driver 595.79 (GL 4.6.0 NVIDIA 595.79),
  Windows 11, on AC power. Date 2026-11-14, 12:09.
- SCRATCH, Unreal (Multi-User server) and others were open: 10.9 of 16 GB VRAM in use before
  the tool started (see "VRAM" below: it matters).
- Method: `VulkanRenderer::setGpuProfiling(true)`: a Vulkan timestamp (`BOTTOM_OF_PIPE`) after
  every dispatch and copy, so a pass = its dispatch + the barrier in front of it. Median of 10
  frames after 3 warm-up frames, same input (synthetic chart with highlights), grain animated.
  Effect settings: the OFX `SpektraVulkanCopyHarness` "full pipeline" (all effects on).
- Path: CPU-image path (`VulkanRenderer::render`). The film passes are the same on the bridge
  (device) path; only the I/O group differs (CPU path: staging upload + readback, 6.2 ms UHD /
  1.5 ms HD; bridge path: two GPU copies, 0.2 ms HD, 0.75-0.86 ms UHD measured during the paging run below).
- Laptop GPU: clocks move with temperature and power state. Compare runs taken back to back
  (same session, same power), not numbers from different days. Spread of the 10 frames was
  within about 1-2 % except where min/max are noted in the appendix.

Reproduce (prints these tables as markdown):

```bat
cmake --build build --config Release --target SpektraBridgeHarness
build\Release\SpektraBridgeHarness.exe --profile-suite --path cpu --iterations 10 --warmup 3
build\Release\SpektraBridgeHarness.exe --profile --size 3840x2160 --effects all --grain production --top 15
```

`--profile` options: `--size WxH`, `--effects all|core|halation,camera_diffusion,print_diffusion,dir,scanner`,
`--grain off|preview|production|synthesis`, `--auto-exposure`, `--iterations N`, `--warmup N`,
`--path bridge|cpu` (default bridge), `--top N`, `--input file.rgba32f --input-size WxH`,
`--allow-long`. Or set `SPEKTRAFILM_GPU_PROFILE=1` for any process using the renderer and read
`lastDiagnostics().passes`.

Pass names: `effect/op<id>[/s<sigma>][/c<component>|/x<scale>]`, `op<id>` = the shader's
`k<Effect>Op*` constant (the "What" column), `c` = diffusion component (the first one of a
group for `group_*` ops) or halation/DIR tail component, `s` = halation sigma mode (0 scatter
core, 1 scatter tail, 2 bounce), `x` = diffusion downsample factor. See `core/UPSTREAM.md`.

## GPU ms per effect group (medians)

| Configuration | frame | core | print/scan | halation | camera diffusion | print diffusion | DIR | scanner post | grain | I/O (CPU path) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **UHD 3840x2160, all + production grain** | **91.47** | 0.76 | 3.53 | 7.59 | 12.78 | 13.91 | 12.61 | 3.31 | 30.90 | 6.20 |
| UHD, all + preview grain | 61.45 | 0.83 | 3.28 | 7.61 | 12.77 | 14.08 | 12.85 | 3.32 | 0.67 | 6.17 |
| UHD, all + grain synthesis | not run (~14 s, see below) | | | | | | | | | |
| **HD 1920x1080, all + production grain** | **21.69** | 0.20 | 0.92 | 1.61 | 3.49 | 3.48 | 1.91 | 0.59 | 7.77 | 1.54 |
| HD, all + preview grain | 16.70 | 0.19 | 0.86 | 2.36 | 4.38 | 4.20 | 2.03 | 0.79 | 0.17 | 1.54 |
| **HD, all + grain synthesis** | **3442.38** | 0.19 | 0.89 | 2.36 | 4.44 | 4.21 | 2.06 | 0.78 | **3425.77** | 1.54 |

`core` = film exposure + curve develop. HD halation/diffusion differ by up to ~0.8 ms between
rows taken minutes apart: that is the clock spread to expect at HD.

## Top 15 passes, UHD, all effects + production grain (frame 91.47 ms)

| # | Pass | What | GPU ms | % of frame |
|---:|---|---|---:|---:|
| 1 | `grain/op2` | layer_blur_x (9 components) | 9.874 | 10.8 |
| 2 | `grain/op3` | layer_blur_y (9 components) | 9.723 | 10.6 |
| 3 | `grain/op1` | production_layers (9 components) | 8.400 | 9.2 |
| 4 | `io/readback_copy` | readback_copy (CPU path only) | 3.600 | 3.9 |
| 5 | `dir/op4/c2` | tail_blur_x | 3.286 | 3.6 |
| 6 | `dir/op5/c2` | tail_blur_y_accumulate | 2.627 | 2.9 |
| 7 | `io/source_upload` | source_upload (CPU path only) | 2.575 | 2.8 |
| 8 | `dir/op4/c1` | tail_blur_x | 1.879 | 2.1 |
| 9 | `print_scan/op2` | final_from_print_raw | 1.797 | 2.0 |
| 10 | `print_scan/op1` | print_raw | 1.666 | 1.8 |
| 11 | `dir/op5/c1` | tail_blur_y_accumulate | 1.518 | 1.7 |
| 12 | `print_diffusion/op6/c8` | group_blur_y_accumulate | 1.311 | 1.4 |
| 13 | `camera_diffusion/op6/c8` | group_blur_y_accumulate | 1.156 | 1.3 |
| 14 | `print_diffusion/op5/c8` | group_blur_x | 1.046 | 1.1 |
| 15 | `print_diffusion/op1/c10` | blur_x | 0.953 | 1.0 |

Grain passes 1-3 alone are 28.0 ms (31 % of the frame). The diffusion groups are many small
passes (~25 per diffusion at UHD), each under 1.3 ms: 26.7 ms together.

## Grain synthesis

- HD, all effects: **3442 ms per frame**, of which `grain/op11` (synthesis_layers) 3418 ms
  (99.3 %). Grain synthesis alone at HD: 3.36-3.64 s (quality gate references).
- 2560x1440, grain synthesis only: 6188 ms (`grain/op11` 6176 ms): the cost is linear in
  pixels, ~1.6 us/pixel.
- UHD would be ~14 s in one submit, past this laptop's Windows TDR (`TdrDelay` 10 s; the
  default is 2 s, which even HD exceeds): it would reset the GPU, so the profiler refuses it
  (`--allow-long` to force). Any SCRATCH use of grain synthesis needs this pass fixed first.

## VRAM: the bridge path at UHD with production grain pages

The renderer holds **4.5 GB** of buffers at UHD with production grain (3.7 GB with preview
grain, 1.1 GB at HD). With SCRATCH and others already using 10.9 of 16 GB, the bridge path
(which adds two exported float buffers and GL textures, ~0.6 GB) ran at **4636 ms per frame,
grain 4580 ms** instead of 91 ms: the working set no longer fits and WDDM pages buffers to
system memory. The CPU path (staging in host memory) fits and runs at 91 ms. So:

- the same thing will happen inside SCRATCH when VRAM is this full: memory is a performance
  problem here, not only time. Cutting the 9-component grain layer buffers (2 x 300 MB at UHD)
  and other UHD intermediates is worth as much as cutting ALU;
- profile the bridge path only when VRAM is free enough (`nvidia-smi`), or use `--path cpu`.

## Appendix: full tables (`--profile-suite --path cpu`, 2026-11-14 12:09)

#### 3840x2160, all effects + grain production, CPU-image (render) path

Median of 10 runs after 3 warm-up. GPU frame (first -> last timestamp): **91.47 ms** (min 90.94, max 92.64). CPU path submit->fence 91.67 ms.

Renderer buffers held (transientCachedBytes): 4525 MB.

| Effect group | GPU ms | % of frame |
|---|---:|---:|
| core (exposure + develop) | 0.76 | 0.8 |
| print/scan | 3.53 | 3.9 |
| halation | 7.59 | 8.3 |
| camera diffusion | 12.78 | 14.0 |
| print diffusion | 13.91 | 15.2 |
| DIR couplers | 12.61 | 13.8 |
| scanner post | 3.31 | 3.6 |
| grain | 30.90 | 33.8 |
| I/O copies | 6.20 | 6.8 |
| (sum of group medians) | 91.59 | 100.1 |

| # | Pass | What | calls | GPU ms | % of frame |
|---:|---|---|---:|---:|---:|
| 1 | `grain/op2` | layer_blur_x | 1 | 9.874 | 10.8 |
| 2 | `grain/op3` | layer_blur_y | 1 | 9.723 | 10.6 |
| 3 | `grain/op1` | production_layers | 1 | 8.400 | 9.2 |
| 4 | `io/readback_copy` | readback_copy | 1 | 3.600 | 3.9 |
| 5 | `dir/op4/c2` | tail_blur_x | 1 | 3.286 | 3.6 |
| 6 | `dir/op5/c2` | tail_blur_y_accumulate | 1 | 2.627 | 2.9 |
| 7 | `io/source_upload` | source_upload | 1 | 2.575 | 2.8 |
| 8 | `dir/op4/c1` | tail_blur_x | 1 | 1.879 | 2.1 |
| 9 | `print_scan/op2` | final_from_print_raw | 1 | 1.797 | 2.0 |
| 10 | `print_scan/op1` | print_raw | 1 | 1.666 | 1.8 |
| 11 | `dir/op5/c1` | tail_blur_y_accumulate | 1 | 1.518 | 1.7 |
| 12 | `print_diffusion/op6/c8` | group_blur_y_accumulate | 1 | 1.311 | 1.4 |
| 13 | `camera_diffusion/op6/c8` | group_blur_y_accumulate | 1 | 1.156 | 1.3 |
| 14 | `print_diffusion/op5/c8` | group_blur_x | 1 | 1.046 | 1.1 |
| 15 | `print_diffusion/op1/c10` | blur_x | 1 | 0.953 | 1.0 |
| 16 | `print_diffusion/op6/c6` | group_blur_y_accumulate | 1 | 0.941 | 1.0 |
| 17 | `camera_diffusion/op5/c8` | group_blur_x | 1 | 0.915 | 1.0 |
| 18 | `grain/op7` | resolve_density | 1 | 0.870 | 1.0 |
| 19 | `camera_diffusion/op6/c6` | group_blur_y_accumulate | 1 | 0.866 | 0.9 |
| 20 | `print_diffusion/op2/c10` | blur_y_accumulate | 1 | 0.865 | 0.9 |
| 21 | `camera_diffusion/op1/c10` | blur_x | 1 | 0.836 | 0.9 |
| 22 | `camera_diffusion/op2/c10` | blur_y_accumulate | 1 | 0.728 | 0.8 |
| 23 | `print_diffusion/op5/c6` | group_blur_x | 1 | 0.718 | 0.8 |
| 24 | `dir/op4/c0` | tail_blur_x | 1 | 0.694 | 0.8 |
| 25 | `print_diffusion/op6/c4` | group_blur_y_accumulate | 1 | 0.677 | 0.7 |
| 26 | `halation/op0` | clear | 2 | 0.662 | 0.7 |
| 27 | `camera_diffusion/op6/c4` | group_blur_y_accumulate | 1 | 0.659 | 0.7 |
| 28 | `print_diffusion/op6/c2` | group_blur_y_accumulate | 1 | 0.651 | 0.7 |
| 29 | `print_diffusion/op6/c0` | group_blur_y_accumulate | 1 | 0.649 | 0.7 |
| 30 | `camera_diffusion/op5/c6` | group_blur_x | 1 | 0.645 | 0.7 |
| 31 | `halation/op4` | scatter_resolve | 1 | 0.644 | 0.7 |
| 32 | `camera_diffusion/op6/c2` | group_blur_y_accumulate | 1 | 0.638 | 0.7 |
| 33 | `camera_diffusion/op6/c0` | group_blur_y_accumulate | 1 | 0.633 | 0.7 |
| 34 | `dir/op5/c0` | tail_blur_y_accumulate | 1 | 0.632 | 0.7 |
| 35 | `print_diffusion/op5/c0` | group_blur_x | 1 | 0.539 | 0.6 |
| 36 | `print_diffusion/op5/c2` | group_blur_x | 1 | 0.535 | 0.6 |
| 37 | `print_diffusion/op5/c4` | group_blur_x | 1 | 0.534 | 0.6 |
| 38 | `camera_diffusion/op5/c0` | group_blur_x | 1 | 0.534 | 0.6 |
| 39 | `camera_diffusion/op5/c4` | group_blur_x | 1 | 0.531 | 0.6 |
| 40 | `scanner_post/op3` | glare_apply | 1 | 0.531 | 0.6 |
| 41 | `camera_diffusion/op5/c2` | group_blur_x | 1 | 0.531 | 0.6 |
| 42 | `print_diffusion/op3` | resolve | 1 | 0.530 | 0.6 |
| 43 | `scanner_post/op8` | finalize | 1 | 0.526 | 0.6 |
| 44 | `grain/op10` | apply_controls | 1 | 0.501 | 0.5 |
| 45 | `dir/op6` | redevelop | 1 | 0.488 | 0.5 |
| 46 | `halation/op3/s1/c0` | blur_y_accumulate (scatter tail) | 1 | 0.487 | 0.5 |
| 47 | `halation/op5` | bounce_resolve_log | 1 | 0.487 | 0.5 |
| 48 | `camera_diffusion/op3` | resolve | 1 | 0.485 | 0.5 |
| 49 | `halation/op3/s1/c1` | blur_y_accumulate (scatter tail) | 1 | 0.485 | 0.5 |
| 50 | `halation/op3/s2/c2` | blur_y_accumulate (bounce) | 1 | 0.484 | 0.5 |
| 51 | `halation/op3/s2/c1` | blur_y_accumulate (bounce) | 1 | 0.481 | 0.5 |
| 52 | `halation/op3/s2/c0` | blur_y_accumulate (bounce) | 1 | 0.480 | 0.5 |
| 53 | `halation/op3/s1/c2` | blur_y_accumulate (scatter tail) | 1 | 0.480 | 0.5 |
| 54 | `print_diffusion/op7/x8` | downsample | 2 | 0.454 | 0.5 |
| 55 | `core/film_exposure` | film_exposure | 1 | 0.431 | 0.5 |
| 56 | `print_diffusion/op13/c11` | downsample_group_upsample_accumulate | 1 | 0.425 | 0.5 |
| 57 | `camera_diffusion/op13/c11` | downsample_group_upsample_accumulate | 1 | 0.407 | 0.4 |
| 58 | `print_diffusion/op12/c11` | downsample_group_blur_y | 1 | 0.404 | 0.4 |
| 59 | `print_diffusion/op11/c11` | downsample_group_blur_x | 1 | 0.398 | 0.4 |
| 60 | `halation/op1/s2/c2` | blur_x (bounce) | 1 | 0.387 | 0.4 |
| 61 | `camera_diffusion/op7/x4` | downsample | 2 | 0.360 | 0.4 |
| 62 | `halation/op1/s2/c1` | blur_x (bounce) | 1 | 0.351 | 0.4 |
| 63 | `print_diffusion/op13/c13` | downsample_group_upsample_accumulate | 1 | 0.350 | 0.4 |
| 64 | `camera_diffusion/op13/c13` | downsample_group_upsample_accumulate | 1 | 0.348 | 0.4 |
| 65 | `halation/op1/s2/c0` | blur_x (bounce) | 1 | 0.346 | 0.4 |
| 66 | `scanner_post/op5` | scanner_blur_y | 1 | 0.346 | 0.4 |
| 67 | `halation/op1/s1/c2` | blur_x (scatter tail) | 1 | 0.346 | 0.4 |
| 68 | `scanner_post/op1` | glare_blur_x | 1 | 0.346 | 0.4 |
| 69 | `scanner_post/op7` | unsharp_blur_y | 1 | 0.345 | 0.4 |
| 70 | `scanner_post/op6` | unsharp_blur_x | 1 | 0.344 | 0.4 |
| 71 | `scanner_post/op2` | glare_blur_y | 1 | 0.343 | 0.4 |
| 72 | `scanner_post/op4` | scanner_blur_x | 1 | 0.340 | 0.4 |
| 73 | `grain/op5` | micro_blur_x | 1 | 0.338 | 0.4 |
| 74 | `halation/op1/s1/c1` | blur_x (scatter tail) | 1 | 0.336 | 0.4 |
| 75 | `grain/op6` | micro_blur_y | 1 | 0.336 | 0.4 |
| 76 | `dir/op1` | blur_x | 1 | 0.336 | 0.4 |
| 77 | `halation/op1/s1/c0` | blur_x (scatter tail) | 1 | 0.335 | 0.4 |
| 78 | `dir/op2` | blur_y_store | 1 | 0.335 | 0.4 |
| 79 | `print_diffusion/op13/c15` | downsample_group_upsample_accumulate | 1 | 0.334 | 0.4 |
| 80 | `dir/op0` | correction_from_density | 1 | 0.334 | 0.4 |
| 81 | `halation/op2/s0` | blur_y_store (scatter core) | 1 | 0.334 | 0.4 |
| 82 | `grain/op9` | density_blur_y | 1 | 0.333 | 0.4 |
| 83 | `dir/op3` | tail_clear | 1 | 0.332 | 0.4 |
| 84 | `core/curve_develop` | curve_develop | 1 | 0.332 | 0.4 |
| 85 | `halation/op1/s0/c0` | blur_x (scatter core) | 1 | 0.332 | 0.4 |
| 86 | `grain/op8` | density_blur_x | 1 | 0.331 | 0.4 |
| 87 | `camera_diffusion/op10/c15` | downsample_upsample_accumulate | 1 | 0.326 | 0.4 |
| 88 | `camera_diffusion/op0` | clear | 1 | 0.324 | 0.4 |
| 89 | `print_diffusion/op10/c17` | downsample_upsample_accumulate | 1 | 0.323 | 0.4 |
| 90 | `print_diffusion/op0` | clear | 1 | 0.323 | 0.4 |
| 91 | `camera_diffusion/op13/c16` | downsample_group_upsample_accumulate | 1 | 0.318 | 0.3 |
| 92 | `camera_diffusion/op12/c11` | downsample_group_blur_y | 1 | 0.317 | 0.3 |
| 93 | `camera_diffusion/op11/c11` | downsample_group_blur_x | 1 | 0.315 | 0.3 |
| 94 | `print_diffusion/op7/x2` | downsample | 1 | 0.213 | 0.2 |
| 95 | `camera_diffusion/op7/x8` | downsample | 1 | 0.211 | 0.2 |
| 96 | `print_diffusion/op7/x4` | downsample | 1 | 0.209 | 0.2 |
| 97 | `camera_diffusion/op7/x2` | downsample | 1 | 0.199 | 0.2 |
| 98 | `scanner_post/op0` | glare_generate | 1 | 0.179 | 0.2 |
| 99 | `grain/op4` | micro_source | 1 | 0.162 | 0.2 |
| 100 | `print_diffusion/op11/c13` | downsample_group_blur_x | 1 | 0.100 | 0.1 |
| 101 | `print_diffusion/op12/c13` | downsample_group_blur_y | 1 | 0.096 | 0.1 |
| 102 | `camera_diffusion/op11/c13` | downsample_group_blur_x | 1 | 0.072 | 0.1 |
| 103 | `camera_diffusion/op12/c13` | downsample_group_blur_y | 1 | 0.072 | 0.1 |
| 104 | `print_scan/op3` | frame_constants | 1 | 0.061 | 0.1 |
| 105 | `camera_diffusion/op8/c15` | downsample_blur_x | 1 | 0.061 | 0.1 |
| 106 | `camera_diffusion/op9/c15` | downsample_blur_y | 1 | 0.057 | 0.1 |
| 107 | `camera_diffusion/op11/c16` | downsample_group_blur_x | 1 | 0.047 | 0.1 |
| 108 | `print_diffusion/op8/c17` | downsample_blur_x | 1 | 0.044 | 0.0 |
| 109 | `camera_diffusion/op12/c16` | downsample_group_blur_y | 1 | 0.039 | 0.0 |
| 110 | `print_diffusion/op11/c15` | downsample_group_blur_x | 1 | 0.037 | 0.0 |
| 111 | `print_diffusion/op9/c17` | downsample_blur_y | 1 | 0.037 | 0.0 |
| 112 | `print_diffusion/op12/c15` | downsample_group_blur_y | 1 | 0.033 | 0.0 |

#### 3840x2160, all effects + grain synthesis: NOT RUN

Grain synthesis costs ~1.6 us/pixel here: one frame would take ~13 s in a single submit, past the Windows TDR (TdrDelay). Use --allow-long only with a TdrDelay above that.

#### 3840x2160, all effects + grain preview, CPU-image (render) path

Median of 10 runs after 3 warm-up. GPU frame (first -> last timestamp): **61.45 ms** (min 60.74, max 65.85). CPU path submit->fence 61.67 ms.

Renderer buffers held (transientCachedBytes): 3702 MB.

| Effect group | GPU ms | % of frame |
|---|---:|---:|
| core (exposure + develop) | 0.83 | 1.3 |
| print/scan | 3.28 | 5.3 |
| halation | 7.61 | 12.4 |
| camera diffusion | 12.77 | 20.8 |
| print diffusion | 14.08 | 22.9 |
| DIR couplers | 12.85 | 20.9 |
| scanner post | 3.32 | 5.4 |
| grain | 0.67 | 1.1 |
| I/O copies | 6.17 | 10.0 |
| (sum of group medians) | 61.58 | 100.2 |

| # | Pass | What | calls | GPU ms | % of frame |
|---:|---|---|---:|---:|---:|
| 1 | `io/readback_copy` | readback_copy | 1 | 3.558 | 5.8 |
| 2 | `dir/op4/c2` | tail_blur_x | 1 | 3.299 | 5.4 |
| 3 | `dir/op5/c2` | tail_blur_y_accumulate | 1 | 2.645 | 4.3 |
| 4 | `io/source_upload` | source_upload | 1 | 2.582 | 4.2 |
| 5 | `dir/op4/c1` | tail_blur_x | 1 | 1.881 | 3.1 |
| 6 | `print_scan/op2` | final_from_print_raw | 1 | 1.610 | 2.6 |
| 7 | `print_scan/op1` | print_raw | 1 | 1.603 | 2.6 |
| 8 | `dir/op5/c1` | tail_blur_y_accumulate | 1 | 1.520 | 2.5 |
| 9 | `print_diffusion/op6/c8` | group_blur_y_accumulate | 1 | 1.295 | 2.1 |
| 10 | `camera_diffusion/op6/c8` | group_blur_y_accumulate | 1 | 1.157 | 1.9 |
| 11 | `print_diffusion/op5/c8` | group_blur_x | 1 | 1.043 | 1.7 |
| 12 | `print_diffusion/op1/c10` | blur_x | 1 | 0.938 | 1.5 |
| 13 | `print_diffusion/op6/c6` | group_blur_y_accumulate | 1 | 0.937 | 1.5 |
| 14 | `camera_diffusion/op5/c8` | group_blur_x | 1 | 0.915 | 1.5 |
| 15 | `camera_diffusion/op6/c6` | group_blur_y_accumulate | 1 | 0.869 | 1.4 |
| 16 | `camera_diffusion/op1/c10` | blur_x | 1 | 0.837 | 1.4 |
| 17 | `print_diffusion/op2/c10` | blur_y_accumulate | 1 | 0.826 | 1.3 |
| 18 | `camera_diffusion/op2/c10` | blur_y_accumulate | 1 | 0.729 | 1.2 |
| 19 | `print_diffusion/op5/c6` | group_blur_x | 1 | 0.710 | 1.2 |
| 20 | `dir/op4/c0` | tail_blur_x | 1 | 0.696 | 1.1 |
| 21 | `print_diffusion/op6/c4` | group_blur_y_accumulate | 1 | 0.693 | 1.1 |
| 22 | `print_diffusion/op6/c2` | group_blur_y_accumulate | 1 | 0.675 | 1.1 |
| 23 | `grain/op0` | preview | 1 | 0.674 | 1.1 |
| 24 | `print_diffusion/op6/c0` | group_blur_y_accumulate | 1 | 0.668 | 1.1 |
| 25 | `halation/op0` | clear | 2 | 0.665 | 1.1 |
| 26 | `camera_diffusion/op6/c4` | group_blur_y_accumulate | 1 | 0.657 | 1.1 |
| 27 | `camera_diffusion/op5/c6` | group_blur_x | 1 | 0.646 | 1.1 |
| 28 | `halation/op4` | scatter_resolve | 1 | 0.644 | 1.0 |
| 29 | `dir/op5/c0` | tail_blur_y_accumulate | 1 | 0.642 | 1.0 |
| 30 | `camera_diffusion/op6/c2` | group_blur_y_accumulate | 1 | 0.641 | 1.0 |
| 31 | `camera_diffusion/op6/c0` | group_blur_y_accumulate | 1 | 0.635 | 1.0 |
| 32 | `print_diffusion/op5/c0` | group_blur_x | 1 | 0.593 | 1.0 |
| 33 | `print_diffusion/op5/c4` | group_blur_x | 1 | 0.538 | 0.9 |
| 34 | `camera_diffusion/op5/c0` | group_blur_x | 1 | 0.535 | 0.9 |
| 35 | `print_diffusion/op5/c2` | group_blur_x | 1 | 0.535 | 0.9 |
| 36 | `halation/op3/s2/c2` | blur_y_accumulate (bounce) | 1 | 0.533 | 0.9 |
| 37 | `camera_diffusion/op5/c2` | group_blur_x | 1 | 0.531 | 0.9 |
| 38 | `camera_diffusion/op5/c4` | group_blur_x | 1 | 0.531 | 0.9 |
| 39 | `print_diffusion/op3` | resolve | 1 | 0.515 | 0.8 |
| 40 | `scanner_post/op3` | glare_apply | 1 | 0.513 | 0.8 |
| 41 | `scanner_post/op8` | finalize | 1 | 0.512 | 0.8 |
| 42 | `dir/op6` | redevelop | 1 | 0.493 | 0.8 |
| 43 | `halation/op3/s1/c0` | blur_y_accumulate (scatter tail) | 1 | 0.489 | 0.8 |
| 44 | `halation/op5` | bounce_resolve_log | 1 | 0.489 | 0.8 |
| 45 | `halation/op3/s1/c1` | blur_y_accumulate (scatter tail) | 1 | 0.486 | 0.8 |
| 46 | `halation/op3/s2/c0` | blur_y_accumulate (bounce) | 1 | 0.485 | 0.8 |
| 47 | `halation/op3/s2/c1` | blur_y_accumulate (bounce) | 1 | 0.484 | 0.8 |
| 48 | `camera_diffusion/op3` | resolve | 1 | 0.480 | 0.8 |
| 49 | `halation/op3/s1/c2` | blur_y_accumulate (scatter tail) | 1 | 0.479 | 0.8 |
| 50 | `core/film_exposure` | film_exposure | 1 | 0.432 | 0.7 |
| 51 | `print_diffusion/op7/x8` | downsample | 2 | 0.430 | 0.7 |
| 52 | `print_diffusion/op13/c11` | downsample_group_upsample_accumulate | 1 | 0.417 | 0.7 |
| 53 | `camera_diffusion/op13/c11` | downsample_group_upsample_accumulate | 1 | 0.408 | 0.7 |
| 54 | `halation/op1/s2/c2` | blur_x (bounce) | 1 | 0.390 | 0.6 |
| 55 | `print_diffusion/op12/c11` | downsample_group_blur_y | 1 | 0.381 | 0.6 |
| 56 | `print_diffusion/op11/c11` | downsample_group_blur_x | 1 | 0.376 | 0.6 |
| 57 | `scanner_post/op4` | scanner_blur_x | 1 | 0.372 | 0.6 |
| 58 | `core/curve_develop` | curve_develop | 1 | 0.370 | 0.6 |
| 59 | `camera_diffusion/op7/x4` | downsample | 2 | 0.361 | 0.6 |
| 60 | `halation/op1/s2/c1` | blur_x (bounce) | 1 | 0.353 | 0.6 |
| 61 | `halation/op1/s2/c0` | blur_x (bounce) | 1 | 0.351 | 0.6 |
| 62 | `camera_diffusion/op13/c13` | downsample_group_upsample_accumulate | 1 | 0.349 | 0.6 |
| 63 | `halation/op1/s1/c2` | blur_x (scatter tail) | 1 | 0.349 | 0.6 |
| 64 | `print_diffusion/op13/c13` | downsample_group_upsample_accumulate | 1 | 0.348 | 0.6 |
| 65 | `scanner_post/op1` | glare_blur_x | 1 | 0.344 | 0.6 |
| 66 | `scanner_post/op5` | scanner_blur_y | 1 | 0.344 | 0.6 |
| 67 | `scanner_post/op6` | unsharp_blur_x | 1 | 0.341 | 0.6 |
| 68 | `scanner_post/op2` | glare_blur_y | 1 | 0.339 | 0.6 |
| 69 | `scanner_post/op7` | unsharp_blur_y | 1 | 0.337 | 0.5 |
| 70 | `dir/op1` | blur_x | 1 | 0.336 | 0.5 |
| 71 | `halation/op1/s1/c1` | blur_x (scatter tail) | 1 | 0.336 | 0.5 |
| 72 | `dir/op2` | blur_y_store | 1 | 0.336 | 0.5 |
| 73 | `halation/op1/s1/c0` | blur_x (scatter tail) | 1 | 0.335 | 0.5 |
| 74 | `halation/op2/s0` | blur_y_store (scatter core) | 1 | 0.335 | 0.5 |
| 75 | `dir/op3` | tail_clear | 1 | 0.334 | 0.5 |
| 76 | `dir/op0` | correction_from_density | 1 | 0.334 | 0.5 |
| 77 | `halation/op1/s0/c0` | blur_x (scatter core) | 1 | 0.333 | 0.5 |
| 78 | `print_diffusion/op13/c15` | downsample_group_upsample_accumulate | 1 | 0.329 | 0.5 |
| 79 | `camera_diffusion/op10/c15` | downsample_upsample_accumulate | 1 | 0.327 | 0.5 |
| 80 | `camera_diffusion/op0` | clear | 1 | 0.324 | 0.5 |
| 81 | `print_diffusion/op0` | clear | 1 | 0.323 | 0.5 |
| 82 | `camera_diffusion/op13/c16` | downsample_group_upsample_accumulate | 1 | 0.318 | 0.5 |
| 83 | `camera_diffusion/op12/c11` | downsample_group_blur_y | 1 | 0.317 | 0.5 |
| 84 | `camera_diffusion/op11/c11` | downsample_group_blur_x | 1 | 0.315 | 0.5 |
| 85 | `print_diffusion/op10/c17` | downsample_upsample_accumulate | 1 | 0.315 | 0.5 |
| 86 | `camera_diffusion/op7/x8` | downsample | 1 | 0.210 | 0.3 |
| 87 | `print_diffusion/op7/x2` | downsample | 1 | 0.209 | 0.3 |
| 88 | `print_diffusion/op7/x4` | downsample | 1 | 0.201 | 0.3 |
| 89 | `camera_diffusion/op7/x2` | downsample | 1 | 0.200 | 0.3 |
| 90 | `scanner_post/op0` | glare_generate | 1 | 0.164 | 0.3 |
| 91 | `print_diffusion/op11/c13` | downsample_group_blur_x | 1 | 0.092 | 0.1 |
| 92 | `print_diffusion/op12/c13` | downsample_group_blur_y | 1 | 0.090 | 0.1 |
| 93 | `camera_diffusion/op12/c13` | downsample_group_blur_y | 1 | 0.072 | 0.1 |
| 94 | `camera_diffusion/op11/c13` | downsample_group_blur_x | 1 | 0.072 | 0.1 |
| 95 | `camera_diffusion/op8/c15` | downsample_blur_x | 1 | 0.061 | 0.1 |
| 96 | `print_scan/op3` | frame_constants | 1 | 0.059 | 0.1 |
| 97 | `camera_diffusion/op9/c15` | downsample_blur_y | 1 | 0.057 | 0.1 |
| 98 | `camera_diffusion/op11/c16` | downsample_group_blur_x | 1 | 0.047 | 0.1 |
| 99 | `print_diffusion/op8/c17` | downsample_blur_x | 1 | 0.039 | 0.1 |
| 100 | `camera_diffusion/op12/c16` | downsample_group_blur_y | 1 | 0.039 | 0.1 |
| 101 | `print_diffusion/op11/c15` | downsample_group_blur_x | 1 | 0.035 | 0.1 |
| 102 | `print_diffusion/op9/c17` | downsample_blur_y | 1 | 0.033 | 0.1 |
| 103 | `print_diffusion/op12/c15` | downsample_group_blur_y | 1 | 0.031 | 0.0 |

#### 1920x1080, all effects + grain production, CPU-image (render) path

Median of 10 runs after 3 warm-up. GPU frame (first -> last timestamp): **21.69 ms** (min 21.01, max 24.38). CPU path submit->fence 21.91 ms.

Renderer buffers held (transientCachedBytes): 1131 MB.

| Effect group | GPU ms | % of frame |
|---|---:|---:|
| core (exposure + develop) | 0.20 | 0.9 |
| print/scan | 0.92 | 4.2 |
| halation | 1.61 | 7.4 |
| camera diffusion | 3.49 | 16.1 |
| print diffusion | 3.48 | 16.0 |
| DIR couplers | 1.91 | 8.8 |
| scanner post | 0.59 | 2.7 |
| grain | 7.77 | 35.8 |
| I/O copies | 1.54 | 7.1 |
| (sum of group medians) | 21.51 | 99.2 |

| # | Pass | What | calls | GPU ms | % of frame |
|---:|---|---|---:|---:|---:|
| 1 | `grain/op2` | layer_blur_x | 1 | 2.479 | 11.4 |
| 2 | `grain/op3` | layer_blur_y | 1 | 2.464 | 11.4 |
| 3 | `grain/op1` | production_layers | 1 | 2.151 | 9.9 |
| 4 | `io/readback_copy` | readback_copy | 1 | 0.895 | 4.1 |
| 5 | `io/source_upload` | source_upload | 1 | 0.649 | 3.0 |
| 6 | `dir/op4/c2` | tail_blur_x | 1 | 0.461 | 2.1 |
| 7 | `print_scan/op1` | print_raw | 1 | 0.451 | 2.1 |
| 8 | `print_scan/op2` | final_from_print_raw | 1 | 0.398 | 1.8 |
| 9 | `dir/op5/c2` | tail_blur_y_accumulate | 1 | 0.380 | 1.8 |
| 10 | `print_diffusion/op6/c10` | group_blur_y_accumulate | 1 | 0.331 | 1.5 |
| 11 | `camera_diffusion/op6/c10` | group_blur_y_accumulate | 1 | 0.299 | 1.4 |
| 12 | `dir/op4/c1` | tail_blur_x | 1 | 0.267 | 1.2 |
| 13 | `print_diffusion/op5/c10` | group_blur_x | 1 | 0.264 | 1.2 |
| 14 | `dir/op5/c1` | tail_blur_y_accumulate | 1 | 0.246 | 1.1 |
| 15 | `print_diffusion/op1/c12` | blur_x | 1 | 0.242 | 1.1 |
| 16 | `camera_diffusion/op5/c10` | group_blur_x | 1 | 0.241 | 1.1 |
| 17 | `grain/op7` | resolve_density | 1 | 0.224 | 1.0 |
| 18 | `camera_diffusion/op1/c12` | blur_x | 1 | 0.219 | 1.0 |
| 19 | `print_diffusion/op2/c12` | blur_y_accumulate | 1 | 0.212 | 1.0 |
| 20 | `print_diffusion/op6/c8` | group_blur_y_accumulate | 1 | 0.211 | 1.0 |
| 21 | `camera_diffusion/op6/c8` | group_blur_y_accumulate | 1 | 0.190 | 0.9 |
| 22 | `camera_diffusion/op2/c12` | blur_y_accumulate | 1 | 0.187 | 0.9 |
| 23 | `print_diffusion/op6/c6` | group_blur_y_accumulate | 1 | 0.178 | 0.8 |
| 24 | `print_diffusion/op6/c4` | group_blur_y_accumulate | 1 | 0.169 | 0.8 |
| 25 | `print_diffusion/op6/c0` | group_blur_y_accumulate | 1 | 0.168 | 0.8 |
| 26 | `camera_diffusion/op6/c6` | group_blur_y_accumulate | 1 | 0.168 | 0.8 |
| 27 | `print_diffusion/op6/c2` | group_blur_y_accumulate | 1 | 0.168 | 0.8 |
| 28 | `camera_diffusion/op6/c2` | group_blur_y_accumulate | 1 | 0.161 | 0.7 |
| 29 | `print_diffusion/op5/c8` | group_blur_x | 1 | 0.159 | 0.7 |
| 30 | `camera_diffusion/op6/c0` | group_blur_y_accumulate | 1 | 0.159 | 0.7 |
| 31 | `camera_diffusion/op6/c4` | group_blur_y_accumulate | 1 | 0.159 | 0.7 |
| 32 | `halation/op4` | scatter_resolve | 1 | 0.153 | 0.7 |
| 33 | `camera_diffusion/op5/c8` | group_blur_x | 1 | 0.140 | 0.6 |
| 34 | `print_diffusion/op5/c0` | group_blur_x | 1 | 0.136 | 0.6 |
| 35 | `halation/op0` | clear | 2 | 0.135 | 0.6 |
| 36 | `camera_diffusion/op5/c0` | group_blur_x | 1 | 0.134 | 0.6 |
| 37 | `print_diffusion/op5/c4` | group_blur_x | 1 | 0.134 | 0.6 |
| 38 | `print_diffusion/op5/c6` | group_blur_x | 1 | 0.133 | 0.6 |
| 39 | `print_diffusion/op5/c2` | group_blur_x | 1 | 0.133 | 0.6 |
| 40 | `camera_diffusion/op5/c6` | group_blur_x | 1 | 0.131 | 0.6 |
| 41 | `camera_diffusion/op5/c4` | group_blur_x | 1 | 0.131 | 0.6 |
| 42 | `camera_diffusion/op5/c2` | group_blur_x | 1 | 0.131 | 0.6 |
| 43 | `core/film_exposure` | film_exposure | 1 | 0.122 | 0.6 |
| 44 | `grain/op10` | apply_controls | 1 | 0.120 | 0.6 |
| 45 | `dir/op5/c0` | tail_blur_y_accumulate | 1 | 0.118 | 0.5 |
| 46 | `dir/op4/c0` | tail_blur_x | 1 | 0.115 | 0.5 |
| 47 | `scanner_post/op8` | finalize | 1 | 0.114 | 0.5 |
| 48 | `dir/op6` | redevelop | 1 | 0.113 | 0.5 |
| 49 | `halation/op3/s2/c2` | blur_y_accumulate (bounce) | 1 | 0.110 | 0.5 |
| 50 | `halation/op3/s2/c1` | blur_y_accumulate (bounce) | 1 | 0.108 | 0.5 |
| 51 | `scanner_post/op3` | glare_apply | 1 | 0.107 | 0.5 |
| 52 | `camera_diffusion/op7/x2` | downsample | 2 | 0.104 | 0.5 |
| 53 | `halation/op5` | bounce_resolve_log | 1 | 0.101 | 0.5 |
| 54 | `halation/op3/s2/c0` | blur_y_accumulate (bounce) | 1 | 0.096 | 0.4 |
| 55 | `halation/op3/s1/c2` | blur_y_accumulate (scatter tail) | 1 | 0.096 | 0.4 |
| 56 | `print_diffusion/op3` | resolve | 1 | 0.096 | 0.4 |
| 57 | `halation/op3/s1/c1` | blur_y_accumulate (scatter tail) | 1 | 0.096 | 0.4 |
| 58 | `halation/op3/s1/c0` | blur_y_accumulate (scatter tail) | 1 | 0.095 | 0.4 |
| 59 | `halation/op1/s2/c2` | blur_x (bounce) | 1 | 0.094 | 0.4 |
| 60 | `halation/op1/s2/c1` | blur_x (bounce) | 1 | 0.092 | 0.4 |
| 61 | `camera_diffusion/op3` | resolve | 1 | 0.092 | 0.4 |
| 62 | `print_diffusion/op11/c13` | downsample_group_blur_x | 1 | 0.087 | 0.4 |
| 63 | `halation/op1/s2/c0` | blur_x (bounce) | 1 | 0.086 | 0.4 |
| 64 | `halation/op1/s1/c1` | blur_x (scatter tail) | 1 | 0.084 | 0.4 |
| 65 | `halation/op1/s1/c2` | blur_x (scatter tail) | 1 | 0.084 | 0.4 |
| 66 | `halation/op1/s1/c0` | blur_x (scatter tail) | 1 | 0.084 | 0.4 |
| 67 | `print_diffusion/op12/c13` | downsample_group_blur_y | 1 | 0.082 | 0.4 |
| 68 | `camera_diffusion/op11/c13` | downsample_group_blur_x | 1 | 0.080 | 0.4 |
| 69 | `core/curve_develop` | curve_develop | 1 | 0.080 | 0.4 |
| 70 | `camera_diffusion/op12/c13` | downsample_group_blur_y | 1 | 0.079 | 0.4 |
| 71 | `print_diffusion/op13/c13` | downsample_group_upsample_accumulate | 1 | 0.079 | 0.4 |
| 72 | `print_diffusion/op13/c15` | downsample_group_upsample_accumulate | 1 | 0.078 | 0.4 |
| 73 | `camera_diffusion/op13/c13` | downsample_group_upsample_accumulate | 1 | 0.076 | 0.3 |
| 74 | `grain/op5` | micro_blur_x | 1 | 0.072 | 0.3 |
| 75 | `grain/op8` | density_blur_x | 1 | 0.071 | 0.3 |
| 76 | `camera_diffusion/op8/c15` | downsample_blur_x | 1 | 0.070 | 0.3 |
| 77 | `camera_diffusion/op7/x8` | downsample | 1 | 0.070 | 0.3 |
| 78 | `camera_diffusion/op10/c15` | downsample_upsample_accumulate | 1 | 0.068 | 0.3 |
| 79 | `grain/op9` | density_blur_y | 1 | 0.066 | 0.3 |
| 80 | `print_diffusion/op7/x8` | downsample | 1 | 0.065 | 0.3 |
| 81 | `print_diffusion/op0` | clear | 1 | 0.063 | 0.3 |
| 82 | `scanner_post/op2` | glare_blur_y | 1 | 0.063 | 0.3 |
| 83 | `camera_diffusion/op9/c15` | downsample_blur_y | 1 | 0.063 | 0.3 |
| 84 | `camera_diffusion/op10/c16` | downsample_upsample_accumulate | 1 | 0.060 | 0.3 |
| 85 | `scanner_post/op1` | glare_blur_x | 1 | 0.060 | 0.3 |
| 86 | `print_scan/op3` | frame_constants | 1 | 0.060 | 0.3 |
| 87 | `scanner_post/op6` | unsharp_blur_x | 1 | 0.059 | 0.3 |
| 88 | `grain/op6` | micro_blur_y | 1 | 0.058 | 0.3 |
| 89 | `camera_diffusion/op0` | clear | 1 | 0.058 | 0.3 |
| 90 | `dir/op1` | blur_x | 1 | 0.057 | 0.3 |
| 91 | `camera_diffusion/op10/c17` | downsample_upsample_accumulate | 1 | 0.056 | 0.3 |
| 92 | `print_diffusion/op10/c17` | downsample_upsample_accumulate | 1 | 0.055 | 0.3 |
| 93 | `halation/op1/s0/c0` | blur_x (scatter core) | 1 | 0.055 | 0.3 |
| 94 | `scanner_post/op4` | scanner_blur_x | 1 | 0.054 | 0.3 |
| 95 | `scanner_post/op5` | scanner_blur_y | 1 | 0.053 | 0.2 |
| 96 | `print_diffusion/op7/x4` | downsample | 1 | 0.052 | 0.2 |
| 97 | `camera_diffusion/op7/x4` | downsample | 1 | 0.052 | 0.2 |
| 98 | `halation/op2/s0` | blur_y_store (scatter core) | 1 | 0.051 | 0.2 |
| 99 | `dir/op0` | correction_from_density | 1 | 0.051 | 0.2 |
| 100 | `print_diffusion/op7/x2` | downsample | 1 | 0.051 | 0.2 |
| 101 | `scanner_post/op7` | unsharp_blur_y | 1 | 0.050 | 0.2 |
| 102 | `dir/op2` | blur_y_store | 1 | 0.049 | 0.2 |
| 103 | `dir/op3` | tail_clear | 1 | 0.049 | 0.2 |
| 104 | `grain/op4` | micro_source | 1 | 0.041 | 0.2 |
| 105 | `print_diffusion/op11/c15` | downsample_group_blur_x | 1 | 0.030 | 0.1 |
| 106 | `scanner_post/op0` | glare_generate | 1 | 0.028 | 0.1 |
| 107 | `print_diffusion/op12/c15` | downsample_group_blur_y | 1 | 0.028 | 0.1 |
| 108 | `camera_diffusion/op8/c16` | downsample_blur_x | 1 | 0.020 | 0.1 |
| 109 | `camera_diffusion/op9/c16` | downsample_blur_y | 1 | 0.018 | 0.1 |
| 110 | `print_diffusion/op8/c17` | downsample_blur_x | 1 | 0.009 | 0.0 |
| 111 | `camera_diffusion/op9/c17` | downsample_blur_y | 1 | 0.008 | 0.0 |
| 112 | `print_diffusion/op9/c17` | downsample_blur_y | 1 | 0.008 | 0.0 |
| 113 | `camera_diffusion/op8/c17` | downsample_blur_x | 1 | 0.008 | 0.0 |

#### 1920x1080, all effects + grain synthesis, CPU-image (render) path

Median of 10 runs after 3 warm-up. GPU frame (first -> last timestamp): **3442.38 ms** (min 3411.30, max 3455.15). CPU path submit->fence 3442.61 ms.

Renderer buffers held (transientCachedBytes): 1131 MB.

| Effect group | GPU ms | % of frame |
|---|---:|---:|
| core (exposure + develop) | 0.19 | 0.0 |
| print/scan | 0.89 | 0.0 |
| halation | 2.36 | 0.1 |
| camera diffusion | 4.44 | 0.1 |
| print diffusion | 4.21 | 0.1 |
| DIR couplers | 2.06 | 0.1 |
| scanner post | 0.78 | 0.0 |
| grain | 3425.77 | 99.5 |
| I/O copies | 1.54 | 0.0 |
| (sum of group medians) | 3442.25 | 100.0 |

| # | Pass | What | calls | GPU ms | % of frame |
|---:|---|---|---:|---:|---:|
| 1 | `grain/op11` | synthesis_layers | 1 | 3417.831 | 99.3 |
| 2 | `grain/op3` | layer_blur_y | 1 | 3.582 | 0.1 |
| 3 | `grain/op2` | layer_blur_x | 1 | 3.527 | 0.1 |
| 4 | `io/readback_copy` | readback_copy | 1 | 0.893 | 0.0 |
| 5 | `io/source_upload` | source_upload | 1 | 0.645 | 0.0 |
| 6 | `dir/op4/c2` | tail_blur_x | 1 | 0.432 | 0.0 |
| 7 | `print_scan/op1` | print_raw | 1 | 0.417 | 0.0 |
| 8 | `print_scan/op2` | final_from_print_raw | 1 | 0.410 | 0.0 |
| 9 | `dir/op5/c2` | tail_blur_y_accumulate | 1 | 0.346 | 0.0 |
| 10 | `print_diffusion/op6/c10` | group_blur_y_accumulate | 1 | 0.340 | 0.0 |
| 11 | `camera_diffusion/op6/c10` | group_blur_y_accumulate | 1 | 0.316 | 0.0 |
| 12 | `grain/op12` | synthesis_resolve_density | 1 | 0.316 | 0.0 |
| 13 | `dir/op5/c1` | tail_blur_y_accumulate | 1 | 0.293 | 0.0 |
| 14 | `dir/op4/c1` | tail_blur_x | 1 | 0.254 | 0.0 |
| 15 | `print_diffusion/op5/c10` | group_blur_x | 1 | 0.251 | 0.0 |
| 16 | `print_diffusion/op6/c8` | group_blur_y_accumulate | 1 | 0.249 | 0.0 |
| 17 | `camera_diffusion/op6/c8` | group_blur_y_accumulate | 1 | 0.247 | 0.0 |
| 18 | `print_diffusion/op6/c6` | group_blur_y_accumulate | 1 | 0.240 | 0.0 |
| 19 | `camera_diffusion/op6/c0` | group_blur_y_accumulate | 1 | 0.239 | 0.0 |
| 20 | `print_diffusion/op6/c0` | group_blur_y_accumulate | 1 | 0.239 | 0.0 |
| 21 | `print_diffusion/op6/c2` | group_blur_y_accumulate | 1 | 0.239 | 0.0 |
| 22 | `camera_diffusion/op6/c2` | group_blur_y_accumulate | 1 | 0.238 | 0.0 |
| 23 | `camera_diffusion/op6/c6` | group_blur_y_accumulate | 1 | 0.238 | 0.0 |
| 24 | `print_diffusion/op6/c4` | group_blur_y_accumulate | 1 | 0.237 | 0.0 |
| 25 | `camera_diffusion/op6/c4` | group_blur_y_accumulate | 1 | 0.237 | 0.0 |
| 26 | `print_diffusion/op1/c12` | blur_x | 1 | 0.234 | 0.0 |
| 27 | `camera_diffusion/op5/c10` | group_blur_x | 1 | 0.228 | 0.0 |
| 28 | `halation/op4` | scatter_resolve | 1 | 0.222 | 0.0 |
| 29 | `print_diffusion/op2/c12` | blur_y_accumulate | 1 | 0.211 | 0.0 |
| 30 | `camera_diffusion/op1/c12` | blur_x | 1 | 0.211 | 0.0 |
| 31 | `print_diffusion/op5/c8` | group_blur_x | 1 | 0.203 | 0.0 |
| 32 | `print_diffusion/op5/c6` | group_blur_x | 1 | 0.203 | 0.0 |
| 33 | `camera_diffusion/op5/c6` | group_blur_x | 1 | 0.203 | 0.0 |
| 34 | `halation/op0` | clear | 2 | 0.201 | 0.0 |
| 35 | `camera_diffusion/op5/c8` | group_blur_x | 1 | 0.201 | 0.0 |
| 36 | `camera_diffusion/op5/c0` | group_blur_x | 1 | 0.201 | 0.0 |
| 37 | `camera_diffusion/op5/c4` | group_blur_x | 1 | 0.200 | 0.0 |
| 38 | `print_diffusion/op5/c0` | group_blur_x | 1 | 0.200 | 0.0 |
| 39 | `print_diffusion/op5/c4` | group_blur_x | 1 | 0.199 | 0.0 |
| 40 | `print_diffusion/op5/c2` | group_blur_x | 1 | 0.198 | 0.0 |
| 41 | `camera_diffusion/op5/c2` | group_blur_x | 1 | 0.197 | 0.0 |
| 42 | `camera_diffusion/op2/c12` | blur_y_accumulate | 1 | 0.196 | 0.0 |
| 43 | `scanner_post/op8` | finalize | 1 | 0.160 | 0.0 |
| 44 | `dir/op5/c0` | tail_blur_y_accumulate | 1 | 0.156 | 0.0 |
| 45 | `scanner_post/op3` | glare_apply | 1 | 0.154 | 0.0 |
| 46 | `dir/op6` | redevelop | 1 | 0.153 | 0.0 |
| 47 | `halation/op3/s2/c2` | blur_y_accumulate (bounce) | 1 | 0.152 | 0.0 |
| 48 | `halation/op5` | bounce_resolve_log | 1 | 0.151 | 0.0 |
| 49 | `camera_diffusion/op7/x2` | downsample | 2 | 0.150 | 0.0 |
| 50 | `halation/op3/s2/c1` | blur_y_accumulate (bounce) | 1 | 0.150 | 0.0 |
| 51 | `halation/op3/s2/c0` | blur_y_accumulate (bounce) | 1 | 0.142 | 0.0 |
| 52 | `halation/op3/s1/c2` | blur_y_accumulate (scatter tail) | 1 | 0.141 | 0.0 |
| 53 | `halation/op3/s1/c1` | blur_y_accumulate (scatter tail) | 1 | 0.140 | 0.0 |
| 54 | `halation/op3/s1/c0` | blur_y_accumulate (scatter tail) | 1 | 0.139 | 0.0 |
| 55 | `dir/op4/c0` | tail_blur_x | 1 | 0.135 | 0.0 |
| 56 | `camera_diffusion/op3` | resolve | 1 | 0.135 | 0.0 |
| 57 | `print_diffusion/op3` | resolve | 1 | 0.135 | 0.0 |
| 58 | `halation/op1/s2/c2` | blur_x (bounce) | 1 | 0.132 | 0.0 |
| 59 | `halation/op1/s2/c1` | blur_x (bounce) | 1 | 0.131 | 0.0 |
| 60 | `halation/op1/s2/c0` | blur_x (bounce) | 1 | 0.129 | 0.0 |
| 61 | `halation/op1/s1/c1` | blur_x (scatter tail) | 1 | 0.127 | 0.0 |
| 62 | `halation/op1/s1/c2` | blur_x (scatter tail) | 1 | 0.127 | 0.0 |
| 63 | `halation/op1/s1/c0` | blur_x (scatter tail) | 1 | 0.126 | 0.0 |
| 64 | `core/film_exposure` | film_exposure | 1 | 0.112 | 0.0 |
| 65 | `print_diffusion/op7/x8` | downsample | 1 | 0.104 | 0.0 |
| 66 | `camera_diffusion/op13/c13` | downsample_group_upsample_accumulate | 1 | 0.101 | 0.0 |
| 67 | `camera_diffusion/op7/x8` | downsample | 1 | 0.100 | 0.0 |
| 68 | `camera_diffusion/op10/c15` | downsample_upsample_accumulate | 1 | 0.100 | 0.0 |
| 69 | `print_diffusion/op13/c13` | downsample_group_upsample_accumulate | 1 | 0.100 | 0.0 |
| 70 | `print_diffusion/op13/c15` | downsample_group_upsample_accumulate | 1 | 0.094 | 0.0 |
| 71 | `print_diffusion/op0` | clear | 1 | 0.090 | 0.0 |
| 72 | `grain/op5` | micro_blur_x | 1 | 0.089 | 0.0 |
| 73 | `camera_diffusion/op10/c16` | downsample_upsample_accumulate | 1 | 0.084 | 0.0 |
| 74 | `print_diffusion/op11/c13` | downsample_group_blur_x | 1 | 0.083 | 0.0 |
| 75 | `core/curve_develop` | curve_develop | 1 | 0.082 | 0.0 |
| 76 | `halation/op1/s0/c0` | blur_x (scatter core) | 1 | 0.082 | 0.0 |
| 77 | `grain/op8` | density_blur_x | 1 | 0.082 | 0.0 |
| 78 | `print_diffusion/op12/c13` | downsample_group_blur_y | 1 | 0.080 | 0.0 |
| 79 | `dir/op1` | blur_x | 1 | 0.078 | 0.0 |
| 80 | `scanner_post/op6` | unsharp_blur_x | 1 | 0.078 | 0.0 |
| 81 | `print_diffusion/op7/x4` | downsample | 1 | 0.077 | 0.0 |
| 82 | `camera_diffusion/op0` | clear | 1 | 0.077 | 0.0 |
| 83 | `camera_diffusion/op11/c13` | downsample_group_blur_x | 1 | 0.077 | 0.0 |
| 84 | `camera_diffusion/op7/x4` | downsample | 1 | 0.076 | 0.0 |
| 85 | `grain/op9` | density_blur_y | 1 | 0.076 | 0.0 |
| 86 | `camera_diffusion/op12/c13` | downsample_group_blur_y | 1 | 0.075 | 0.0 |
| 87 | `scanner_post/op1` | glare_blur_x | 1 | 0.074 | 0.0 |
| 88 | `dir/op0` | correction_from_density | 1 | 0.073 | 0.0 |
| 89 | `scanner_post/op4` | scanner_blur_x | 1 | 0.072 | 0.0 |
| 90 | `scanner_post/op7` | unsharp_blur_y | 1 | 0.070 | 0.0 |
| 91 | `scanner_post/op2` | glare_blur_y | 1 | 0.070 | 0.0 |
| 92 | `scanner_post/op5` | scanner_blur_y | 1 | 0.069 | 0.0 |
| 93 | `grain/op13` | copy_density | 1 | 0.068 | 0.0 |
| 94 | `dir/op3` | tail_clear | 1 | 0.068 | 0.0 |
| 95 | `dir/op2` | blur_y_store | 1 | 0.068 | 0.0 |
| 96 | `camera_diffusion/op8/c15` | downsample_blur_x | 1 | 0.068 | 0.0 |
| 97 | `halation/op2/s0` | blur_y_store (scatter core) | 1 | 0.067 | 0.0 |
| 98 | `print_diffusion/op10/c17` | downsample_upsample_accumulate | 1 | 0.066 | 0.0 |
| 99 | `camera_diffusion/op10/c17` | downsample_upsample_accumulate | 1 | 0.066 | 0.0 |
| 100 | `print_diffusion/op7/x2` | downsample | 1 | 0.064 | 0.0 |
| 101 | `print_scan/op3` | frame_constants | 1 | 0.063 | 0.0 |
| 102 | `grain/op6` | micro_blur_y | 1 | 0.063 | 0.0 |
| 103 | `grain/op4` | micro_source | 1 | 0.061 | 0.0 |
| 104 | `camera_diffusion/op9/c15` | downsample_blur_y | 1 | 0.061 | 0.0 |
| 105 | `scanner_post/op0` | glare_generate | 1 | 0.037 | 0.0 |
| 106 | `print_diffusion/op11/c15` | downsample_group_blur_x | 1 | 0.031 | 0.0 |
| 107 | `print_diffusion/op12/c15` | downsample_group_blur_y | 1 | 0.027 | 0.0 |
| 108 | `camera_diffusion/op8/c16` | downsample_blur_x | 1 | 0.020 | 0.0 |
| 109 | `camera_diffusion/op9/c16` | downsample_blur_y | 1 | 0.018 | 0.0 |
| 110 | `print_diffusion/op8/c17` | downsample_blur_x | 1 | 0.008 | 0.0 |
| 111 | `print_diffusion/op9/c17` | downsample_blur_y | 1 | 0.008 | 0.0 |
| 112 | `camera_diffusion/op9/c17` | downsample_blur_y | 1 | 0.008 | 0.0 |
| 113 | `camera_diffusion/op8/c17` | downsample_blur_x | 1 | 0.008 | 0.0 |

#### 1920x1080, all effects + grain preview, CPU-image (render) path

Median of 10 runs after 3 warm-up. GPU frame (first -> last timestamp): **16.70 ms** (min 14.84, max 16.85). CPU path submit->fence 16.97 ms.

Renderer buffers held (transientCachedBytes): 925 MB.

| Effect group | GPU ms | % of frame |
|---|---:|---:|
| core (exposure + develop) | 0.19 | 1.1 |
| print/scan | 0.86 | 5.2 |
| halation | 2.36 | 14.1 |
| camera diffusion | 4.38 | 26.2 |
| print diffusion | 4.20 | 25.2 |
| DIR couplers | 2.03 | 12.1 |
| scanner post | 0.79 | 4.7 |
| grain | 0.17 | 1.0 |
| I/O copies | 1.54 | 9.2 |
| (sum of group medians) | 16.52 | 98.9 |

| # | Pass | What | calls | GPU ms | % of frame |
|---:|---|---|---:|---:|---:|
| 1 | `io/readback_copy` | readback_copy | 1 | 0.893 | 5.3 |
| 2 | `io/source_upload` | source_upload | 1 | 0.651 | 3.9 |
| 3 | `dir/op4/c2` | tail_blur_x | 1 | 0.429 | 2.6 |
| 4 | `print_scan/op1` | print_raw | 1 | 0.409 | 2.4 |
| 5 | `print_scan/op2` | final_from_print_raw | 1 | 0.392 | 2.3 |
| 6 | `dir/op5/c2` | tail_blur_y_accumulate | 1 | 0.342 | 2.0 |
| 7 | `print_diffusion/op6/c10` | group_blur_y_accumulate | 1 | 0.338 | 2.0 |
| 8 | `camera_diffusion/op6/c10` | group_blur_y_accumulate | 1 | 0.315 | 1.9 |
| 9 | `dir/op5/c1` | tail_blur_y_accumulate | 1 | 0.291 | 1.7 |
| 10 | `dir/op4/c1` | tail_blur_x | 1 | 0.251 | 1.5 |
| 11 | `print_diffusion/op6/c8` | group_blur_y_accumulate | 1 | 0.249 | 1.5 |
| 12 | `print_diffusion/op5/c10` | group_blur_x | 1 | 0.247 | 1.5 |
| 13 | `camera_diffusion/op6/c8` | group_blur_y_accumulate | 1 | 0.247 | 1.5 |
| 14 | `print_diffusion/op6/c6` | group_blur_y_accumulate | 1 | 0.240 | 1.4 |
| 15 | `camera_diffusion/op6/c0` | group_blur_y_accumulate | 1 | 0.240 | 1.4 |
| 16 | `print_diffusion/op6/c0` | group_blur_y_accumulate | 1 | 0.239 | 1.4 |
| 17 | `camera_diffusion/op6/c2` | group_blur_y_accumulate | 1 | 0.239 | 1.4 |
| 18 | `camera_diffusion/op6/c6` | group_blur_y_accumulate | 1 | 0.238 | 1.4 |
| 19 | `print_diffusion/op6/c2` | group_blur_y_accumulate | 1 | 0.238 | 1.4 |
| 20 | `camera_diffusion/op6/c4` | group_blur_y_accumulate | 1 | 0.238 | 1.4 |
| 21 | `print_diffusion/op6/c4` | group_blur_y_accumulate | 1 | 0.237 | 1.4 |
| 22 | `print_diffusion/op1/c12` | blur_x | 1 | 0.230 | 1.4 |
| 23 | `camera_diffusion/op5/c10` | group_blur_x | 1 | 0.224 | 1.3 |
| 24 | `halation/op4` | scatter_resolve | 1 | 0.222 | 1.3 |
| 25 | `print_diffusion/op2/c12` | blur_y_accumulate | 1 | 0.209 | 1.3 |
| 26 | `camera_diffusion/op1/c12` | blur_x | 1 | 0.209 | 1.3 |
| 27 | `camera_diffusion/op5/c6` | group_blur_x | 1 | 0.202 | 1.2 |
| 28 | `print_diffusion/op5/c8` | group_blur_x | 1 | 0.202 | 1.2 |
| 29 | `print_diffusion/op5/c6` | group_blur_x | 1 | 0.202 | 1.2 |
| 30 | `halation/op0` | clear | 2 | 0.201 | 1.2 |
| 31 | `print_diffusion/op5/c4` | group_blur_x | 1 | 0.200 | 1.2 |
| 32 | `print_diffusion/op5/c0` | group_blur_x | 1 | 0.200 | 1.2 |
| 33 | `camera_diffusion/op5/c0` | group_blur_x | 1 | 0.199 | 1.2 |
| 34 | `camera_diffusion/op5/c8` | group_blur_x | 1 | 0.199 | 1.2 |
| 35 | `camera_diffusion/op5/c4` | group_blur_x | 1 | 0.199 | 1.2 |
| 36 | `camera_diffusion/op5/c2` | group_blur_x | 1 | 0.197 | 1.2 |
| 37 | `print_diffusion/op5/c2` | group_blur_x | 1 | 0.197 | 1.2 |
| 38 | `camera_diffusion/op2/c12` | blur_y_accumulate | 1 | 0.196 | 1.2 |
| 39 | `grain/op0` | preview | 1 | 0.169 | 1.0 |
| 40 | `scanner_post/op8` | finalize | 1 | 0.159 | 1.0 |
| 41 | `scanner_post/op3` | glare_apply | 1 | 0.154 | 0.9 |
| 42 | `dir/op5/c0` | tail_blur_y_accumulate | 1 | 0.152 | 0.9 |
| 43 | `halation/op3/s2/c2` | blur_y_accumulate (bounce) | 1 | 0.151 | 0.9 |
| 44 | `dir/op6` | redevelop | 1 | 0.151 | 0.9 |
| 45 | `camera_diffusion/op7/x2` | downsample | 2 | 0.151 | 0.9 |
| 46 | `halation/op5` | bounce_resolve_log | 1 | 0.150 | 0.9 |
| 47 | `halation/op3/s2/c1` | blur_y_accumulate (bounce) | 1 | 0.150 | 0.9 |
| 48 | `halation/op3/s1/c2` | blur_y_accumulate (scatter tail) | 1 | 0.141 | 0.8 |
| 49 | `halation/op3/s2/c0` | blur_y_accumulate (bounce) | 1 | 0.141 | 0.8 |
| 50 | `print_diffusion/op3` | resolve | 1 | 0.141 | 0.8 |
| 51 | `halation/op3/s1/c1` | blur_y_accumulate (scatter tail) | 1 | 0.140 | 0.8 |
| 52 | `halation/op3/s1/c0` | blur_y_accumulate (scatter tail) | 1 | 0.139 | 0.8 |
| 53 | `camera_diffusion/op3` | resolve | 1 | 0.136 | 0.8 |
| 54 | `dir/op4/c0` | tail_blur_x | 1 | 0.133 | 0.8 |
| 55 | `halation/op1/s2/c2` | blur_x (bounce) | 1 | 0.132 | 0.8 |
| 56 | `halation/op1/s2/c1` | blur_x (bounce) | 1 | 0.131 | 0.8 |
| 57 | `halation/op1/s2/c0` | blur_x (bounce) | 1 | 0.129 | 0.8 |
| 58 | `halation/op1/s1/c1` | blur_x (scatter tail) | 1 | 0.127 | 0.8 |
| 59 | `halation/op1/s1/c2` | blur_x (scatter tail) | 1 | 0.127 | 0.8 |
| 60 | `halation/op1/s1/c0` | blur_x (scatter tail) | 1 | 0.126 | 0.8 |
| 61 | `core/film_exposure` | film_exposure | 1 | 0.111 | 0.7 |
| 62 | `print_diffusion/op7/x8` | downsample | 1 | 0.103 | 0.6 |
| 63 | `print_diffusion/op13/c13` | downsample_group_upsample_accumulate | 1 | 0.101 | 0.6 |
| 64 | `camera_diffusion/op13/c13` | downsample_group_upsample_accumulate | 1 | 0.101 | 0.6 |
| 65 | `camera_diffusion/op10/c15` | downsample_upsample_accumulate | 1 | 0.100 | 0.6 |
| 66 | `camera_diffusion/op7/x8` | downsample | 1 | 0.100 | 0.6 |
| 67 | `print_diffusion/op13/c15` | downsample_group_upsample_accumulate | 1 | 0.093 | 0.6 |
| 68 | `print_diffusion/op0` | clear | 1 | 0.091 | 0.5 |
| 69 | `camera_diffusion/op10/c16` | downsample_upsample_accumulate | 1 | 0.084 | 0.5 |
| 70 | `halation/op1/s0/c0` | blur_x (scatter core) | 1 | 0.082 | 0.5 |
| 71 | `print_diffusion/op11/c13` | downsample_group_blur_x | 1 | 0.082 | 0.5 |
| 72 | `core/curve_develop` | curve_develop | 1 | 0.081 | 0.5 |
| 73 | `print_diffusion/op12/c13` | downsample_group_blur_y | 1 | 0.080 | 0.5 |
| 74 | `camera_diffusion/op0` | clear | 1 | 0.078 | 0.5 |
| 75 | `scanner_post/op1` | glare_blur_x | 1 | 0.078 | 0.5 |
| 76 | `camera_diffusion/op7/x4` | downsample | 1 | 0.077 | 0.5 |
| 77 | `dir/op1` | blur_x | 1 | 0.076 | 0.5 |
| 78 | `print_diffusion/op7/x4` | downsample | 1 | 0.076 | 0.5 |
| 79 | `camera_diffusion/op11/c13` | downsample_group_blur_x | 1 | 0.076 | 0.5 |
| 80 | `camera_diffusion/op12/c13` | downsample_group_blur_y | 1 | 0.076 | 0.5 |
| 81 | `scanner_post/op6` | unsharp_blur_x | 1 | 0.076 | 0.5 |
| 82 | `dir/op0` | correction_from_density | 1 | 0.072 | 0.4 |
| 83 | `scanner_post/op5` | scanner_blur_y | 1 | 0.072 | 0.4 |
| 84 | `scanner_post/op2` | glare_blur_y | 1 | 0.070 | 0.4 |
| 85 | `halation/op2/s0` | blur_y_store (scatter core) | 1 | 0.068 | 0.4 |
| 86 | `scanner_post/op4` | scanner_blur_x | 1 | 0.068 | 0.4 |
| 87 | `scanner_post/op7` | unsharp_blur_y | 1 | 0.068 | 0.4 |
| 88 | `dir/op3` | tail_clear | 1 | 0.066 | 0.4 |
| 89 | `dir/op2` | blur_y_store | 1 | 0.066 | 0.4 |
| 90 | `camera_diffusion/op10/c17` | downsample_upsample_accumulate | 1 | 0.066 | 0.4 |
| 91 | `camera_diffusion/op8/c15` | downsample_blur_x | 1 | 0.066 | 0.4 |
| 92 | `print_diffusion/op10/c17` | downsample_upsample_accumulate | 1 | 0.066 | 0.4 |
| 93 | `print_diffusion/op7/x2` | downsample | 1 | 0.064 | 0.4 |
| 94 | `camera_diffusion/op9/c15` | downsample_blur_y | 1 | 0.059 | 0.4 |
| 95 | `print_scan/op3` | frame_constants | 1 | 0.059 | 0.4 |
| 96 | `scanner_post/op0` | glare_generate | 1 | 0.037 | 0.2 |
| 97 | `print_diffusion/op11/c15` | downsample_group_blur_x | 1 | 0.029 | 0.2 |
| 98 | `print_diffusion/op12/c15` | downsample_group_blur_y | 1 | 0.027 | 0.2 |
| 99 | `camera_diffusion/op8/c16` | downsample_blur_x | 1 | 0.020 | 0.1 |
| 100 | `camera_diffusion/op9/c16` | downsample_blur_y | 1 | 0.018 | 0.1 |
| 101 | `print_diffusion/op9/c17` | downsample_blur_y | 1 | 0.008 | 0.0 |
| 102 | `camera_diffusion/op8/c17` | downsample_blur_x | 1 | 0.008 | 0.0 |
| 103 | `camera_diffusion/op9/c17` | downsample_blur_y | 1 | 0.008 | 0.0 |
| 104 | `print_diffusion/op8/c17` | downsample_blur_x | 1 | 0.008 | 0.0 |
