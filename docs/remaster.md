# The remaster: GTA2 on the GPU, at any size, Hor+

What the recompilation adds over the 1999 game: its 3D drawn with Direct3D 11
at the window's size, a wider screen seeing more of the city, a window of the
shared presenter's, and the Xbox pad. `--classic` (or `classic=1` in the ini,
or the F10 menu) is the original: the software rasterizer at 640x480.

## The renderer: gpu3d behind the rasterizer's seam

GTA2's `d3ddll.dll` draws with Direct3D 6 (`IDirect3DDevice3::DrawPrimitive`
of pre-transformed `D3DTLVERTEX` fans and lists, state through the legacy
render states). This port answers it with its own DirectDraw 4 and Direct3D 3
COM objects (`src/video/dd.c`, `d3d.c`), whose surfaces are plain host memory.
`d3d.c` turned each draw into screen-space triangles and an API-neutral state
block for `raster.c`.

There were two ways onto the GPU:

1. pcrecomp's `gpu3d/d3d6.c`, the Direct3D 6 that Shogo uses: it patches
   **Windows' own DirectDraw** and wraps the real `IDirect3D3`. Adopting it
   means throwing away `dd.c` for the real DirectDraw (display modes and
   exclusive mode in a session that may have no display, gamma, our private
   mode list) and `d3d.c`'s device, and the software rasterizer with them,
   which is the reference a GPU frame is checked against.
2. pcrecomp's `gpu3d` behind the seam that was already there: `d3d.c` hands it
   the same triangles it hands `raster.c`, and its state block in Direct3D's
   own values.

The second is the one with less duplicated code: about 150 lines in `d3d.c`
(the state mapped to `gpu3d_state`, strips and fans to lists, the frame's 2D
layers) and 50 in `present.c`, against a rewrite of `dd.c` and `d3d.c`, and
`raster.c` stays as `--classic` and as the same-frame check. It is the
MechWarrior 2 model (`d3d5.c` there is a copy of this file grown the same
way). Nothing was missing from gpu3d: GTA2's render states (texture-map blend,
colour key, alpha blend and test, specular, fog, flat shading, culling) are
all in `gpu3d_state`, and GTA2 draws no lines or points.

The 2D: the game's front end and the HUD's text are blits and locks into the
back buffer. At a frame's first 3D, the back buffer goes to gpu3d as the under
layer and its view is filled with a key value; whatever the game draws after
that lands in the back buffer over the key, and at the flip it is the over
layer, its key pixels holes the 3D shows through.

## Any resolution

GTA2 draws its front end at 640x480 and switches to the registry's mode
(`Screen\full_width`, `full_height`) for play. The host writes the mode into
the private registry at each start: `--res WxH`, else `[gta2] res` in
`gta2recomp.ini`, else the offscreen picture's size headless and the
monitor's in a window, at most 1080 lines (the 3D is drawn at the window's
size whatever the mode; a bigger mode only makes the 2D the CPU keys and
uploads each frame bigger: 16 fps at a 3840x2160 mode, 29 at 1920x1080 in a
3840x2160 picture). `--classic` keeps 640x480.

Modes the game knows draw correctly (1280x720, 1366x768, 1920x1080,
2560x1080, 3840x2160 checked). At 854x480 the game kept its cameras at
640x480 and drew the 3D only part of the way across: not a mode to use.

## Widescreen: Hor+

`sub_00434E30` sets each of a player's three cameras up from the mode: width
and height, their halves, and the world's scale as width x 16384 / 640. So
the view is as wide in the world at any shape, and a 16:9 screen sees less
above and below than 4:3 (Vert-): measured at the same moment, at 640x480 and
1920x1080 a roof block is the same 18% of the picture's width
(`gpu-640x480-mode.png`, `game-own-view-1080.png`).

Hor+ is height x 16384 / 480 on a screen wider than 4:3 (the same value at
4:3): the 4:3 view's height, and more at the sides. Three things make it hold:

- **When.** The view is the camera at +0x14C (`*0x0066FCE0` while a frame is
  drawn). At each tick the game copies the camera at +0x208 into it, which
  brings the width-based scale back about every other frame. So the host sets
  the scale at the scene's start (`IDirect3DDevice3::BeginScene`, which comes
  after the tick), not at the present.
- **The HUD.** The HUD is drawn after the world, in the same scene, by the
  same camera's scale: positions laid out for 640 across, times the scale.
  With the Hor+ scale its right side (the hearts, the money, the multiplier)
  sat at the right edge of a 4:3 box. The HUD begins with the scene's second
  `gbh_SetAmbient` (the first lights the world, before any draw; d3ddll's
  export, which the game calls through a pointer, so the host answers it), and
  there the scale goes back to the game's own: the HUD is drawn as the game
  draws it at any width, its right side at the screen's right edge.
