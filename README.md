# Grand Theft Auto 2 -- Static Recompilation

A static recompilation of **Grand Theft Auto 2** (1999) by DMA Design, targeting
modern Windows. No emulation: the game's x86 machine code is lifted to C,
linked against modern replacements for the legacy APIs, and compiled into a
native executable.

Built on the [pcrecomp](https://github.com/sp00nznet/pcrecomp) toolchain, with
no commercial tools, and the sibling of [gta](https://github.com/sp00nznet/gta),
the first game's recompilation, whose runtime and shims this one starts from.

**Early.** The executable is unwrapped and all three of the game's modules are
lifted to C with 0 errors. It does not run yet: see [Status](#status).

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

`tools/lift.py` finds pcrecomp at `../pcrecomp-gta` or `../pcrecomp`, or
wherever `PCRECOMP` points. The TAC fix is on pcrecomp's `gta` branch.

## Status

| Module | What it is | Entries lifted | Errors |
|---|---|---|---|
| `gta2.exe` (unwrapped) | the game | 49,713 (44,955 bodies), 90.8% of code | 0 |
| `Dmavideo.dll` | video: DirectDraw modes, surfaces, flips | 359 (217 bodies), 91.9% | 0 |
| `d3ddll.dll` | renderer: the `gbh_*` API on Direct3D (DX5) | 451 (218 bodies), 94.7% | 0 |

Done:

- TAC unwrapped by emulation: OEP `0x5E91A0` (MSVC `WinMainCRTStartup`), 210
  imports across 12 DLLs recovered
- All three modules catalogued and lifted

Next, in order:

1. **The runtime**: the GTA1 recomp's image premap, bridges and shims, taught to
   load lifted DLLs at their own bases (`Dmavideo.dll` at `0x1000000`,
   `d3ddll.dll` at `0xE00000`) and hand back their lifted exports from
   `GetProcAddress`
2. **A registry** answering `HKLM\SOFTWARE\DMA Design Ltd\GTA2\Screen`, which
   names the video and render DLLs
3. **Direct3D**: GTA2 has no software renderer. `d3ddll.dll` draws pre-lit,
   pre-transformed triangles with `DrawPrimitive`, so the shim needs a
   textured-triangle rasterizer into the DirectDraw surface. The GTA1 shim
   already provides that surface.
4. The menu, then Anywhere City

## Documentation

- [docs/BRINGUP.md](docs/BRINGUP.md): the unwrap, the module layout, and each wall
  as it falls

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
