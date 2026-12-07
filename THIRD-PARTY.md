# Third-party components

## Carried in `Soulbrandt-Tool.exe` (release asset, not in this repository)

The asset tool is a single PyInstaller executable. Its own source is not part of this
repository; the third-party programs it bundles are:

| Component | Licence | What it does |
| --- | --- | --- |
| [7-Zip](https://www.7-zip.org/) (`7z.exe`, `7z.dll`) | LGPL-2.1-or-later, with the unRAR restriction | unpacks the disc image |
| [PS3Dec](https://github.com/Redrrx/ps3dec) | MIT | decrypts an image that is still encrypted |
| `desdec.exe` | built from this project (see `port/`'s ps3recomp `edat_decrypt.c`) | decrypts the disc's SDATA files |

Licence texts ship beside the binaries inside the tool.

The tool contains no keys and no game data: the disc key, when one is needed, is supplied by
the player and never stored.

## Built from source in this repository

| Component | Licence |
| --- | --- |
| [Soulbrandt](https://github.com/JonathanDC64/Soulbrandt) | see `LICENSE` |
| [ps3recomp](https://github.com/JonathanDC64/ps3recomp) | upstream project, fetched at `ps3recomp.pin` |
| [RmlUi](https://github.com/mikke89/RmlUi) | MIT |
| DirectXShaderCompiler, d3dcompiler_47.dll | Microsoft redistributable, shipped in the package |

The SDL3 UWP fork used by the desktop-side host is kept outside this repository; the console
build does not link it.

## Not in this repository

The decrypted executable, the game's assets, the generated recompiled C and the recompiled
game DLLs are derived from a copyrighted work. They are produced locally from the player's own
disc and are excluded by `.gitignore`.