- **Culling.** The game draws the world past 4:3 by itself; nothing is
  missing at the sides.

`--fps` reports frames whose scale was still Hor+ at the present (the HUD's
reset never came): 0 in every run. `--classic-view` leaves the game's own
scale.

## The window

The game's window (made by `gta2.exe`; the host gets it at DirectDraw's
`SetCooperativeLevel`) goes to pcrecomp's presenter with `present_attach`: F10's
settings, F11 and Alt+Enter for borderless fullscreen, its place and size in
`gta2recomp.ini`, and gpu3d draws into it with a swap chain of its own and
follows its size. Its first size is 16:9 at 85% of the work area's height.
The game's own moves, sizes and styles for the window are ignored once the
presenter has it. Checked in the netlab testbox's desktop session (a
scheduled task, scripted keys): the window opens at 1088x612, the presenter
takes it, gpu3d draws into its swap chain, the game plays at the monitor's
1280x800 with Hor+, pillarboxed in the 16:9 window. 6.3 frames a second there:
that VM's display is not the RX 6700, so every frame is copied between
adapters (Shogo and MechWarrior 2 measured the same). F11, F10 and a resize
are not checked yet. With `--classic`, the presenter draws the software frame
(`present_show`). F10 adds "Classic software renderer (next start)".

## Keys and the pad

GTA2 reads the keyboard through DirectInput, which native32 answers
synthetically (a hidden test desktop is never in front, so real devices can't
be acquired there). The host's procedure under the presenter's presses the
window's key messages there: the real keyboard's, and the pad's.

The pad is the presenter's mapper (`present_pad_keys`): `controller.ini`
beside the program, written on the first run from **GTA2's own controls** (its
`Control` settings 0-11, DirectInput codes, which the game's options change):
sticks and d-pad move, X and the right trigger attack, A enters and leaves a
car, B and the left trigger jump and handbrake, the bumpers change weapons,
Y and the stick clicks are the specials, Start is Escape. `--pad-defaults`
prints what it would write. `--no-pad` turns it off; the F10 menu has
"Xbox controller" and "Edit controller.ini".

## How it was measured

On the netlab GPU testbox (AMD Radeon RX 6700, passed through to a VM), over
ssh in session 0, with `--headless` (a desktop of the run's own) so the picture
is drawn offscreen and nothing is presented to a display. The same scripted
path each time: the menu, a new game, then walking in Downtown. `--fps` prints
the frame rate every 5 s. The generated C at `/Od`. Muted.

| Run | Game's mode | Picture | Frames a second, walking in Downtown |
|---|---|---|---|
| `--classic` (software rasterizer) | 640x480 | 640x480 | 2.6-3.0 |
| GPU | 640x480 | 1920x1080 | 28.4-29.6 |
| GPU (the default headless) | 1920x1080, Hor+ | 1920x1080 | 28.0-29.6 |
| GPU | 2560x1080, Hor+ | 2560x1080 | 28.5-29.5 |
| GPU (the default in a 4K window) | 1920x1080, Hor+ | 3840x2160 | 28.2-29.5 |
| GPU | 3840x2160, Hor+ | 3840x2160 | 15.7-16.1 |
| GPU, the game's frame limit off | 1920x1080, Hor+ | 1920x1080 | 43-46 |

About 100-190 draws and 200-380 triangles a frame. The software rasterizer's
2.6-3.0 is the testbox's CPU; on the workstation the same path ran at 16-20.

GTA2 limits itself to 30 frames a second (`Screen\max_frame_rate` 1, the
installer's default), so the GPU runs sit at the limit; with the limit off
(`max_frame_rate` 0) the GPU path runs at 43-46 at 1920x1080, which is the
lifted game code at `/Od`, not the drawing. The limit stays as the game
shipped it.

## Shots

`--shot` is gpu3d's picture at its full size (`--classic`: the back buffer);
`--compare S PATH` draws the first 3D frame after S with both renderers and
writes `PATH-soft.bmp` and `PATH-gpu.bmp`. In `docs/screenshots/`:

| File | What |
|---|---|
| `compare-classic.png`, `compare-gpu.png` | the same frame (640x480 mode): the software rasterizer, and gpu3d at 1920x1080 |
| `remaster-1080.png` | 1920x1080, Hor+ |
| `remaster-ultrawide.png` | 2560x1080, Hor+, the HUD at the edges |
| `remaster-4k-crop.png` | a 1280x720 crop of a 3840x2160 picture (mode 1920x1080) |
| `game-own-view-1080.png` | 1920x1080 with the game's own scale (`--classic-view`): Vert- |
| `gpu-640x480-mode.png` | the 640x480 mode at the same moment, for the scale |
| `remaster-menu.png` | the front end (640x480, scaled) |
