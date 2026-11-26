First release of the spektrafilm film emulation as a native SCRATCH node.

**Install:** close SCRATCH, unzip, copy the `SpektraFilm` folder to
`C:\ProgramData\Assimilator\plugin64\`, restart. The node is **Color > SpektraFilm**.

**Requirements:** Windows 10/11 64-bit, SCRATCH 10, a recent NVIDIA GPU. AMD and Intel GPUs are
untested.

- Same look and settings as the spektrafilm OFX plugin, about 4x faster in SCRATCH (UHD with
  every effect on: 32 ms a frame).
- Works when the clip is smaller than the output.
- Not included: LUT export, preset files, and copy/paste of settings.
- The first frame after installing takes about 8 s, while the GPU driver prepares the shaders.
