# SpektraFilm for SCRATCH 0.1.0

First public release. This is the SCRATCH SPA port of spektrafilm, built on the spektrafilm-ofx
Vulkan renderer (fork commit `95950a6`, on top of upstream `86476af`).

## Download

`SpektraFilm-SPA-0.1.0-win64.zip`: unzip it and copy the `SpektraFilm` folder into
`C:\ProgramData\Assimilator\plugin64\` with SCRATCH closed. The node is **Color > SpektraFilm**.
The README lists the requirements: Windows x64, SCRATCH 10, an OpenGL + Vulkan GPU with
GL/Vulkan memory sharing (tested on NVIDIA).

## What's in it

- **Frames stay on the GPU.** The full spektrafilm pipeline runs directly on SCRATCH's GPU
  images, with no CPU copies.
- **Every image parameter of the OFX plugin**, as 13 SCRATCH pages. Controls the current
  mode does not use are hidden, and HDR presets and DIR stock calibration are linked as in OFX.
- **Faster effect passes:** grain, halation, diffusion, DIR couplers and scanner post. The
  quality gate against the original renderer passes 66/66.
- **UHD with every effect on takes 32 ms** a frame inside SCRATCH, against about 150 ms for
  the OFX plugin in the same host (RTX 5080 Laptop).
- **Grain synthesis without GPU timeouts.** It is split into GPU submits of 100 ms or less.
- **A source smaller than the output is scaled on the GPU.** The OFX plugin fails in that
  case.

## Known limits

- Windows and SCRATCH only. Tested on NVIDIA. AMD and Intel are untested.
- Not ported from OFX: preset files, parameter copy / paste, user defaults, LUT export.
- New nodes start with grain seed 0. Use **New Seed** for a random one.
- The first frame after install takes about 8 s, while the driver compiles the shaders once.

## Licence

GPL-3.0. The source for this build is the tagged commit of this repository.
