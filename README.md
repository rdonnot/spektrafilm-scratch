# SpektraFilm for SCRATCH

The [spektrafilm](https://github.com/andreavolpato/spektrafilm) film emulation (negative, print,
grain, halation) as a native node for Assimilate SCRATCH. It runs fully on the GPU: about
**32 ms a frame at UHD** with every effect on, against about 150 ms for the OFX version.

## Download

**[Latest release](../../releases/latest)** (currently 0.1.0): `SpektraFilm-SPA-<version>-win64.zip`

## Install

1. Close SCRATCH.
2. Unzip, then copy the `SpektraFilm` folder to `C:\ProgramData\Assimilator\plugin64\`.
3. Start SCRATCH and add the node from **Color > SpektraFilm**.

The first frame after installing takes about 8 s, because the GPU driver prepares the shaders
once. To uninstall, delete the `SpektraFilm` folder.

**Requirements:** Windows 10/11 64-bit, SCRATCH 10 (tested on build 1211), a recent NVIDIA
GPU with about 4 GB free at UHD. AMD and Intel GPUs are untested.

## Compared with the OFX version

- **Same look** and the same film stocks, papers and settings.
- **About 4x faster** in SCRATCH, because frames never leave the GPU.
- **Works when the clip is smaller than the output**, for example a 2K clip in a UHD timeline.
  The OFX version shows an error in that case.
- **Not included:** LUT export, preset files, and copy/paste of settings. Use SCRATCH's own
  node presets instead.
- **Grain seed:** new nodes start at 0. Press **New Seed** for a random one.

## Problems

Plugin messages are in `C:\ProgramData\Assimilator\Settings\logs\Assimilator.log`, on lines
starting with `SpektraFilm:`. Please include them when you
[open an issue](../../issues).

---

Unofficial port. It is not endorsed by the spektrafilm or spektrafilm-ofx authors or by
Assimilate. Free software under [GPL-3.0](LICENSE). Credits are in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

To build from source, you need Visual Studio 2022, CMake 3.20 or later, the Vulkan SDK, and
`SPA.h` / `SpaSuites.h` from Assimilate's SCRATCH SDK, placed next to `CMakeLists.txt`. Then
run `build.bat --release`.
