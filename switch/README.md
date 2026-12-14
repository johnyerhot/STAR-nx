# STAR on the Nintendo Switch (homebrew .nro) — work in progress

A native Switch build of STAR: the same recompiled game, runtime and PCSX2 GS, compiled for the Switch's
Cortex-A57 with devkitA64 + libnx. No emulation and no Linux on the Switch. For personal use: you build it from your
own disc image (docs/BUILDING.md) and copy the .nro to your SD card.

## How the port is put together

| Piece | On the Switch |
|---|---|
| SSE intrinsics (runtime, generated code) | `include/x86-intrinsics/`: `immintrin.h`, `smmintrin.h`... each include sse2neon (v1.8.0, MIT). The runtime's own sources stay unchanged |
| raylib (window, gamepad, audio, clock) | `raylib_nx/`: raylib 5.5's `raylib.h` (zlib) with the functions STAR calls implemented on libnx: HID gamepad (positional: B = Cross, A = Circle, Y = Square, X = Triangle), audout for the 48 kHz stream, `appletMainLoop` for quitting. No window: the GS presents itself |
| GS renderer | PCSX2's Vulkan renderer linked in (`thirdparty/pcsx2-gs`, `NINTENDO_SWITCH` branch) on Mesa's NVK driver for Horizon, as the Demon's Souls Switch port uses it: static `libvulkan.a` (a copy with its `vk*` functions renamed `nvk_vk*`, since PCSX2 keeps function pointers of those names), `VK_NN_vi_surface` on the default NWindow (`WindowInfo::Type::Horizon`). PCSX2's NEON `GSVector` headers (upstream, same commit) and its C++ rasterizer instead of the x86 JIT; shaderc built from source and linked in; `compat/switch/` has the Horizon versions of `common/Linux` and a cpuinfo stand-in. The runtime's backend runs its Linux code with stand-ins (`gs_pcsx2_backend.cpp`, `PS2X_PCSX2GS_SWITCH`). Shaders read from `resources/` next to STAR.nro |
| Toolchain | `cmake/switch-toolchain.cmake`, from the Demon's Souls Switch port (GPL-3.0 lineage: Far Cry 3 port, skate3recomp-nx, StevensND) |

## Building (so far)

Inside the `devkitpro/devkita64` Docker image, with the repository mounted at `/w`:

```
cmake -S . -B build-switch -G Ninja -DCMAKE_TOOLCHAIN_FILE=/w/switch/cmake/switch-toolchain.cmake -DCMAKE_BUILD_TYPE=RelWithDebInfo
ninja -C build-switch star star-loader
```

Mesa NVK for Horizon (`lib/libvulkan.a`) is expected at `/nvk` (`STAR_NVK_SDK`): mount the Demon's Souls port's
`nvk-sdk` there (`docker run -v .../nvk-sdk:/nvk:ro ...`).

## Running it

`build-switch/sd/switch/STAR/` is the SD card's `switch/STAR/` folder: `STAR.nro`, `STAR settings.ini` (1x, smooth
motion off) and `netlog.txt`. Put the disc image (`.chd` or `.iso`) in the same folder; an `.iso` is used before a `.chd` (the CHD's reads hitch).

- Start it in full-RAM mode (hold R while starting a game, or a forwarder), not from the album applet.
- `netlog.txt` holds `<PC address>:<port>`: the log goes to a TCP listener there (any `nc -lk <port> > log` will do).
  Without the file it goes to `logs/play_last.log` on the SD card (slower: every line is a card write).
- Put PCSX2's `resources/` folder (`thirdparty/pcsx2-gs/resources`) in the same folder: the GS reads its shaders
  there. `PS2X_GS_RENDERER=null` (as an `--env` or in the settings) runs without drawing.

## Remote test runs

`star-loader.nro` (build target `star-loader`) runs STAR builds sent over the network, one after another:

1. On the Switch: `switch/star-loader.nro` on the SD card, started from the homebrew menu in full-RAM mode (hold R on
   a game), sys-clk as wanted. It shows its address and waits on port 28771.
2. Here: `python3 -I switch/bench.py <Switch address> --nro build-switch/bin/STAR.nro --bench 60 --walk`
   sends the build and its `prof_syms.txt`; STAR loads the quick save state 20 s after the start, settles 8 s, measures
   60 s (walking forward and back with `--walk`), reports and closes, and the loader waits for the next one.
   `--env NAME=VALUE` sets a runtime option for that run (e.g. `--env PS2X_INTC_SPIN_SKIP=0`). Without `--nro` the
   STAR.nro already there runs.
   `--put LOCAL:REMOTE` copies a file or folder to `sdmc:/switch/REMOTE` first (the loader's `STARFILE` request), e.g.
   `--put thirdparty/pcsx2-gs/resources:STAR/resources`; with `--put-only` nothing is started.
3. The script follows the run's network log (`netlog.txt`) and prints the speed over the measured seconds and the
   profile of each busy thread.

In play: tap Minus = Pause, Minus + L = save state, Minus + R = load state.

## Status

- [x] Runtime, IOP and the raylib stand-in compile for the Switch
- [x] Recompiled game code compiles for the Switch (18,600 files, ~30 min on 6 cores, no errors)
- [x] STAR's own layer (`src/`) links into `build-switch/bin/STAR.nro` (null GS, sound, network log)
- [x] ...and it boots on the Switch; in-game at 23 of 30 game frames a second (sys-clk 1785 MHz), VU1-bound
- [x] PCSX2's GS on NVK (Vulkan): draws in-game, the default; 23.7 game frames a second, still VU1-bound
- [x] VU1, IOP and EE optimizations: 29.5 of 30 game frames a second in-game (1785 MHz). Details and next steps: NOTES.md
- [ ] Controls for the hotkeys (F2 menu, save states), Switch defaults
