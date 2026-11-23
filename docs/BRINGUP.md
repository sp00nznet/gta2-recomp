# Bringup

## The TAC wrapper

`gta2.exe` ships with five `.TAC!` / `.[TAC]` sections, the code encrypted on
disk (entropy 8.0), and an entry point at `0x705001` in the wrapper. Nothing
can be lifted from it as it is.

pcrecomp's `tools/drm/emu_unpack.py` runs a packer's loader stub under Unicorn,
answering its few kernel32 calls in Python, and stops at the first instruction
fetched from the image below the stub: the original entry point. On GTA2 it
stopped at `0x401000` with the code still encrypted, and 16 imports.

The emulator's last instructions before that fetch showed why:

```
0x705257 mov edi, [esi]
0x705259 add edi, [ebp + 0x4447f8]
0x70525f push dword ptr [edi]
0x705261 mov byte ptr [edi], 0xc3     ; write `ret` into the image
0x705264 call edi                     ; and call it
```

TAC writes a lone `ret` into the image's first byte and calls it, a check that
the page is executable, then puts the byte back. That call is not the OEP. The
unpacker now does the `ret` itself and carries on (pcrecomp branch `gta`), and
the wrapper runs to completion: OEP `0x5E91A0`, the MSVC CRT's
`WinMainCRTStartup` (`push ebp / mov ebp, esp / push -1 / push 0x5FB2C0 /
push 0x5ECE08 / mov eax, fs:[0]`), with 210 imports across 12 DLLs rebuilt
into a normal import directory.

None of this runs the game. Unicorn executes the wrapper's instructions one at
a time in a sandbox with no Windows underneath it; no process is created.

## The modules

| Module | Base | Size | Role |
|---|---|---|---|
| `gta2.exe` | `0x400000` | 3.0 MB | the game; imports MSS, Bink, DirectInput, DirectPlay -- no DirectDraw |
| `Dmavideo.dll` | `0x1000000` | 76 KB | `Vid_*`: DirectDraw modes, surfaces, flips ("DMA Video (Direct Draw implementation) 1.8.1") |
| `d3ddll.dll` | `0xE00000` | 309 KB | `gbh_*`: the renderer, on Direct3D (DX5) |

The exe picks the two DLLs by name from
`HKLM\SOFTWARE\DMA Design Ltd\GTA2\Screen` (`videoname`, `rendername`) and loads
them with `LoadLibraryA`. The bases do not overlap, so all three lift into one
dispatch table at their own addresses.

GTA2 has no software renderer: the alternatives to `d3ddll.dll` are Glide
(`3dfx.dll`, `dmaglide.dll`). Drawing anything, the front end included, needs
Direct3D answered.

## Lift

| Module | Entries | Lifted bodies | Coverage | Errors | Time |
|---|---|---|---|---|---|
| `gta2.exe` | 49,713 | 44,955 | 90.8% | 0 | 5 min |
| `Dmavideo.dll` | 359 | 217 | 91.9% | 0 | 6 s |
| `d3ddll.dll` | 451 | 218 | 94.7% | 0 | 12 s |

37,068 of the exe's catalogued functions are leaves. That is high, and worth
scoring against a reference before trusting: part of it is likely data decoded
as code.
