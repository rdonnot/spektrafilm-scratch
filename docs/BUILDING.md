# Building SpektraFilm for SCRATCH

## Needs

- Visual Studio 2022, CMake 3.20 or later, and the Vulkan SDK (for `glslc`).
- `SPA.h` and `SpaSuites.h` from the SCRATCH SDK (Assimilate). They are not in this repository.
  Copy them next to `CMakeLists.txt`, or configure with `-DSPA_INCLUDE_DIR=<folder>`.

## Build, install, package

```bat
build.bat --release                      :: -> build\Release\SpektraFilm.spa
python -I tools\scratch.py install       :: closes SCRATCH (REST shutdown), installs, restarts
python -I tools\package_release.py       :: -> dist\SpektraFilm-SPA-<version>-win64.zip
```

`cmake --install` copies to `C:\ProgramData\Assimilator\plugin64\SpektraFilm`. To change the
destination, configure with `-DSCRATCH_PLUGIN_DIR=...`. The release version comes from
`project(SpektraFilmSpa VERSION ...)` in `CMakeLists.txt`.

The node GUID `aa0636a8-01aa-433d-a099-e65c82efd21c` and the `sf_*` control ids must never
change, because projects store them.

## How it works

The OFX plugin gets CPU images from SCRATCH, so each frame goes GPU -> CPU -> Vulkan -> CPU ->
GPU. This plugin shares GPU memory between SCRATCH's OpenGL textures and Vulkan buffers
(`GL_EXT_memory_object_win32` / `VK_KHR_external_memory_win32`), on the GPU SCRATCH draws with,
matched by LUID.

The effect passes (grain, halation, diffusion, DIR couplers, scanner post) were rewritten as
fused kernels. A quality gate checks them against a frozen copy of the original renderer
(`docs/QUALITY_GATE.md`), and all 66 checks pass. Timings are in `docs/PROFILE_OPTIMISED.md`,
and the control mapping is in `docs/CONTROLS.md`.

These environment variables bring back the original passes for comparison:

| Variable | Effect |
|---|---|
| `SPEKTRAFILM_VULKAN_BLUR_IMPL=legacy` | original halation, scanner post, diffusion and DIR |
| `SPEKTRAFILM_VULKAN_GRAIN_IMPL=legacy` | original grain |
| `SPEKTRAFILM_VULKAN_GRAIN_SKIP_NEGLIGIBLE_BLUR=0` | keeps the dye-cloud blur even when it is negligible |
| `SPEKTRAFILM_VULKAN_DIR_TAIL=pyramid2` | faster DIR, opt-in, worst-case error 0.99/255 |

## Layout

| Path | What |
|---|---|
| `src/SpektraSpaPlugin.cpp` | SPA entry point, host GL state, input fit, logging |
| `src/GlVkBridge.*` | GL <-> Vulkan shared buffers and sync |
| `src/SpaParams.*` | SCRATCH controls -> `spektrafilm::RenderParams` |
| `core/` | vendored spektrafilm-ofx renderer, with local changes marked `SPA-EXT` (`core/UPSTREAM.md`) |
| `core_baseline/` | frozen original renderer for the quality gate |
| `tests/` | offscreen bridge harness, quality gate, parameter checks |
| `tools/` | SCRATCH install / REST test scripts, test inputs, GPU lock, packaging |
