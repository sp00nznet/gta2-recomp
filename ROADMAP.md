# Roadmap

Done: the lift, the runtime, the menu and Anywhere City; the remaster's GPU
renderer, any resolution, Hor+, the window, the keyboard and the pad
([docs/remaster.md](docs/remaster.md)).

## Next

1. **Check by hand on a real desktop with a GPU:** the window, F11, the F10
   menu, a resize, live keys and the pad. On the netlab testbox's desktop the
   VM's display is not the RX 6700, so a windowed run there measures the copy
   between adapters, not the game.
2. **Drive:** get into a car (the scripted path walks); check Hor+ at speed,
   where GTA2's camera zooms out.
3. **The lifted C at `/O2`** (`-DPCRECOMP_GEN_OPT=ON`): headroom past the
   game's 30 fps limit, which is 43-46 at `/Od`.
4. **The 2D's cost at big modes:** the key fill and upload of the whole back
   buffer each frame (16 fps at a 3840x2160 mode). Only the HUD's rectangles
   need to go up.
5. **Modes the game doesn't take:** at 854x480 it kept its cameras at 640x480;
   find what it accepts and list only those.
6. **A Setup.cmd and an installer** (recomp-launcher), as Shogo's;
   `installer.yml` `workflow_dispatch` only while the repo is private.
7. Multiplayer cameras (Hor+ walks every player, untested past one), the
   bonus stages, the other two areas.
8. Gamma: GTA2 asks for `IDirectDrawGammaControl` but set no ramp in these
   runs; apply one in gpu3d if the brightness setting turns out to use it.
9. 3D sound positions; Bink movies.
