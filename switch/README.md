# Building STAR-NX (STAR on the Nintendo Switch)

You build `STAR.nro` yourself, from your own disc image: no built `.nro` is ever published (it would contain the
game's recompiled program; see the [README](../README.md)). The steps below run on an x86-64 Linux PC. Tested on
Debian 13 with Docker.

## What you need

- **Docker** (the Switch build and the Mesa build run in containers). The commands below use `docker`; put `sudo`
  in front if your user is not in the `docker` group.
- What STAR's own Linux build needs (step 2): CMake 3.21+, Ninja, GCC 13+ or Clang 17+, Python 3, Git, the X11 /
  Vulkan / sound development packages listed in [docs/BUILDING.md](../docs/BUILDING.md#linux), and a display with
  Vulkan (or `xvfb-run` with Mesa's software Vulkan) for one 40-second run.
- About 30 GB of free disk space and about 12 GB of RAM.
- **Your own disc image** of SLPS-25217 with the 2011 English fan translation patch, as an `.iso` (convert a `.chd`
  once with `chdman extractdvd -i game.chd -o game.iso`, from MAME's tools).
- A Switch with Atmosphère and the homebrew menu.

## 1. The Vulkan driver: Mesa NVK for the Switch (once)

STAR draws with PCSX2's Vulkan renderer. On the Switch the Vulkan driver is Mesa's NVK, ported to Horizon by
danfromtico ([mesa-switch](https://github.com/danfromtico/mesa-switch)), linked into the `.nro` as one static
library. STAR-NX is built against commit `4a04094393d` with a small patch (`switch/nvk/mesa-switch.patch`): three
build fixes for Linux hosts (the Rust ARM64 target in the Docker image, and the Switch `rustc` wrapper installed
under its own name so it doesn't replace the native one) and `-O2` instead of `-O1`.

```
git clone https://github.com/danfromtico/mesa-switch
cd mesa-switch
git checkout 4a04094393d
git apply /path/to/STAR-Shadow-Tower-Abyss-NX/switch/nvk/mesa-switch.patch
./build-switch.sh            # Docker; builds its own image the first time. Takes a while.
mkdir -p ../nvk-sdk/lib ../nvk-sdk/include
cp builddir-switch/src/nouveau/vulkan/libvulkan.a ../nvk-sdk/lib/
cp -r include/vulkan include/vk_video ../nvk-sdk/include/
```

`nvk-sdk/` (about 125 MB) is what the STAR-NX build needs. Keep it; it only has to be built again for a newer Mesa.

## 2. Recompile the game from your disc (on the PC)

This is STAR's own Linux build, steps and all: [docs/BUILDING.md, Linux](../docs/BUILDING.md#linux). From the
repository's folder:

```
mkdir -p game
python3 -I tools/iso_extract.py "<your disc image>.iso" SLPS_252.17 game/SLPS_252.17
python3 -I tools/build.py recomp
python3 -I tools/build.py generate
python3 -I tools/build.py vu
python3 -I tools/build.py build
python3 -I tools/build.py boot --iso "<your disc image>.iso" --seconds 40
python3 -I tools/build.py vu
python3 -I tools/build.py build
```

Without a desktop (a server, a container), run the `boot` step headless on Mesa's software Vulkan:
`VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json xvfb-run -a python3 -I tools/build.py boot ...` (the file is
`lvp_icd.x86_64.json` on some distributions; Debian: packages `xvfb` and `mesa-vulkan-drivers`). `STAR_JOBS=<n>`
sets the compile jobs: about 2 GB of RAM each.

What the Switch build takes from it is `generated/`: the recompiled game code (`generate`) and the compiled graphics
microcode in `generated/vu1/` (`vu`, complete only after the `boot` run). The PC build of STAR that comes out of it
also works on the PC.

## 3. Build STAR.nro

In devkitPro's Docker image, with the repository mounted at `/w` and `nvk-sdk/` at `/nvk`:

```
docker run --rm -v "$PWD":/w -v /path/to/nvk-sdk:/nvk:ro -w /w devkitpro/devkita64 \
    cmake -S . -B build-switch -G Ninja -DCMAKE_TOOLCHAIN_FILE=/w/switch/cmake/switch-toolchain.cmake -DCMAKE_BUILD_TYPE=RelWithDebInfo
docker run --rm -v "$PWD":/w -v /path/to/nvk-sdk:/nvk:ro -w /w devkitpro/devkita64 \
    ninja -C build-switch star
```

The first build compiles the ~18,600 game files for ARM64: about half an hour on 6 cores. The result is
`build-switch/bin/STAR.nro`.

## 4. Onto the SD card

Make `sdmc:/switch/STAR/` hold:

| File | From |
|---|---|
| `STAR.nro` | `build-switch/bin/` |
| `STAR settings.ini` | `switch/sd/` (the Switch defaults: the PS2's resolution, 30 fps) |
| `resources/` | `thirdparty/pcsx2-gs/resources/`, the whole folder (the renderer's shaders and font) |
| your disc image | the `.iso`, any name; the first one found there is used |

Start the homebrew menu in **full-RAM mode** (hold R while starting any game), then start STAR. From the album
applet there isn't enough memory. The first start prepares the renderer's shaders, so it is slower.

Memory card saves and save states are kept in the same folder (`memcards/`, `states/`). Controls are in the [README](../README.md#playing).

## Options

`STAR settings.ini` is STAR's settings file (its comments explain each line). Lower-level runtime options are
environment variables: their Switch defaults are set in `switch/star_switch.cpp` (`defaultEnv`), and `bench.py --env`
sets them for a test run. A few:

- `STAR_NATIVE_MPEG=0`: decode the movies the PS2 way, on the emulated IPU (slow; for comparison).
- `PS2X_ROTATE_SPIN_SKIP=1`: skip the time threads spend only yielding to each other, everywhere (it is always on
  while a movie plays; in gameplay it is being tested).
- `netlog.txt` in the folder, holding `<PC address>:<port>`: the log goes over the network to a listener there
  (`nc -lk <port> > star.log`) instead of `logs/play_last.log` on the SD card.

## How the port is put together

| Piece | On the Switch |
|---|---|
| SSE intrinsics (runtime, generated code) | `include/x86-intrinsics/`: `immintrin.h`, `smmintrin.h`... each include sse2neon (v1.8.0, MIT). The runtime's own sources stay unchanged |
| raylib (window, gamepad, audio, clock) | `raylib_nx/`: raylib 5.5's `raylib.h` (zlib) with the functions STAR calls implemented on libnx: HID gamepad (positional: B = Cross, A = Circle, Y = Square, X = Triangle), audout for the 48 kHz stream, `appletMainLoop` for quitting. No window: the GS presents itself |
| GS renderer | PCSX2's Vulkan renderer linked in (`thirdparty/pcsx2-gs`, `NINTENDO_SWITCH` branch) on Mesa's NVK for Horizon: static `libvulkan.a` (a copy with its `vk*` functions renamed `nvk_vk*`, since PCSX2 keeps function pointers of those names), `VK_NN_vi_surface` on the default NWindow. PCSX2's NEON `GSVector` headers and its C++ rasterizer instead of the x86 JIT; shaderc built from source and linked in; `compat/switch/` has the Horizon versions of `common/Linux` and a cpuinfo stand-in. Shaders are read from `resources/` next to STAR.nro |
| Movies | `src/star/native_mpeg.cpp`: the MPEG-2 video decoded with libmpeg2 (`thirdparty/libmpeg2`) in place of the game's IPU-driven decoder |
| Start-up | `star_switch.cpp`: folder, disc image, the Switch's defaults, 16 MB thread stacks, network log |
| Toolchain | `cmake/switch-toolchain.cmake`, from the Demon's Souls Switch port (GPL-3.0 lineage: Far Cry 3 port, skate3recomp-nx, StevensND) |

## Development: remote test runs

`star-loader.nro` (`ninja -C build-switch star-loader`) runs STAR builds sent over the network, one after another:

1. On the Switch: `switch/star-loader.nro` on the SD card, started from the homebrew menu in full-RAM mode. It shows
   its address and waits on port 28771.
2. On the PC: `python3 -I switch/bench.py <Switch address> --nro build-switch/bin/STAR.nro --bench 60 --walk`
   sends the build and its `prof_syms.txt`; STAR loads the quick save state 20 s after the start, settles 8 s,
   measures 60 s (walking forward and back with `--walk`), reports and closes. `--load-at -1 --press 8` starts from
   the boot instead (Circle past the memory card notice); `--env NAME=VALUE` sets an option for that run;
   `--put LOCAL:REMOTE` copies a file or folder to `sdmc:/switch/REMOTE` first.
3. The script follows the run's network log and prints the speed and the profile of each busy thread.

The loader can run STAR any number of times in a row (leave a few seconds between runs). If it stops answering,
restart it: close it from the Home menu and start it again. `--get REMOTE:LOCAL` and `--ls REMOTE` copy files from
`sdmc:/switch/` back (save states, memory cards) without starting a run.

Performance work, measurements and what was tried: [NOTES.md](NOTES.md).
