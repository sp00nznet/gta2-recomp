# Changelog

All notable changes. Format: [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [Unreleased]

## [0.1.0] - 2026-12-04

### Added

- `Setup.cmd` (`tools/setup.ps1`): copies your installed GTA2, unwraps, lifts
  and builds, and leaves a GTA2 shortcut; `-Yes` and `-GameDir` for
  recomp-launcher, whose installer (`launcher/launcher.json`,
  `.github/workflows/installer.yml`) is on each release.
- **The 3D on the GPU.** `d3d.c` hands GTA2's Direct3D 6 triangles and state to
  pcrecomp's `gpu3d` (Direct3D 11, pcrecomp#223), behind the seam the software
  rasterizer already had; the game's 2D is composited over them. Drawn at the
  window's size: 28-30 frames a second at 1920x1080 on an RX 6700 offscreen (the
  game's own 30 fps limit; 43-46 with it off), against 2.6-3.0 for the software
  path on that machine. `--classic` keeps the software rasterizer at 640x480.
- **Any resolution.** The game's mode for play is written into the private
  registry at each start: `--res WxH`, `res=` in `gta2recomp.ini`, else the
  monitor's (at most 1080 lines) or, headless, the picture's.
- **Hor+.** The game's camera scale is width-based (Vert-); the world is drawn
  with a height-based one, set at each scene's start, and the HUD with the game's
  own, set back at the HUD's `gbh_SetAmbient`: a wider screen sees more city and
  the HUD stays at the edges. `--classic-view` turns it off.
- **The window**: pcrecomp's presenter (`present_attach`; `present_show` with
  `--classic`): F10's menu (with a classic-renderer switch), F11 and Alt+Enter,
  the window's place, `gta2recomp.ini`.
- **Live keyboard**: the window's key messages pressed in native32's synthetic
  DirectInput, which GTA2 reads.
- **The Xbox pad** through the presenter's `controller.ini` mapper, written on the
  first run from GTA2's own `Control` settings; `--pad-defaults` prints it.
- `--headless` (a desktop of its own, the picture offscreen at `--gpu-size WxH`),
  `--compare S PATH` (one frame drawn by both renderers), `--fps`.
- The farm builds it (clang-cl, `netlab build gta2-recomp --slot gta2`).
- `docs/remaster.md`, `docs/screenshots/`, `ROADMAP.md`, this file.

## [0.1.0-dev] - 2026-11-23

### Added

- TAC unwrapped by emulation; `gta2.exe`, `d3ddll.dll` and `Dmavideo.dll`
  lifted with 0 errors.
- The native32 host with our own DirectDraw 4 and Direct3D 3 and a software
  rasterizer, Miles on GTA1's shim: the menu, then Anywhere City.
