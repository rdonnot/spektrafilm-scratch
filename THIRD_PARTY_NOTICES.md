# Notices and credits

SpektraFilm for SCRATCH is free software under the GNU General Public License, version 3
(see `LICENSE`). It is built from the work below. All original copyright notices are kept
in the files they came with.

## spektrafilm

Andrea Volpato and contributors. GPL-3.0.
The film model, the stock and paper profiles and the profile-generation pipeline.
<https://github.com/andreavolpato/spektrafilm>

## spektrafilm-ofx

Copyright (C) 2026 Aedan Diez. GPL-3.0 (`core/LICENSE_spektrafilm_ofx.txt`).
The C++ / Vulkan renderer, compute shaders and generated profile tables vendored in `core/`
(and the frozen copy in `core_baseline/`). Local changes are marked `SPA-EXT` and listed in
`core/UPSTREAM.md`. The files in `core/generated/` are output of the spektrafilm-ofx GPL
source build. No resource from the official spektrafilm OFX binary distributions is included.
<https://github.com/chaert-s/spektrafilm-ofx>

The upstream project credits in turn:

- **Hanatos / vkdt spectral upsampling:** Johannes Hanika's Hanatos 2025 models and LUT
  direction (`core/generated/SpektraHanatos2025Spectra.f32`). <https://github.com/hanatos/vkdt>
- **Mallett and Yuksel 2019:** spectral primary decomposition (alternate reconstruction path).

## SCRATCH Plugin API headers

The plugin is built against `SPA.h` and `SpaSuites.h` from the SCRATCH SDK,
Copyright (C) 2010 ASSIMILATE BV. They are not included in this repository; get them from
Assimilate with the SCRATCH SDK.

## Names

"spektrafilm" is the name of the upstream projects. This is an independent port, not an
official spektrafilm release, and is not endorsed by or affiliated with the spektrafilm or
spektrafilm-ofx authors or with Assimilate. SCRATCH is a product of Assimilate.
