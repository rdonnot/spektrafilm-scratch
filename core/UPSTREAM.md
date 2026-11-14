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
