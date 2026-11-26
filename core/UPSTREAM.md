# Vendored renderer: upstream and local changes

## Upstream

- Repository: [spektrafilm-ofx](https://github.com/chaert-s/spektrafilm-ofx) by Aedan Diez,
  directory `OFX/SpektraFilm`, taken from the fork
  [rdonnot/spektrafilm-ofx](https://github.com/rdonnot/spektrafilm-ofx)
- Branch: `scratch-ui-fix` (two SCRATCH UI fixes on top of upstream `86476af`)
- Commit: `95950a6` ("Scratch UI compatibility fix (v0.1.9-scratch.1)")
- Vendored files: `src/SpektraVulkanRenderer.cpp`, `src/SpektraVulkanRenderer.h`,
  `src/SpektraRenderer.h`, `src/SpektraParameters.h`, `src/SpektraProfileCurves.h`,
  `generated/*`, `shaders/vulkan/*.comp`.

## Local changes (SPA-EXT)

Every local change is wrapped in `// SPA-EXT begin` / `// SPA-EXT end`. The patch only
adds lines: no upstream line was edited or removed, so on an upstream sync copy the new
upstream files over and re-insert each block below at the same anchor (the anchor is the
upstream code right before/around the block). `grep -n "SPA-EXT begin"` lists them all.

Purpose: a "device I/O" mode for GL interop. A caller gets exportable device-local Vulkan
buffers (OPAQUE_WIN32) for input and output, imports them into GL, and renders with a GPU
-> GPU copy in and out: no host staging, no CPU copy, no CPU readback. The CPU path
(`VulkanRenderer::render`) is unchanged.

### `src/SpektraVulkanRenderer.h`

1. Before `class VulkanRenderer`: `DeviceIoBufferInfo`, `DeviceIoBuffers`,
   `DeviceIoSemaphores`, `DeviceRenderOptions`; free functions
   `setPreferredVulkanDeviceLuid()`, `autoExposurePreviewSize()`,
   `measureAutoExposureEvRgba()`.
2. In `class VulkanRenderer` (public, after `render()`): `ensureDeviceIoBuffers()`,
   `createDeviceIoSemaphores()`, `releaseDeviceIo()`, `renderDevice()`, `deviceIdentity()`.

### `src/SpektraVulkanRenderer.cpp`

1. Includes: `<vulkan/vulkan_win32.h>` after `<windows.h>`.
2. Before `struct VulkanSharedBackend`: the preferred-LUID globals and
   `spaPhysicalDeviceLuid()` (reads `VkPhysicalDeviceIDProperties::deviceLUID`).
3. `VulkanSharedBackend` members (after `transientBudgetBytes`): `externalMemoryWin32`,
   `externalSemaphoreWin32`, `luidValid`, `luid`, `selectionNote`.
4. `VulkanSharedBackend::selectPhysicalDevice()`, after enumerating devices: when a preferred
   LUID is set, pick the device with that LUID (wins over `SPEKTRAFILM_VULKAN_DEVICE_INDEX`
   and the type score); fail if none matches.
5. `VulkanSharedBackend::createLogicalDevice()`, before `vkCreateDevice`: enable
   `VK_KHR_external_memory_win32` and `VK_KHR_external_semaphore_win32` when the device
   offers them; record the device LUID.
6. `VulkanRenderer::Impl` members (after `hanatosSpectraData`): `SpaExportBuffer`,
   `spaInput`/`spaOutput`, size, the two exported semaphores, `spaDeviceIoActive`,
   `spaOptions`, helper declarations. These objects are deliberately outside the transient
   budget/eviction (GL holds imports of them).
7. `Impl::cleanup()`: `spaDestroyDeviceIo()` first.
8. `renderCoreBootstrap()`, staging allocation: in device mode check the exported buffers
   instead of allocating `sourceStaging` / `destinationStaging` (the upstream allocation
   code is wrapped in `else { ... }`, two blocks: open and close).
9. `renderCoreBootstrap()`, source copy: in device mode skip the CPU copy and use
   `spaOptions.autoExposureEv` when `params.autoExposure`.
10. `renderCoreBootstrap()`, command buffer: in device mode acquire both exported buffers from
    `VK_QUEUE_FAMILY_EXTERNAL` and `vkCmdCopyBuffer(spaInput -> coreFrame.source)` instead of
    the staging upload.
11. `renderCoreBootstrap()`, output: in device mode `vkCmdCopyBuffer(coreFrame.destination ->
    spaOutput)` and release both buffers to `VK_QUEUE_FAMILY_EXTERNAL` (instead of the copy
    into the readback staging buffers).
12. `renderCoreBootstrap()`, submit: optional wait/signal of the exported semaphores.
13. `renderCoreBootstrap()`, readback: skipped in device mode (two blocks: open and close).
14. Before `VulkanRenderer::VulkanRenderer()`: implementation of everything above
    (export buffer creation incl. dedicated-allocation detection, handle export,
    `renderDevice()` with the same lost-device recreation as `render()`).

### Per-pass GPU profiler (second patch, 2026-11-14)

Opt-in Vulkan timestamps around every dispatch and copy of `renderCoreBootstrap()`, for the
optimisation work (tool: `SpektraBridgeHarness --profile`, results: `docs/PROFILE_BASELINE.md`).
Off by default: no query pool exists and no timestamp is recorded, the only cost is one
`if (!active)` per dispatch on the CPU. Turned on by `SPEKTRAFILM_GPU_PROFILE=1` (read once per
process) or `VulkanRenderer::setGpuProfiling(true)`. It does not change the output (the gate
checks profiled renders against unprofiled ones bit for bit).

`src/SpektraVulkanRenderer.h`

15. In `class VulkanRenderer` (public, after the device I/O block): `setGpuProfiling()`,
    `gpuProfiling()`.

`src/SpektraVulkanRenderer.cpp`

16. `VulkanRenderer::Impl` members (after the device I/O block): `SpaGpuProfiler` (query pool of
    1024 timestamps, marks), `spaProfileOverride`, `spaProfileBegin/Mark/MarkNamed/Collect/Destroy`
    (defined in the class). Support check: the compute queue family's `timestampValidBits` and
    `limits.timestampPeriod`; results are masked to the valid bits.
17. `Impl::cleanup()`: `spaProfileDestroy()` after the device I/O cleanup.
18. `renderCoreBootstrap()`, right after `vkBeginCommandBuffer`: `spaProfileBegin()` (reset pool,
    first timestamp).
19. `renderCoreBootstrap()`, one mark after each `vkCmdDispatch` / `vkCmdCopyBuffer`: in the
    lambdas `dispatchHalation`, `dispatchHalation1D`, `dispatchDiffusion`,
    `dispatchDiffusionActiveSized`, `dispatchDiffusionSized`, `dispatchDir`, `dispatchGrain`,
    `dispatchScannerPost`; after the film exposure, curve develop, print-scan frame constants,
    print raw and final print-scan dispatches; after the staging upload, format convert and
    readback copies; and (inside the existing device I/O blocks 10 and 11) after the device
    input/output copies. Timestamps are `BOTTOM_OF_PIPE`, so a mark measures its dispatch plus
    the barrier in front of it.
20. `renderCoreBootstrap()`, end (after the static pass list): `spaProfileCollect()` reads the
    queries and replaces `diagnostics.passes` with the measured passes (`gpuMs`,
    `gpuTimeAvailable`), sets `gpuCommandBufferMs` (first -> last timestamp),
    `passGpuTimingEnabled/Available` and `passTimingMode = "vulkan-timestamps"`.
21. Before `VulkanRenderer::VulkanRenderer()`: `setGpuProfiling()` / `gpuProfiling()`.

Pass names are `effect/op<id>[/s<sigma>][/c<component>|/x<scale>]`: effect is `core`,
`print_scan`, `halation`, `camera_diffusion`, `print_diffusion` (the diffusion pipeline with
descriptor set 2), `dir`, `scanner_post`, `grain` or `io`; `op<id>` is the shader operation
(`k<Effect>Op*` constant, i.e. push constant `_pad0`); `s` the halation sigma mode, `c` the
component (diffusion component, halation/DIR tail component), `x` the diffusion downsample
scale. Core passes are `core/film_exposure`, `core/curve_develop`; copies `io/source_upload`,
`io/device_input_copy`, `io/device_output_copy`, `io/format_convert`, `io/readback_copy`.
When you add a dispatch, add a mark after it with a stable name, or its time is billed to the
next pass.

Not profiled: the tiled path's halation-boost milestone (separate command buffer) and
`renderCopyValidation`.

## Frozen baseline (`core_baseline/`)

`core_baseline/src` and `core_baseline/shaders` are a copy of `core/src` and `core/shaders`
taken on 2026-11-14 right after the profiler patch (upstream `95950a6` + device I/O + GPU
profiler, no render change), before any optimisation. It builds the separate
`SpektraReferenceDump` tool that writes the golden references for the quality gate
(`docs/QUALITY_GATE.md`). Never edit it; `core/generated/` is shared (not copied).

### Not touched, on purpose

- The tiled path (`renderTiledBootstrap`) and its halation-boost milestone
  (`computeHalationBoostMilestone`, which also uploads through `sourceStaging`): the
  milestone only runs when `activeTileContext.enabled` (tiled rendering). `renderDevice()`
  always calls the legacy full-frame `renderCoreBootstrap()` directly and rejects a tile
  context, so the milestone never runs in device mode. Full-frame halation boost uses the
  on-GPU local reduction and works in device mode.
- `renderCopyValidation` (`SPEKTRAFILM_VULKAN_COPY_PASS`): CPU path only.

## Verification

`tests/BridgeHarness.cpp` renders the same half-float pixels through the GL bridge
(device mode) and through the unchanged CPU path; at 1080p, UHD and 1001x517, core and the
full pipeline, with and without auto exposure, the outputs are bit-identical (max abs
diff 0) and the auto-exposure EV matches exactly.

## Diffusion / DIR optimisation (2026-11-14, branch `opt-diffusion`)

Speed-only changes to the camera/print diffusion and DIR coupler passes; the look is the
reference look (gate: `camera_diffusion`, `print_diffusion`, `dir` cases). Blocks are marked
`// SPA-EXT begin` / `// SPA-EXT end` in `src/SpektraVulkanRenderer.cpp`.

1. `Impl::Impl()`, after the upstream `SPEKTRAFILM_VULKAN_DIFFUSION_GROUP_SIZE` parse: default
   group size 4 instead of 2 when the env var is unset (exact: same per-pixel fp32 order, fewer
   passes). Only the legacy diffusion path uses the group size.

2. New shaders `shaders/vulkan/SpektraDiffusionFast.comp` and `SpektraDirFast.comp` (new files,
   no upstream counterpart; one pipeline per op via specialisation constant 0). Same look as
   `SpektraDiffusion.comp` / `SpektraDir.comp`, exact up to float reordering:
   - diffusion: one box-pyramid pass (s=2/4/8 averages, bit-exact with the legacy downsample),
     per level an X pass of all its components from a shared row strip and a register-blocked Y
     pass writing one weighted rgb sum per level; at full resolution X/Y passes in chunks of
     `SPEKTRAFILM_VULKAN_DIFFUSION_CHUNK` (default 4) components (packed rgb planes, partial sums
     in the destination), the last Y pass adds the bilinear level sums (the legacy upsample is
     linear) and resolves; the camera raw-to-log pass is fused into it when halation is off;
   - DIR: X pass computes the correction from density on the fly and blurs the base and the three
     tail sigmas from one strip; Y pass sums the four planes (coefficients folded into the weights,
     legacy order: base, tails 0..2) into the output buffer; a separate in-place redevelop op
     (kept out of the blur kernel: it cost registers/occupancy there); without DIR blur, one pass
     (correction + redevelop, bit-exact).
   - Shared arrays are sized by the op specialisation constant, so a pipeline only reserves the
     shared memory of its own op (the X strip cost the Y/redevelop pipelines occupancy).
   - Opt-in, NOT the reference look: `SPEKTRAFILM_VULKAN_DIR_TAIL=pyramid2|pyramid4|pyramid`
     puts the DIR tail sigmas on the box pyramid (max level s=2/4/8) with the
     variance-compensated level sigma `sqrt(sigma^2 - (s^2 - 1) / 4) / s` and radius
     `ceil(min(ceil(3 sigma), 256) / s)`, run through the diffusion pipelines (DIR set 1:
     correction A in the output buffer as the source, `kFlagNoResolve` final pass writes the
     summed correction back) followed by the in-place redevelop. Default `exact`.
   Weight tables (normalised, legacy radius and exp-ratio recurrence) are built on the CPU.
   `SPEKTRAFILM_VULKAN_BLUR_IMPL=legacy` selects the legacy passes (flag shared with the
   halation/scanner-post work, read by `spaDiffusionDirLegacyBlur()`).
3. `src/SpektraVulkanRenderer.cpp` blocks:
   - after `makeDirCorrectedDensityCurves()`: `spaDiffusionDirLegacyBlur()`, table structs
     (`SpaBlurEntryGpu`, `SpaBlurTablesGpu`, std430 mirror of the shaders), `SpaBlurPlan`,
     `spaAppendGaussianWeights()`, `spaBuildLevelPlan()`, `buildSpaDiffusionPlan()`,
     `buildSpaDirPyramidPlan()`, `buildSpaDirPlan()`;
   - `VulkanSharedBackend`: members (after the device I/O block), `spaCreateOpPipeline()`,
     `spaCreateBlurFastPipelines()` / `spaDestroyBlurFastPipelines()` (after
     `createComputePipeline()`), the create call before the final `return` of
     `createCorePipelines()` (optional: a failure leaves the legacy path), the destroy call in
     `cleanup()` before the core pipeline layout;
   - `CoreFrameResources`: `spaBlurPlanes` (shared by diffusion and DIR), `spaDiffusionPyramid`,
     `spaDiffusionLevelSums`, three table buffers; counted in `transientAllocationBytes()` and
     destroyed in `destroyCoreFrameResources()`;
   - `renderCoreBootstrap()`: plans after `halationPassEnabled`; allocation (fast buffers, legacy
     diffusion temporaries wrapped in `if (!spaDiffusionFast) { ... }`, DIR A/B/C skipped via an
     `if (spaDirFast) {...} else` in front of the upstream allocation); table uploads (inside and
     after the DIR upload block); descriptor infos redirected to the fast buffers (after the
     diffusion downsample infos and after the DIR correction infos) and a second
     `vkUpdateDescriptorSets` for bindings 7/8 right after the main one; `spaDispatchBlurStep`
     after the `dispatchDir` lambda; the camera, print and DIR sequences wrapped in
     `if (fast) {...} else {legacy}` (two blocks each, open and close; the raw-to-log dispatch gets
     an `if (!spaDiffusionFast)` prefix).
   Profiler pass names: diffusion `op14` pyramid, `op15` blur_x, `op16` blur_y; DIR `op7` blur_x,
   `op8` blur_y, `op9` direct, `op10` redevelop, `op11` correction (pyramid tail, whose diffusion-
   pipeline passes show as `dir/op14-16`); `c` = table entry. `tests/SpektraTestCases.h` names them.
   Not updated: the static pass list / `diagnostics.passCount` estimate (only used when the GPU
   profiler is off) still describes the legacy passes.

Env switches (all read per render): `SPEKTRAFILM_VULKAN_BLUR_IMPL=legacy` (legacy passes),
`SPEKTRAFILM_VULKAN_DIFFUSION_CHUNK=1..4` (full-resolution components per pass, default 4; the
shader holds at most 4: 6 measured 0.3 ms faster per instance at UHD for +190 MB),
`SPEKTRAFILM_VULKAN_DIR_TAIL=exact|pyramid2|pyramid4|pyramid`.

Test helper: `SpektraBridgeHarness --profile ... --compare-env NAME=VALUE` renders the profile
configuration on the CPU path with the current environment and with NAME=VALUE and prints max abs
(and where), mean abs and PSNR.

Verification (2026-11-14, RTX 5080 Laptop, driver 595.79):

- Full gate: 62 of 62 checks PASS. `camera_diffusion` max abs 1.24e-4 / 137.6 dB,
  `print_diffusion` 2.47e-5 / 146.7 dB, `dir` 3.95e-4 / 130.6 dB (worst of synthetic/portrait,
  t0/t1); `all_production` <= 4.3e-4, >= 127.6 dB; `uhd_all_production` 3.46e-3 (0.88/255),
  122.6 dB; `all_synthesis` passes on grain stats (hp std ratio 1.0000, spectrum 0.0 %, blurred
  >= 101.8 dB) with a local max abs up to 0.27: grain synthesis turns 1e-7 input differences into
  individual grain flips; every case without grain synthesis passes the deterministic rule.
- vs `SPEKTRAFILM_VULKAN_BLUR_IMPL=legacy` (harness synthetic plate, CPU path): 3843x2157
  camera diffusion 140.3 dB, print diffusion 130.2 dB, DIR 123.8 dB (max abs 1.1e-3 at an
  interior near-black pixel); same with `SPEKTRAFILM_VULKAN_TILE_MODE=tiled`; DIR without
  blur bit-exact, DIR without tail 133 dB.
- GPU ms (bridge, all effects + production grain), legacy group size 2 -> fast:
  UHD frame 92.1 -> 67.4, camera diffusion 14.2 -> 6.6, print diffusion 14.9 -> 6.6,
  DIR 14.3 -> 5.0; HD frame 21.3 -> 16.8, camera 3.8 -> 2.1, print 3.7 -> 2.1, DIR 2.1 -> 0.8.
- VRAM (transientCachedBytes, UHD all effects): 4271 -> 3796 MB. Diffusion + DIR temporaries:
  legacy 2 vec4 temp planes + accumulator + 5 half-size vec4 downsample planes + DIR A/B/C
  (918 MiB) -> 4 packed rgb planes shared by diffusion and DIR + pyramid + level sums (442 MiB).


## Halation / scanner post optimisation (2026-11-14, branch opt-halation)

Fused halation and scanner-post passes plus a parallel halation-boost maximum
(`docs/plans/BLUR_EFFECTS_PLAN.md` items 4, 5, the boost part of 7, and 6 for the new
kernels). `SPEKTRAFILM_VULKAN_BLUR_IMPL=legacy` (read per render by `spaBlurImplLegacy()`,
shared with the diffusion work) keeps every upstream pass; the upstream code paths are
unchanged and still used automatically when a fused kernel does not apply (see limits).

What runs instead of the upstream passes:

- **Halation scatter** (core + 3 tails + `ScatterResolve`, 11 passes): one pass, op 10
  `kOpFusedScatter`, a 32x16 tile; the raw tile + apron sits in shared memory at clamped
  coordinates, per kernel an X blur of the rows the Y blur reads (register ring, below) into a
  shared X intermediate, then the Y blur; resolve in place. When the bounce is off it also
  writes the log10 raw (`RawToLog`).
- **Halation bounce** (clear, 3 x (X, Y accumulate), `BounceResolveLog`, 8 passes): op 11
  `kOpFusedBounceX` (2 rows x 512 px per workgroup, row strip in shared memory, the 3 sigmas
  into 3 rgb planes in raw A, 8-pixel blocks) and op 12 `kOpFusedBounceY` (8 columns x 256
  rows, column strip per component and channel in shared memory, weights 0.5^k/1.75,
  resolve, log10). Channels with zero bounce strength are neither written nor blurred in Y
  (raw + 0 * x = raw).
- **Halation boost max** (`BoostMax` 256-px serial chunks + 1-thread `BoostReduceMax`): op 13
  (grid-stride read, workgroup tree max, `atomicMax` on the float bits of max(0, max3(rgb)),
  word zeroed by `vkCmdFillBuffer`) and op 14 (the `BoostReduceMax` formula from that max).
  Bit-exact: for non-negative floats the bit order is the value order. The tiled-path
  milestone (`computeHalationBoostMilestone`) still uses the upstream ops.
- **Scanner post** (9 passes): one pass, op 9 `kOpFusedScannerPost`, a 32x16 tile: glare noise
  -> glare blur X/Y -> apply -> scanner blur X/Y -> unsharp blur X/Y -> finalize, every stage
  in shared memory, only at in-image pixels of its region and read back at clamped
  coordinates (out-of-image taps see the clamped pixel's value; the glare hash runs on
  `absolutePixel` of in-image pixels only). Writes the destination directly; alpha = the
  scanner-blurred alpha as upstream.

Exactness: every blur repeats the upstream `gaussianSampleX/Y` arithmetic tap for tap (same
radius `min(ceil(3 sigma), 256)` from the max channel, same weight recurrence or the same
`exp` per tap, center + sum of (left + right) * w in offset order, same renormalisation).
The **register ring** (`SPA_RING_BLUR4/8`) computes 4 or 8 consecutive outputs per thread:
per offset it loads one new value into each of two rings (slot = position mod N), so it
needs no register moves and all indices are constants; the per-output sum order is
unchanged. Gate: scanner post bit-exact; halation max abs 3.6e-6 (float contraction).

Specialisation (plan item 6): each fused op is its own pipeline from the upstream module,
created with `constant_id` 0 = op, 1/2 = workgroup size, 3/4 = length of the shared float /
uint arrays. The upstream pipelines keep the defaults (op 0xffffffff, 32x8, 1-element shared
arrays), so they get no shared memory or code from the fused kernels (checked with
`VK_KHR_pipeline_executable_properties`: 40 registers as before). A fixed-size shared
array in the module would be allocated in every pipeline of the module (NVIDIA does not drop
it), which first cost the upstream halation passes 2x. The upstream ops were not specialised
per op: they already run at 40 registers.

Limits (beyond them the upstream passes run for that effect; bounds use the shader's sigma
formulas with a margin): scatter radius <= 12 px (UHD default 9), bounce radius <= 88 px
(UHD default 38, 8K 76), scanner post radii <= 16 and the shared layout <= 8448 floats (UHD
default glare/scanner/unsharp radii 4/2/3; 8K falls back).

Memory: halation no longer allocates raw B / C (raw A grows to 9 floats/px for the planes,
raw D only when the bounce follows the scatter); scanner post no longer allocates B, C,
glare A, glare B. UHD: halation 664 -> 564 MB (-100 MB; the planes are 2.25 frames),
scanner post -531 MB.

### `src/SpektraVulkanRenderer.cpp` (blocks in file order)

22. After `envFlagEnabledOrDefaultAny()`: `spaBlurImplLegacy()`.
23. `VulkanSharedBackend` members after `grainPipeline`: `kSpaHalationFusedFirstOp`,
    `kSpaHalationFusedCount`, `spaHalationFusedPipelines[5]`, `spaScannerPostFusedPipeline`.
24. `VulkanSharedBackend` constructor, after the `createCorePipelines()` check:
    `spaCreateFusedPipelines()` (failure leaves VK_NULL_HANDLE = upstream passes).
25. After `createComputePipeline()`: `spaCreateSpecializedPipeline()`,
    `spaCreateFusedPipelines()` (op, workgroup size and shared sizes per pipeline; the sizes
    are the `k*SharedFloats` constants of the shaders), `spaDestroyFusedPipelines()`.
26. `VulkanSharedBackend::cleanup()`: `spaDestroyFusedPipelines()` before the upstream
    pipelines.
27. `renderCoreBootstrap()`, after `halationPassEnabled`: `spaHalationFused`,
    `spaHalationBoostParallel`, `spaScannerPostFused` (radius / shared-memory checks),
    `spaBouncePlanesByteCount`.
28. Allocation: `if (spaHalationFused) { ... } else` in front of the upstream halation
    allocation; `if (spaScannerPostFused) { ... } else {` ... `}` around the upstream scanner
    post and print glare allocations (two blocks).
29. After `halationLogRawBufferInfo`: `spaBouncePlanesBufferInfo` (raw A, planes size).
30. Scanner post descriptor sets: `if (spaScannerPostFused) { set 8 } else` in front of the
    upstream writes.
31. Halation descriptor sets: after the upstream set 11, set 11 rewritten for the parallel
    boost (bits in binding 2); `if (spaHalationFused) { sets 0, 7, 8 } else {` ... `}`
    around the upstream sets 0-9 (two blocks).
32. After `dispatchHalation1D`: `spaDispatchHalationFused`, `spaActiveGroups`.
33. Boost: `if (local reduction && spaHalationBoostParallel) { fill, op 13, op 14 } else` in
    front of the upstream `BoostMax` / `BoostReduceMax` dispatches.
34. Halation: `if (spaHalationFused) { op 10, 11, 12 } else {` ... `}` around the upstream
    scatter/bounce dispatches (two blocks).
35. Scanner post: `if (spaScannerPostFused) { op 9 } else {` ... `}` around the upstream
    dispatches (two blocks).

### `shaders/vulkan/SpektraHalation.comp`

36. After `#version`: `GL_EXT_control_flow_attributes` (`[[unroll]]`).
37. Before `main()`: the fused kernels (spec constants, `float`/`uint` views of bindings 1
    and 2, ring macros, scatter, bounce X/Y, boost max/info).
38. Start of `main()`: dispatch on `kSpecOperation`.

### `shaders/vulkan/SpektraScannerPost.comp`

39. Before `main()`: the fused kernel. 40. Start of `main()`: dispatch on `kSpecOperation`.

Outside `core/`: `tests/SpektraTestCases.h` names ops 10-14 / 9 for the profiler and adds
the gate case `halation_boost` (its references are not in the first reference set; they come
from the baseline `SpektraReferenceDump --cases halation_boost`).

## Grain optimisation (2026-11-14, branch opt-grain)

Speed and VRAM work on the grain passes (plan: `docs/plans/GRAIN_PLAN.md`), checked with the
quality gate against the original renderer. Every block is marked `// SPA-EXT begin` /
`// SPA-EXT end` (in the shader too); unlike the earlier patches these blocks also replace
upstream lines, so on an upstream sync re-apply them by hand at the same places.
The legacy multi-pass grain chain stays selectable with `SPEKTRAFILM_VULKAN_GRAIN_IMPL=legacy`
(read once per process) for A/B.

### `shaders/vulkan/SpektraGrain.comp`

- Step 0: the 9-component layer buffers (`grainLayerA/B`) are component-planar,
  `layerIndex(pixel, c) = c * width * height + pixel`, instead of `pixel * 9 + c` (coalesced
  accesses; bit-exact). Touches `sampleLayerA/B`, `resolveGrainSynthesisDensity`, and the
  op 1 / 7 / 11 / 2 / 3 writes and reads in `main()`.
- Step 1: ops 7 (resolve density) and 12 (synthesis resolve) multiply by the micro structure
  buffer only when frame int 29 (`kFrameIntGrainMicroMode`) is 1 (ops 4-6 ran).
- Steps 2/3 (block before `main()`): `kOpProductionFused` 14, `kOpDensityTile` 15,
  `kOpProductionFusedTile` 16, helpers `interpDensityLayers3`, `productionLayerFromInterp`,
  `productionComponents`, `microStructureInline`, `resolveProductionLayers`, `productionFused`,
  `productionFusedTile`, `densityTile`; frame ints 29 (micro mode: 0 none, 1 buffer, 2 inline) and
  30 (layer tile apron); a `shared float grainShared[kGrainSharedFloats]` sized by specialisation
  constant 0 (1 in the plain grain pipeline). At the top of `main()` the two tile ops run before the
  per-thread bounds checks (they use `barrier()`); op 14 is dispatched next to op 1.

### `src/SpektraVulkanRenderer.cpp` (grain optimisation)

1. After `kVulkanGrainSpatialRadiusPx`: op ids 14-16, tile limits (layer R <= 4, density r <= 8),
   shared sizes of the two tile pipelines, frame int indices 29/30.
2. `kCoreFrameIntCount` 29 -> 31.
3. `VulkanSharedBackend`: `grainLayerTilePipeline`, `grainDensityTilePipeline` members,
   `createComputePipelineSpecU32()` (pipeline with specialisation constant 0), created after
   `grainPipeline` in `createCorePipelines()`, destroyed next to it; `VulkanRenderer::Impl` copies
   them like the other pipelines (members, reset, `bindBackend` copy).
4. Before `resolvedEnlargerScale()`: `spaGrainLegacyImpl()` (env `SPEKTRAFILM_VULKAN_GRAIN_IMPL`),
   `SpaGrainPlan` and `spaMakeGrainPlan()`: CPU replica of `grainLayerBlurSigma()` for the 9
   components (skip ops 2/3 when every sigma <= 1e-4 or its neighbour weight exp(-0.5/sigma^2)
   < 1e-3; `SPEKTRAFILM_VULKAN_GRAIN_SKIP_NEGLIGIBLE_BLUR=0` keeps them), micro structure gates
   (ops 4-6 only when the micro noise is on), which fused ops apply, which buffers are needed.
5. `renderCoreBootstrap()`, scratch allocation: the `grainMicroA/B` + `grainLayerA/B` allocation is
   replaced by the plan-driven one; buffers the plan does not use are freed.
6. `renderCoreBootstrap()`, frame ints: 29 and 30 from the plan.
7. `renderCoreBootstrap()`, grain dispatch: a `dispatchGrainSpa` lambda (pipeline + `_pad1`) and a
   new `else if (!spaGrain.legacy && (production || synthesis))` branch with the planned sequence
   before the original production/synthesis branches (which now only run in legacy mode).

### Tests

- `tests/GrainCompare.cpp` (`SpektraGrainCompare`, CMake block before the params check): renders one
  grain configuration (display or film-density output, optional grain parameter overrides) for
  pixel A/B of `SPEKTRAFILM_VULKAN_GRAIN_IMPL=legacy` against the current path.
- Step 4 (shader): `storeGrainComponentConstants` / `productionLayerFromShared`: the 9 components'
  constants (layer fraction, density min, safe density max, safe particle count, their ratio, cell
  size) are computed once per work group by threads 0-8 with the same expressions and read from
  shared memory; `productionFusedShared` (op 14, now run at the top of `main()` because of the
  barrier) and op 16 use them. `interp + fraction * densityMin` stays one expression so the
  compiler contracts it the same way as upstream (bit-exact).
- Step 4 (renderer): a third specialised pipeline `grainFusedPipeline` (54 shared floats) for op 14
  (constant `kSpaGrainFusedSharedFloats`, created/destroyed/copied like the tile pipelines).
- Step 5 (renderer, allocation block): with preview grain or no grain the `grainLayerA/B` and
  `grainMicroA/B` buffers are freed (upstream kept them cached after a production / synthesis frame).
- Step 6 (block before `main()`): `kOpSynthesisLayersFast` 17, `synthesisCachedDensity` (one-pixel
  cache of the cell density in private globals), `synthesisCellSeedFromX`, `synthesisSamplePoint`,
  `synthesisIndicatorCached`, `synthesisLayerFast` with specialisation constant 1
  (`kSynthesisPathMode`: 0 per-sample loop, 1 shared cells); op 17 is handled at the top of
  `main()` (32x8 tiles in interleaved phases: `_pad2` = stride << 16 | first phase, `_pad1` =
  phase count << 9 | component mask).
  Same output as op 11 (every sample point, cell range, distance test, seed and grain is the same
  expression; the coverage is an "any", so the cell order does not matter).
  Note: with both paths live in one pipeline (a runtime switch) the NVIDIA 595.79 driver computed
  a wrong coverage from glslc's unoptimised SPIR-V (`glslc -O` fixed it; the cause was not
  isolated), hence one pipeline per path.

### `src/SpektraVulkanRenderer.cpp` (step 6)

8. `createComputePipelineSpecU32()` takes an optional specialisation constant 1;
   `grainSynthesisSamplePipeline` / `grainSynthesisUnionPipeline` (constant 1 = 0 / 1), created,
   destroyed and copied like the other grain pipelines.
9. `spaSynthesisUnionMask()` (next to `spaMakeGrainPlan()`): per component, shared cells when the
   cost model says it is cheaper (double replica of `makeGrainSynthesisEval`; a speed decision
   only), `SpaGrainPlan::synthesisUnionMask`; `SPEKTRAFILM_VULKAN_GRAIN_SYNTHESIS_UNION_MASK`
   overrides it.
10. Grain synthesis dispatch (in the step 1 branch): op 17 instead of op 11 (depth 3 when not
    layered) and the TDR guard: the command buffer recorded so far is submitted (fence wait), then
    op 17 runs over P interleaved phases of the 32x8 tiles (the first submit is one phase of ~16K
    pixels at 48 samples), several phases per submit (one dispatch per path) sized from the
    slowest phase measured so far
    for `SPEKTRAFILM_VULKAN_GRAIN_SYNTHESIS_CHUNK_MS` (default 100 ms), each submit followed by a
    fence wait, then the command buffer is reset and recording goes on. `spaGrainInputWaitDone`:
    the device I/O input semaphore is waited on by the first of these submits, and the final
    submit (device I/O block 12) skips it then. `SPEKTRAFILM_VULKAN_GRAIN_LOG=1` prints the number
    of submits and the longest one.
- Step 6b: when the dye-cloud blur is skipped, op 17 accumulates `max(layer, 0)` per channel into
  the density buffer in layer order (frame int 31, `kFrameIntGrainSynthesisAccumulate`; one
  dispatch per layer, barrier between) and op 12 (`resolveGrainSynthesisDensity`) reads that sum,
  so grain synthesis needs no 9-component layer buffer either (renderer: `kCoreFrameIntCount` 32,
  `SpaGrainPlan::synthesisAccumulate`, frame int 31, per-layer dispatch loop).
