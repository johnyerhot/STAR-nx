# STAR on the Nintendo Switch (homebrew .nro) — work in progress

A native Switch build of STAR: the same recompiled game, runtime and PCSX2 GS, compiled for the Switch's
Cortex-A57 with devkitA64 + libnx. No emulation and no Linux on the Switch. For personal use: you build it from your
own disc image (docs/BUILDING.md) and copy the .nro to your SD card.

## How the port is put together

| Piece | On the Switch |
|---|---|
| SSE intrinsics (runtime, generated code) | `include/x86-intrinsics/`: `immintrin.h`, `smmintrin.h`... each include sse2neon (v1.8.0, MIT). The runtime's own sources stay unchanged |
| raylib (window, gamepad, audio, clock) | `raylib_nx/`: raylib 5.5's `raylib.h` (zlib) with the functions STAR calls implemented on libnx: HID gamepad (positional: B = Cross, A = Circle, Y = Square, X = Triangle), audout for the 48 kHz stream, `appletMainLoop` for quitting. No window: the GS presents itself |
| GS renderer | PCSX2's Vulkan renderer on Mesa's NVK driver for Horizon, as the Demon's Souls Switch port uses it (static `libvulkan.a`, `VK_NN_vi_surface` on the default NWindow) — not done yet |
| Toolchain | `cmake/switch-toolchain.cmake`, from the Demon's Souls Switch port (GPL-3.0 lineage: Far Cry 3 port, skate3recomp-nx, StevensND) |

## Building (so far)

Inside the `devkitpro/devkita64` Docker image, with the repository mounted at `/w`:

```
cmake -S . -B build-switch -G Ninja -DCMAKE_TOOLCHAIN_FILE=/w/switch/cmake/switch-toolchain.cmake -DCMAKE_BUILD_TYPE=RelWithDebInfo
ninja -C build-switch ps2_runtime ps2_iop raylib star_game_code star_game_code_huge star_vu1_code
```

## Running it (first test: no picture yet)

`build-switch/sd/switch/STAR/` is the SD card's `switch/STAR/` folder: `STAR.nro`, `STAR settings.ini` (1x, smooth
motion off) and `netlog.txt`. Put the disc image (`.chd` or `.iso`) in the same folder; the first one found is used.

- Start it in full-RAM mode (hold R while starting a game, or a forwarder), not from the album applet.
- `netlog.txt` holds `<PC address>:<port>`: the log goes to a TCP listener there (any `nc -lk <port> > log` will do).
  Without the file it goes to `logs/play_last.log` on the SD card (slower: every line is a card write).
- `PS2X_GS_RENDERER=null` (switch/star_switch.cpp): nothing is drawn yet. The screen stays black while the game runs;
  the log shows it running (`[threads]`, the frame pacing).

## Remote test runs

`star-loader.nro` (build target `star-loader`) runs STAR builds sent over the network, one after another:

1. On the Switch: `switch/star-loader.nro` on the SD card, started from the homebrew menu in full-RAM mode (hold R on
   a game), sys-clk as wanted. It shows its address and waits on port 28771.
2. Here: `python3 -I switch/bench.py <Switch address> --nro build-switch/bin/STAR.nro --bench 60 --walk`
   sends the build and its `prof_syms.txt`; STAR loads the quick save state 20 s after the start, settles 8 s, measures
   60 s (walking forward and back with `--walk`), reports and closes, and the loader waits for the next one.
   `--env NAME=VALUE` sets a runtime option for that run (e.g. `--env PS2X_INTC_SPIN_SKIP=0`). Without `--nro` the
   STAR.nro already there runs.
3. The script follows the run's network log (`netlog.txt`) and prints the speed over the measured seconds and the
   profile of each busy thread.

In play: tap Minus = Pause, Minus + L = save state, Minus + R = load state.

## Status

- [x] Runtime, IOP and the raylib stand-in compile for the Switch
- [x] Recompiled game code compiles for the Switch (18,600 files, ~30 min on 6 cores, no errors)
- [x] STAR's own layer (`src/`) links into `build-switch/bin/STAR.nro` (null GS, sound, network log)
- [ ] ...and it boots on the Switch
- [ ] Frame times measured on the Switch: the go/no-go for the rest
- [ ] PCSX2's GS on NVK (Vulkan), shaders compiled ahead of time
- [ ] Controls for the hotkeys (F2 menu, save states), Switch defaults
