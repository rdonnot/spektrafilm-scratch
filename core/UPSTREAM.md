# Vendored renderer: upstream and local changes

## Upstream

- Repository: the chaert-s/spektrafilm-ofx fork, local checkout at
  `D:\DEV\OFX\spektrafilm\OFX\SpektraFilm`
- Branch: `scratch-ui-fix`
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
