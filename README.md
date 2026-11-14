# SpektraFilm for SCRATCH (SPA)

SCRATCH SPA port of the [spektrafilm](https://github.com/andreavolpato/spektrafilm) film simulation,
built on the Vulkan renderer of [spektrafilm-ofx](https://github.com/chaert-s/spektrafilm-ofx).

## Why a SPA plugin instead of the OFX one

On Windows the OFX plugin receives CPU images. SCRATCH's OFX host offers OpenCL and OpenGL GPU images,
not CUDA, and the OFX plugin declares neither, so every frame goes host GPU -> CPU -> Vulkan -> CPU ->
host GPU. The plugin's own CPU copies cost 42 ms of its 143 ms per UHD frame (35 ms copy-in, of which
26 ms is a single-threaded half-to-float conversion, plus 7 ms copy-out), and SCRATCH's own readback
and upload come on top of that.

This plugin runs the same Vulkan passes directly on SCRATCH's GL textures:

```
SCRATCH GL texture --GPU copy--> shared Vulkan buffer --> spektrafilm Vulkan passes
                   <--GPU blit-- GL texture <--GPU copy-- shared Vulkan buffer
```

The GL and Vulkan sides share memory (`GL_EXT_memory_object_win32` / `VK_KHR_external_memory_win32`)
on the same GPU, selected by LUID. No pixel touches the CPU.

## Measured (RTX 5080 Laptop, 2026-11-14)

Inside SCRATCH, same UHD source, the OFX node (`org.spektrafilm.dev`) against this node.
Times are REST snapshot wall clock per frame, which includes roughly 40 ms of fixed REST and file-write overhead for both.

| UHD | OFX node | SPA node | SPA plugin alone (log) |
|---|---|---|---|
| effects off | 95 ms | 46 ms | 6.1 ms (copy-in 0.3, Vulkan 5.1, copy-out 0.7) |
| all effects (grain production, halation, diffusion, DIR, scanner) | 193 ms | 139 ms | 93 ms (Vulkan 92) |

- HD with all effects takes 20.5 ms in the plugin.
- At 2048x1156 the two nodes give the same picture: mean colour within 0.05 of 255, mean abs diff 1.8 of 255. The rest is most likely grain, because the OFX node gives each instance a random seed and this node starts at seed 0.
- The offscreen harness shows the bridge and the CPU path giving bit-identical output.
- The OFX node also **fails** when its source is smaller than its output, e.g. a 2K clip on a UHD node ("render window does not fit inside the Vulkan source image view"). This node scales the input on the GPU instead.

## Optimised film passes (2026-11-14, master fc01b0b)

Grain, halation, diffusion, DIR couplers and scanner post were rewritten as fused shared-memory
kernels, with planar grain layers and grain synthesis split into chunks. The look is held by the
quality gate against the frozen original renderer: 66/66 checks pass and deterministic effects
differ at float-rounding level. Each env switch below brings back the original passes.

| All effects | Before | After |
|---|---|---|
| UHD, production grain, GPU (`docs/PROFILE_OPTIMISED.md`) | 91.5 ms | **28.4 ms** |
| UHD, inside SCRATCH, plugin total (log) | 99 ms | **32 ms** |
| UHD, inside SCRATCH, REST snapshot (OFX node: 193 ms) | 139 ms | **77 ms** |
| HD, production grain, GPU | 21.7 ms | **7.2 ms** (8.5 ms in SCRATCH) |
| HD, grain synthesis | 3442 ms | **281 ms** |
| GPU memory, UHD | 4.3 GB | 3.4 GB |

- **Same picture:** the same UHD frame rendered in SCRATCH before and after gives PSNR 90 dB on the 8-bit output, with a handful of pixels one level off.
- **Grain synthesis:** it is split into submits of 100 ms or less, so even at 8K it can't trigger the Windows GPU timeout (TDR). It was about 14 s per UHD frame in a single submit.
- **Switches back to the original passes:**
  - `SPEKTRAFILM_VULKAN_BLUR_IMPL=legacy`: halation, scanner post, diffusion and DIR;
  - `SPEKTRAFILM_VULKAN_GRAIN_IMPL=legacy`: grain;
  - `SPEKTRAFILM_VULKAN_GRAIN_SKIP_NEGLIGIBLE_BLUR=0`: keeps the dye-cloud blur even when it is negligible. With it skipped, UHD differs by at most 3.5e-5 density.
- **Opt-in, not the reference look:** `SPEKTRAFILM_VULKAN_DIR_TAIL=pyramid2` takes about 2 ms off DIR at UHD, with a worst-case error of 0.99/255.
- **First run of a new build:** the driver compiles the specialised pipelines once, which takes about 8.5 s on the first frame. Later starts take about 0.1 s thanks to the NVIDIA shader cache.
- **Where the time goes now (UHD):** camera and print diffusion about 6 ms each (limited by memory bandwidth), DIR 4.5 ms, print/scan 3.3 ms, halation 3 ms, grain 1.9 ms.

## Layout

| Path | What |
|---|---|
| `src/SpektraSpaPlugin.cpp` | SPA entry point: actions, host GL state, input fit (resize / flip), logging |
| `src/GlVkBridge.*` | GL <-> Vulkan bridge (shared buffers, sync, timings) |
| `src/SpaParams.*` | SCRATCH controls (pages, layout) and controls -> `spektrafilm::RenderParams` |
| `core/` | vendored spektrafilm-ofx Vulkan renderer + shaders + generated tables; SPA changes are marked `SPA-EXT`, see `core/UPSTREAM.md` |
| `tests/BridgeHarness.cpp` | offscreen GL harness: bridge vs CPU path parity and timing, no SCRATCH needed |
| `tests/BridgeHarness.cpp` `--profile` | per-pass GPU timestamps, tables per pass and effect group (`docs/PROFILE_BASELINE.md`, `docs/PROFILE_OPTIMISED.md`) |
| `tools/gpu_lock.py` | exclusive GPU lock for timing / gate runs from several worktrees |
| `tests/QualityGate.cpp`, `tests/ReferenceDump.cpp`, `core_baseline/` | quality gate: current renderer vs golden references from the frozen original (`docs/QUALITY_GATE.md`) |
| `tools/make_test_inputs.py` | test inputs for the gate (synthetic chart, portrait) |
| `tests/ParamsCheck.cpp` | control layout and parameter-mapping checks against a fake SCRATCH control suite |
| `tools/scratch.py` | stop / install / restart SCRATCH (REST shutdown, then `cmake --install`) |
| `tools/rest_test.py` | REST round trip: test construct, snapshots, timing bench, log |

## Build and install

Needs Visual Studio 2022, CMake 3.20+, Vulkan SDK (glslc).

```bat
build.bat --release
build\Release\SpektraBridgeHarness.exe          :: parity + timing, offscreen
python -I tools\scratch.py install               :: SCRATCH must be closable (REST shutdown)
python -I tools\rest_test.py build               :: test construct in the current group
python -I tools\rest_test.py snap --out %TEMP%\spektra.exr
python -I tools\rest_test.py bench --frames 24
```

Installs to `C:\ProgramData\Assimilator\plugin64\SpektraFilm` (`SpektraFilm.spa`, `shaders\*.spv`, `*.f32`).
Node GUID `aa0636a8-01aa-433d-a099-e65c82efd21c` (never change it). Log lines start with `SpektraFilm:`
in `C:\ProgramData\Assimilator\Settings\logs\Assimilator.log`.

## Licence

GPL-3.0, like spektrafilm and spektrafilm-ofx (see `core/LICENSE_*`). Distributing a build means
distributing its source under the GPL.
