# STAR: Shadow Tower Abyss NX

> **Playable from start to finish on a stock Switch.** The whole game has been completed on real hardware with no
> crashes, close to its full 30 frames a second for most of the way, with **no overclock**.

A native Nintendo Switch port of **[STAR](https://github.com/crow15669/STAR-Shadow-Tower-Abyss-Recomp)**
(Shadow Tower Abyss Recomp) by crow15669: FromSoftware's Shadow Tower Abyss (PlayStation 2, 2003), statically
recompiled and built as a homebrew `.nro` for the Switch. No emulator and no Linux: the game's own PS2 program,
translated once into native ARM64 code, with PCSX2's renderer running on Vulkan (Mesa's NVK driver for Horizon).

[Status](#status) · [What you need](#what-you-need) · [Building and installing](#building-and-installing) ·
[Playing](#playing) · [Known issues](#known-issues) · [Credits](#credits)

This is an unofficial fan project made with AI assistance. It is not affiliated with or endorsed by FromSoftware,
Sony or Nintendo.

## Status

| | |
|---|---|
| **Completion** | Played through from beginning to end on version 0.3.0: no crashes, nothing that blocked progress |
| **Speed** | Close to the game's full 30 frames a second in most places at stock clocks (CPU 1020 MHz); some busy areas dip into the 20s |
| **Saving** | Memory card saves work (about 10 seconds, the game's own pace), and so do save states |
| **Movies** | The intro plays at full speed with sound and can be skipped (decoded natively with libmpeg2) |
| **Input lag** | Measured in a demanding scene: a right stick turn is drawn about 85-100 ms after the stick moves |

## No downloads: you build it from your own disc

**There is no prebuilt `STAR.nro`, and there never will be.** A built STAR.nro contains the game's program,
recompiled. Sharing it would be sharing FromSoftware's copyrighted game. This repository holds no game code and no
game data: the recompiled code is made on your own computer from **your own disc image**, and the result is for
your own use. Please don't upload built `.nro` files, the recompiled `generated/` folder or disc images anywhere.

Versions are marked with git tags. There are no release downloads.

## What you need

- **A Switch that runs homebrew** (Atmosphère custom firmware with the homebrew menu).
- **Your own disc image** of the Japanese release, **SLPS-25217**, with the **2011 English fan translation patch**
  applied: the version STAR is made for. An `.iso` is best on the Switch (a `.chd` works but stutters on reads).
- **A Linux PC** (x86-64) with Docker, about 30 GB of free disk space and about 12 GB of RAM. The game is recompiled
  and built there.

## Building and installing

Step by step in **[switch/README.md](switch/README.md)**. In short:

1. Build Mesa's NVK Vulkan driver for the Switch (once): danfromtico's
   [mesa-switch](https://github.com/danfromtico/mesa-switch) with our small patch, `switch/nvk/mesa-switch.patch`.
2. Recompile the game from your disc on the PC, as STAR's own Linux build does ([docs/BUILDING.md](docs/BUILDING.md)).
3. Build `STAR.nro` with devkitPro's `devkitpro/devkita64` Docker image.
4. Copy `STAR.nro`, its settings file, the renderer's `resources/` folder and your disc image to
   `sdmc:/switch/STAR/` and start it from the homebrew menu in full-RAM mode (hold R while starting a game).

## Playing

| Switch | PS2 / STAR |
|---|---|
| A / B / X / Y | Circle / Cross / Triangle / Square (by position, as on a PS2 pad) |
| L / R, ZL / ZR, sticks, + | L1 / R1, L2 / R2, sticks, Start |
| Tap − | Select (the game's pause) |
| − held + L | Save state |
| − held + R | Load state |

Memory card saves and save states are kept in `sdmc:/switch/STAR/` (`memcards/`, `states/`). Settings are in
`STAR settings.ini` there (the Switch defaults: the PS2's own resolution, the game's own 30 fps).

## Known issues

- STAR's in-game menu (F2 on the PC) is not reachable on the Switch yet: change settings in `STAR settings.ini`.
- Start STAR in full-RAM mode (hold R on a game), not from the album: the album applet doesn't have the memory.
- A `.chd` disc image hitches; convert it to an `.iso` once (`chdman extractdvd -i game.chd -o game.iso`).
- Some busy areas dip into the 20s, and now and then there is a split-second hitch.
- Small graphics glitches can still turn up (one seen: a flicker in a sunray). Reports are welcome.
- Everything listed in STAR's own known issues applies too ([README-STAR-PC.md](README-STAR-PC.md)).

## Credits

STAR: Shadow Tower Abyss NX (STAR-NX for short) is STAR with a Switch port on top. All the work of making the game run
natively is STAR's:

- **[STAR](https://github.com/crow15669/STAR-Shadow-Tower-Abyss-Recomp)** by crow15669 (and contributors), the PC
  port this is forked from. Its own README, with its credits, is [README-STAR-PC.md](README-STAR-PC.md).
- **Shadow Tower Abyss** by FromSoftware, and the authors of its 2011 English fan translation.
- **[PS2Recomp](https://github.com/ran-j/PS2Recomp)**, the static recompiler and PS2 runtime, and the forks named in
  [runtime/README.md](runtime/README.md); **[God Hand: Rearmed](https://github.com/God-Hand-Rearmed/God-Hand-Rearmed)**,
  whose runtime and PCSX2 renderer build STAR started from.
- **[PCSX2](https://github.com/PCSX2/pcsx2)**, whose GS renderer draws the picture.
- **[mesa-switch](https://github.com/danfromtico/mesa-switch)** by danfromtico: Mesa's NVK Vulkan driver on Horizon,
  and **[Mesa](https://mesa3d.org)** itself.
- **[libmpeg2](https://libmpeg2.sourceforge.io/)**, the movie decoder on the Switch.
- **[devkitPro](https://devkitpro.org/)** (devkitA64, libnx) and the Atmosphère and homebrew-menu developers.
- The Switch toolchain file comes from the Demon's Souls Switch port and its lineage (the Far Cry 3 port,
  skate3recomp-nx, StevensND). [sse2neon](https://github.com/DLTcollab/sse2neon) translates the x86 SIMD code.

## Licence

GNU General Public License, version 3 ([LICENSE](LICENSE)), like STAR, PS2Recomp and PCSX2. Third-party licences:
[docs/licenses](docs/licenses/README.md), [thirdparty/README.md](thirdparty/README.md) (libmpeg2 is
GPL-2.0-or-later), and Mesa's own licences in the mesa-switch repository.
