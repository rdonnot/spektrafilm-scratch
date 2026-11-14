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
