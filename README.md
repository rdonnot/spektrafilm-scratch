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

## Layout

| Path | What |
|---|---|
| `src/SpektraSpaPlugin.cpp` | SPA entry point: actions, host GL state, input fit (resize / flip), logging |
| `src/GlVkBridge.*` | GL <-> Vulkan bridge (shared buffers, sync, timings) |
| `src/SpaParams.*` | SCRATCH controls (pages, layout) and controls -> `spektrafilm::RenderParams` |
| `core/` | vendored spektrafilm-ofx Vulkan renderer + shaders + generated tables; SPA changes are marked `SPA-EXT`, see `core/UPSTREAM.md` |
| `tests/BridgeHarness.cpp` | offscreen GL harness: bridge vs CPU path parity and timing, no SCRATCH needed |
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
