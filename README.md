# Grand Theft Auto 2 -- Static Recompilation

A static recompilation of **Grand Theft Auto 2** (1999) by DMA Design, targeting
modern Windows. No emulation: the game's x86 machine code is lifted to C,
linked against modern replacements for the legacy APIs, and compiled into a
native executable.

Built on the [pcrecomp](https://github.com/sp00nznet/pcrecomp) toolchain, with
no commercial tools, and the sibling of [gta](https://github.com/sp00nznet/gta),
the first game's recompilation, whose runtime and shims this one starts from.

**v0.1.0, a playable start, remastered.** The lifted game boots to its menu and starts a
game in Anywhere City. Its 3D is drawn on the GPU (Direct3D 11) at the
window's size, a wider screen sees more of the city, and it plays in a window
with F10 settings, F11 fullscreen and an Xbox pad. See
[What the remaster adds](#what-the-remaster-adds) and [Status](#status).

## Getting Started

You need **your own copy** of the game. This repository never includes game
files, and nothing from the game is downloaded for you.

Rockstar gave GTA2 away as one of its *Rockstar Classics* free downloads.
Rockstar no longer hosts it; its own page survives on the Internet Archive:
[Rockstar Classics -- GTA2](https://web.archive.org/web/20090407140231/http://www.rockstargames.com:80/classics/?c=1&g=Grand+Theft+Auto+2&id=3).
The download itself was a link mailed after a sign-up form, and that was never
archived, so the page is the record, not the file. Rockstar's terms on that page
say the game may not be mirrored: use the copy you downloaded or your own disc.

Keep game files in `original/`: it is gitignored, as are `work/` and the lifted
C.

### Installer

1. Download `GTA2-Recomp-Installer-windows-x64.exe` from the
   [latest release](https://github.com/sp00nznet/gta2-recomp/releases/latest).
   It isn't signed: if Windows SmartScreen asks, click **More info**, then
   **Run anyway**.
2. Choose your installed GTA2 (the folder with `gta2.exe`, `d3ddll.dll`,
   `Dmavideo.dll` and `data\`), then **Build**. It fetches this repository and
   pcrecomp as source, installs Python and the Visual Studio Build Tools if
   they are missing (Windows asks for permission once) and runs `Setup.cmd`.
   Nothing from the game is downloaded.
3. Click **Play**.

### Setup.cmd

Double-click **`Setup.cmd`** in a download of this repository (pcrecomp beside
it as `..\pcrecomp`, or it is cloned there). It checks for Python with
`pefile`, `capstone` and `unicorn`, pcrecomp and the Visual Studio 2022 C++
compiler, and asks before installing any of them. Then it copies your
installed GTA2 into `original\GTA2` (`Setup.cmd -GameDir <folder>` skips the
question, `-Yes` answers yes), unwraps, lifts and builds, and leaves a
**GTA2** shortcut in the folder. A rerun skips finished steps; the details go
to `setup.log`. It runs exactly steps 1 and 2 below. From a fresh clone on an
8-core Windows VM it took about 6 minutes, then the game reached its menu.

### 1. Lift it

```bash
python tools/lift.py original/GTA2
```

`original/GTA2` is the installed game folder (`gta2.exe`, `Dmavideo.dll`,
`d3ddll.dll`, `data/`). The script:

1. **Unwraps `gta2.exe`.** It is wrapped by TAC, a packer whose sections are
   encrypted on disk. pcrecomp's `tools/drm/emu_unpack.py` runs the wrapper's
   loader inside the Unicorn CPU emulator -- no process is created and the
   original program never runs -- and writes the decrypted image, with a
   rebuilt import table, to `work/gta2_unpacked.exe`.
2. **Catalogs** each module with pcrecomp's `disasm32` and **lifts** it with
   `drive32` into `src/recomp/gen/<module>/`, with one dispatch table over all
   three.

`tools/lift.py` finds pcrecomp at `../pcrecomp`, or wherever `PCRECOMP`
points. The TAC fix is on pcrecomp's main (pcrecomp#212).
`tools/seeds_gta2.json` names functions the scans miss.

### 2. Build and run

```bash
build.cmd                          # MSVC 2022 x86 + CMake + Ninja -> build/gta2recomp.exe
py -3 tools/run.py --secs 60 -- --run --watchdog 55 --shot 30 work/shots/menu.bmp
```

The farm builds it too (`netlab build gta2-recomp --slot gta2`): clang-cl and
the MSVC SDK on Linux.

`tools/run.py` runs the host on a private desktop of its own (a unique name per
run), muted, and stops it by PID. `build\gta2recomp.exe --run --sound` plays it
in a window. Host switches: `--key DIK@S[-E]` presses (or holds) a DirectInput
key, `--shot S FILE.bmp` saves the picture, `--compare S PATH` draws one frame
with both renderers, `--fps` prints the frame rate, `--video-log` traces
DirectDraw/Direct3D, `--watchdog S` ends the run, `--headless` runs on a
desktop of its own with the picture offscreen (`--gpu-size WxH`).

The game's settings come from `work/gta2.reg`, a private copy the host writes
on first run (the Direct3D DLLs selected, movies off); the real registry is
never written. Note the game reads and writes its save slots in
`original/GTA2/player/`.

## What the remaster adds

| | |
|---|---|
| **The 3D on the GPU** | pcrecomp's `gpu3d` (Direct3D 11) behind the software rasterizer's seam: the same triangles and state, drawn at the window's size, the game's 2D composited over them. The same frame as the software path ([compare](docs/screenshots/compare-classic.png) / [GPU](docs/screenshots/compare-gpu.png)). 28-30 fps at 1920x1080 on an RX 6700 (the game's own 30 fps limit; 43-46 without it), against 2.6-3.0 for the software path on that machine |
| **Any resolution** | the game's mode is the monitor's (at most 1080 lines; the 3D is drawn at the window's size anyway), or `--res WxH`, or `res=` in the ini |
| **Hor+** | the game's camera scale is width-based (Vert-: 16:9 sees less above and below); it is height-based for the world and the game's own for the HUD, so a wider screen sees more city and the HUD stays at the edges ([1080p](docs/screenshots/remaster-1080.png), [21:9](docs/screenshots/remaster-ultrawide.png), [the game's own](docs/screenshots/game-own-view-1080.png)). `--classic-view` turns it off |
| **The window** | pcrecomp's presenter (`present_attach`): F10's settings, F11 and Alt+Enter for borderless fullscreen, the window's place, `gta2recomp.ini` |
| **The keyboard and an Xbox pad** | live keys through DirectInput; the pad presses GTA2's own controls (its `Control` settings) by `controller.ini`, written on the first run |
| **`--classic`** | the original: the software rasterizer at 640x480 (also `classic=1` in the ini, or the F10 menu) |

[docs/remaster.md](docs/remaster.md) has how each works and how it was
measured.

## Status

| Module | What it is | Entries lifted | Errors |
|---|---|---|---|
| `gta2.exe` (unwrapped) | the game | 49,721 (+7 seeds), 90.8% of code | 0 |
| `Dmavideo.dll` | video: DirectDraw modes, surfaces, flips | 359 (217 bodies), 91.9% | 0 |
| `d3ddll.dll` | renderer: the `gbh_*` API on Direct3D (**DirectX 6**) | 451 (218 bodies), 94.7% | 0 |

Done:

- TAC unwrapped by emulation: OEP `0x5E91A0` (MSVC `WinMainCRTStartup`), 210
  imports across 12 DLLs recovered
- All three modules catalogued and lifted
- **Runtime** on pcrecomp's `native32` + `modules32`: the three modules at their
  own bases (`gta2.exe` 0x400000, `d3ddll.dll` 0xE00000, `Dmavideo.dll`
  0x1000000), `LoadLibrary`/`GetProcAddress` answered with the lifted modules;
  the game's `HKLM\SOFTWARE\DMA Design Ltd\GTA2` from a private `.reg` file
- **DirectDraw 4 + Direct3D 3 (DirectX 6 immediate mode)** as our own COM
  objects (`src/video`): `IDirect3D3`, `IDirect3DDevice3` (TL vertices through
  `DrawPrimitive`, legacy render states), `IDirect3DViewport3`,
  `IDirect3DTexture2`, gamma control; a software rasterizer behind an
  API-neutral seam (`raster.h`): perspective-correct, nearest/bilinear, colour
  key, texture-map blend modes, alpha test and blend, specular, fog, z-buffer.
  With `--classic` the frames go to the presenter (`present_show`)
- **Miles** on GTA1's shim and mixer (`src/sound`), now with IMA ADPCM streams
  (the vocals and radio); 3D samples played as 2D. Muted test runs still mix:
  `GTA_AUDIO_DUMP=x.wav` records the mix (a 69 s run: peak 23,574) while the
  output is silent
- **Menu, then a game in Anywhere City**: scripted keys pick "start play in
  area 1", the level loads, and the player walks Downtown; about 16-20 fps
- Bink movies and DirectPlay answered "not available"

- **The remaster** (above): the GPU renderer, any resolution, Hor+, the
  window, the keyboard and the pad

Next: [ROADMAP.md](ROADMAP.md).

## Documentation

- [docs/BRINGUP.md](docs/BRINGUP.md): the unwrap, the module layout, and each wall
  as it falls
- [docs/remaster.md](docs/remaster.md): the GPU renderer, Hor+, the window and
  the pad, and the measurements
- [CHANGELOG.md](CHANGELOG.md), [ROADMAP.md](ROADMAP.md)

## License

The code in this repository is released under the [MIT License](LICENSE). It
does **not** cover Grand Theft Auto 2: the game's binaries, assets and data
remain the property of their owners and are not distributed here, and neither
is the lifted C, which is generated on your machine from your copy.

## Credits

The game is the work of **DMA Design**, published by **Rockstar Games**, who
gave it away as part of Rockstar Classics.

Standing on [pcrecomp](https://github.com/sp00nznet/pcrecomp),
[Capstone](https://www.capstone-engine.org/) and
[Unicorn](https://www.unicorn-engine.org/).
