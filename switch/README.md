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

## Status

- [x] Runtime, IOP and the raylib stand-in compile for the Switch
- [x] Recompiled game code compiles for the Switch (18,600 files, ~30 min on 6 cores, no errors)
- [ ] STAR's own layer (`src/`) and an .nro that boots, logs over nxlink and plays sound (null GS)
- [ ] Frame times measured on the Switch: the go/no-go for the rest
- [ ] PCSX2's GS on NVK (Vulkan), shaders compiled ahead of time
- [ ] Controls for the hotkeys (F2 menu, save states), Switch defaults
