# Soulbrandt on Xbox

Soulbrandt runs **Demon's Souls** natively on Xbox One and Xbox Series in Developer Mode: the
PS3 game's PowerPC code is recompiled to native x64 and presented through D3D12 in a UWP app.
No emulator and no streaming.

This repository is a personal fork of [Soulbrandt](https://github.com/JonathanDC64/Soulbrandt)
(itself built on [ps3recomp](https://github.com/JonathanDC64/ps3recomp)) carrying the Xbox
port: the UWP shell, the UWP host half, and the console-side fixes.

The package contains no game data. The disc's assets are read from your own copy of the game on
a USB drive, prepared with the `Soulbrandt Tool` from [Releases](../../releases).

## Status

1.0.8.83 boots to the title, plays, and presents into the console's CoreWindow. Working on
hardware: boots from the drive, the title's own screens and menus, the wrapper UI over the
game's D3D12 device, gamepad through `Windows.Gaming.Input`, saves and settings persisted on
the drive, D3D12 pipeline prebuild per area, and quit that ends the process.

Known limits: one disc revision is exercised (US `BLUS30443`); the other releases are recognised
but have not been run. No Store distribution — this is a Developer Mode package.

## Requirements

- An Xbox One or Xbox Series console in **Developer Mode**. A retail console cannot install this.
- Your own Demon's Souls disc, as an ISO or a decrypted dump.
- A USB drive (NTFS) that the console maps to `E:`.
- A Windows PC for the asset tool and, if you build it, Visual Studio 2022 build tools with
  clang-cl, CMake, Ninja and Windows SDK 10.0.26100.

## Install

1. **Developer Mode.** Activate it with Microsoft's Dev Mode activation app and turn on Device
   Portal in Dev Home.
2. **Trust the certificate.** The package is signed with a self-signed certificate,
   `CN=SoulbrandtDev`. Upload `dist/SoulbrandtDev.cer` in Device Portal → Certificates before
   installing; without it the console refuses the package (0x800B0109).
3. **Prepare the drive.** Download `Soulbrandt-Tool.exe` from [Releases](../../releases) and run
   it, give it your disc image or decrypted dump, and copy the `Soulbrandt` folder it writes to
   the root of the drive:
   `E:\Soulbrandt\PS3_GAME\...`, `E:\Soulbrandt\game\EBOOT.ELF`, `E:\Soulbrandt\manifest.json`.
   The tool decrypts the executable and the `.sdat` files locally and verifies its own output
   before it finishes.
4. **Install the package.** Download the `.msix` from [Releases](../../releases) and add it in
   Device Portal → Apps. No dependency packages are needed.
5. **Launch** Soulbrandt from Dev Home. The first start compiles shaders and can sit on a black
   screen for a while.

## Where the game writes

| What | Where |
| --- | --- |
| Saves | `E:\Soulbrandt\savedata` (LocalState if the drive refuses) |
| Settings | `E:\Soulbrandt\settings.ini` |
| Logs | `<package>LocalState\soulbrandt-uwp.log`, `soulbrandt-game.log`, `E:\soulbrandt-stage.log` |
| Shader cache | `<package>LocalState\shader_cache` |

## Layout

```
port/      the port itself: the recompiled game's host half and the console-side fixes
uwp/       the UWP shell: AppxManifest.xml, src/, assets/, and the build scripts
docs/      the project's design and investigation notes
scripts/   build and analysis helpers
dist/      the public signing certificate
```

## Build

`ps3recomp` is not vendored; fetch it at the revision named in `ps3recomp.pin` into `ps3recomp/`
before configuring. The scripts in `uwp/` configure and build the three pieces in order —
ps3recomp for the store, the port (`port/`, which produces `des_host.dll` and `des_game.dll`),
and the shell — and `uwp/build-uwp.bat` packs and signs `Soulbrandt.msix`.

Bump `uwp/AppxManifest.xml`'s version for every package: Device Portal refuses a same-version
install whose contents differ.

## Licensing

Soulbrandt is the upstream project's work; see `LICENSE` and `THIRD-PARTY.md`. No game-derived
material is committed here (see `.gitignore`): the decrypted executable, the assets and the
recompiled game code are produced on your machine from your own disc.
