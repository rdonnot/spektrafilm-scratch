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

