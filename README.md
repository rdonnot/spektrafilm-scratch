# SpektraFilm for SCRATCH

A native SCRATCH plugin (SPA) of the [spektrafilm](https://github.com/andreavolpato/spektrafilm)
spectral film simulation: camera negative, print and scan, with grain, halation, diffusion and
DIR couplers. It runs the Vulkan renderer of
[spektrafilm-ofx](https://github.com/chaert-s/spektrafilm-ofx) directly on SCRATCH's GPU
images, so no frame goes through the CPU.

The look is the same as the OFX plugin's. What changes is the speed and how the plugin connects
to SCRATCH. At UHD with every effect on, the plugin takes **32 ms a frame inside SCRATCH**. The
OFX plugin takes about 150 ms in the same host.

> Unofficial port. It is not an official spektrafilm release and is not endorsed by or
> affiliated with the spektrafilm / spektrafilm-ofx authors or with Assimilate.
> Free software under GPL-3.0, see [Licence](#licence).

- [Install a release](#install-a-release)
- [How it differs from the OFX plugin](#how-it-differs-from-the-ofx-plugin)
- [Build from source](#build-from-source)
- [Licence](#licence)

---

## Install a release

### Requirements

- **Windows 10 or 11, 64-bit**, with SCRATCH 10 or later. Tested on SCRATCH 10.0 build 1211.
- **A GPU that runs both SCRATCH's OpenGL and Vulkan 1.2**, with a current driver. The plugin
  shares GPU memory between OpenGL and Vulkan (`GL_EXT_memory_object_win32`,
  `VK_KHR_external_memory_win32`) on the GPU SCRATCH draws with. Tested on NVIDIA (RTX 5080
  Laptop, driver 595.79). Other vendors whose drivers offer these extensions should work but
  are untested.
- **Microsoft Visual C++ 2015-2022 runtime (x64).** SCRATCH normally installs it already.
- **GPU memory:** about 3.4 GB at UHD with every effect on.

### Steps

1. Close SCRATCH.
2. Download `SpektraFilm-SPA-<version>-win64.zip` from the
   [Releases](../../releases) page and unzip it.
3. Copy the `SpektraFilm` folder into the SCRATCH plugin folder:
   ```
   C:\ProgramData\Assimilator\plugin64\SpektraFilm\
       SpektraFilm.spa
       SpektraHanatos2025Spectra.f32
       SpektraOutputGamutCompression.f32
       shaders\*.spv          (12 files)
   ```
   Keep the files together. The plugin loads its shaders and tables from its own folder.
4. Start SCRATCH. The node is **Color > SpektraFilm**. It has one input, `Source`.

The first frame after a new install takes about 8 s, while the GPU driver compiles the shaders
once. Later starts take about 0.1 s.

### If it does not appear or renders black

SCRATCH writes the plugin's messages to
`C:\ProgramData\Assimilator\Settings\logs\Assimilator.log`. They are the lines that start
with `SpektraFilm:`. They say which GPU was picked, whether GL/Vulkan sharing is available,
and the time each frame takes. A node with no source connected renders black on purpose.

### Uninstall

Close SCRATCH and delete `C:\ProgramData\Assimilator\plugin64\SpektraFilm`.

### Upgrading

Replace the whole folder. Projects keep their settings: the node GUID
(`aa0636a8-01aa-433d-a099-e65c82efd21c`) and the control ids never change between releases.

---

## How it differs from the OFX plugin

The renderer is the same code: the spektrafilm-ofx Vulkan passes, film and paper profiles, and
parameters. The differences are in how frames reach the renderer, how fast the effect passes
run, and how the controls map to SCRATCH's UI.

### 1. Frames stay on the GPU

On Windows, the OFX plugin receives CPU images from SCRATCH. SCRATCH's OFX host offers OpenCL
and OpenGL images but not CUDA, and the OFX plugin declares neither. So each frame goes GPU ->
CPU -> Vulkan -> CPU -> GPU. At UHD the plugin's own CPU copies cost 42 ms of its 143 ms. Of
that, 26 ms is a single-threaded half-to-float conversion. SCRATCH's own readback and upload
come on top.

This plugin works on SCRATCH's OpenGL textures instead:

```
SCRATCH GL texture --GPU copy--> shared Vulkan buffer --> spektrafilm Vulkan passes
                   <--GPU blit-- GL texture <--GPU copy-- shared Vulkan buffer
```

OpenGL and Vulkan share the same memory, on the GPU SCRATCH uses (matched by LUID). No pixel
touches the CPU. Copying in and out costs about 1 ms at UHD.

### 2. Faster film passes, same picture

The effect passes were rewritten as fused GPU kernels: grain, halation, camera and print
diffusion, DIR couplers and scanner post. The grain layers are stored per plane.

- **Same picture.** A quality gate (`docs/QUALITY_GATE.md`) checks every change against a
  frozen copy of the original renderer, and all 66 checks pass. Deterministic effects match it
  to float rounding. A UHD frame rendered in SCRATCH before and after the rewrite gives
  90 dB PSNR on the 8-bit output, with a few pixels one level off.
- **Grain synthesis without GPU timeouts.** It is split into GPU submits of 100 ms or less, so
  even at 8K it cannot trigger the Windows GPU timeout (TDR). It used to take about 14 s per
  UHD frame in a single submit.

Measured on an RTX 5080 Laptop, 2026-11-14:

| All effects on | OFX plugin | This plugin, original passes | This plugin |
|---|---|---|---|
| UHD, plugin time inside SCRATCH | ~143-150 ms | 99 ms | **32 ms** |
| UHD, SCRATCH REST snapshot (includes ~40 ms fixed overhead) | 193 ms | 139 ms | **77 ms** |
| HD, plugin time inside SCRATCH | | 20.5 ms | **8.5 ms** |
| HD, grain synthesis model | | 3442 ms | **281 ms** |
| GPU memory, UHD | | 4.3 GB | 3.4 GB |

With every effect off, UHD takes 6 ms (copy in 0.3, Vulkan 5.1, copy out 0.7).
Per-pass timings are in `docs/PROFILE_OPTIMISED.md`.

To compare against the original passes, set these environment variables before starting
SCRATCH:

| Variable | Effect |
|---|---|
| `SPEKTRAFILM_VULKAN_BLUR_IMPL=legacy` | original halation, scanner post, diffusion and DIR |
| `SPEKTRAFILM_VULKAN_GRAIN_IMPL=legacy` | original grain |
| `SPEKTRAFILM_VULKAN_GRAIN_SKIP_NEGLIGIBLE_BLUR=0` | keep the dye-cloud blur when it is negligible (skipping it changes UHD by at most 3.5e-5 density) |
| `SPEKTRAFILM_VULKAN_DIR_TAIL=pyramid2` | opt-in, faster DIR (about 2 ms less at UHD), worst-case error 0.99/255. Not the reference look |

### 3. Behaviour

| | OFX plugin | This plugin |
|---|---|---|
| Source smaller than the output (a 2K clip on a UHD node) | fails: "render window does not fit inside the Vulkan source image view" | scales the source on the GPU |
| Grain seed of a new node | random | 0. **New Seed** draws a random one. A random value at init could overwrite a seed stored in a project |
| Rendering | tiled or full frame (`gpuRenderTiling`) | always full frame |
| Platforms | Windows, macOS (Metal), every OFX host | Windows, SCRATCH only |

At 2048x1156 the two plugins give the same picture apart from grain: the mean colour is within
0.05/255 and the mean absolute difference is 1.8/255. The difference is the grain seed.

### 4. Controls

Every OFX parameter that affects the image is a SCRATCH control. `docs/CONTROLS.md` has the
full table.

- **Control ids** are `sf_` plus the OFX parameter name, for REST scripting.
  - Colour and vector parameters are split into one numeric per component (`_r/_g/_b`,
    `_0/_1/_2`, ...). They are more precise than a colour picker for values like 0.015 and
    animate per channel.
  - Option indices follow the OFX order.
- **Pages.** There are 13 pages, in OFX group order: Color, Filtering, Film Plane, Film, Print,
  Couplers, Grain 1, Grain 2, Grain Synth, Halation, Diffusion, Scanner, Info. Controls the
  current Mode / Output Role does not use are hidden, and the rest are packed so there are no
  gaps.
- **Linked edits work as in OFX:**
  - HDR presets fill in transfer, nits and tone mapping, and switch to Custom on an edit.
  - DIR gammas follow the film stock until you edit one. **Calibrate to Stock** restores them.
- **Animation.** Numerics animate, except the ones the plugin writes itself, such as HDR
  nits, DIR gammas and the integer controls. Option lists do not animate, because SPA
  options cannot.
- **One range differs.** The minimum of `sf_grainSynthesisCoverageEpsilon` is 1e-5 (OFX:
  1e-6), because SCRATCH stores numerics to 5 decimals.

**Not ported:**

| OFX feature | Instead |
|---|---|
| Preset save / load | SCRATCH node presets |
| Copy / paste parameters, save / reset user defaults | SCRATCH copy / paste and node presets |
| LUT export | not available |
| Open user manual | see the spektrafilm documentation |
| Printer-density print timing | compiled out in the upstream build too (one Print Timing entry) |

---

## Build from source

Needs Visual Studio 2022, CMake 3.20 or later, and the Vulkan SDK (for `glslc`).

```bat
build.bat --release                              :: -> build\Release\SpektraFilm.spa
build\Release\SpektraBridgeHarness.exe           :: offscreen GL/Vulkan parity + timing, no SCRATCH needed
python -I tools\scratch.py install               :: closes SCRATCH (REST shutdown), cmake --install, restarts
python -I tools\package_release.py               :: release zip in dist\
```

`cmake --install` copies to `C:\ProgramData\Assimilator\plugin64\SpektraFilm`. Set
`-DSCRATCH_PLUGIN_DIR=...` at configure time to change the destination.

### Tests and tools

| Path | What |
|---|---|
| `tests/BridgeHarness.cpp` | bridge vs CPU path parity (bit-identical) and timing; `--profile` for per-pass GPU timestamps |
| `tests/QualityGate.cpp`, `tests/ReferenceDump.cpp`, `core_baseline/` | quality gate against the frozen original renderer (`docs/QUALITY_GATE.md`); inputs from `tools/make_test_inputs.py` |
| `tests/ParamsCheck.cpp` | control layout and parameter mapping against a fake SCRATCH control suite, all 108 mode combinations |
| `tools/rest_test.py` | SCRATCH REST round trip: test construct, snapshots, timing bench, log |
| `tools/gpu_lock.py` | exclusive GPU lock for timing runs from several worktrees |

### Source layout

| Path | What |
|---|---|
| `src/SpektraSpaPlugin.cpp` | SPA entry point: actions, host GL state, input fit (resize / flip), logging |
| `src/GlVkBridge.*` | GL <-> Vulkan bridge: shared buffers, semaphores, timings |
| `src/SpaParams.*` | SCRATCH controls (pages, layout, visibility, linked edits) -> `spektrafilm::RenderParams` |
| `core/` | vendored spektrafilm-ofx renderer, shaders and generated profile tables. Every local change is marked `SPA-EXT` and listed in `core/UPSTREAM.md` |
| `SPA.h`, `SpaSuites.h` | SCRATCH Plugin API headers (Assimilate) |

---

## Licence

GPL-3.0 (`LICENSE`), the same as spektrafilm and spektrafilm-ofx, whose renderer is built into
the plugin. You may use, study, change and share it. If you distribute a build, modified or
not, you must make its source available under the same licence.

The pictures you render with it are yours. The licence covers the software, not its output.

Credits: the film model and profiles are by Andrea Volpato and the spektrafilm contributors.
The C++ / Vulkan renderer is by Aedan Diez (spektrafilm-ofx). The spectral upsampling follows
Johannes Hanika (hanatos/vkdt). The SPA headers are by Assimilate. See
`THIRD_PARTY_NOTICES.md`.
