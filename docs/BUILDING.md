# Building STAR from source

Windows (below) and Linux ([Linux](#linux), at the end).

## What you need

- **Visual Studio 2022 Build Tools** (or Visual Studio 2022) with the "Desktop development with C++" workload,
  which brings MSVC, CMake and Ninja.
- **Python 3.**
- **Git** and an internet connection: the first configure downloads the libraries listed in
  `docs/licenses/README.md`.
- **Your own disc image** of Shadow Tower Abyss (SLPS-25217) with the 2011 English fan translation patch applied.
  The repository holds no game code or data: the game's program is recompiled from your disc.
- About 10 GB of free disk space.

## Steps

Run these from the repository's folder.

1. Copy the game's program off your disc image into `game\` (a folder git ignores):

   ```
   mkdir game
   python -I tools\iso_extract.py "<path to your disc image>.iso" SLPS_252.17 game\SLPS_252.17
   ```

2. Build the recompiler, recompile the game, compile its VU1 microcode, then build STAR:

   ```
   python -I tools\build.py recomp
   python -I tools\build.py generate
   python -I tools\build.py vu
   python -I tools\build.py build
   ```

   `generate` writes about 19,500 C++ files into `generated\`; the last step compiles them all, which takes the
   longest (about ten minutes on a 24-thread PC).

3. Finish the game's graphics microcode. The first build can only compile the part of it that is found in the
   program file; the rest is assembled by the game while it runs. Let the game run once, hidden, so that it writes
   the whole image out, then compile that and build again (quick this time):

   ```
   python -I tools\build.py boot --iso "<path to your disc image>.iso" --seconds 40
   python -I tools\build.py vu
   python -I tools\build.py build
   ```

   Skipping this leaves a third of the microcode interpreted: the game works but is slower, and its log says
   `[vu1-aot] ... the rest interpreted`.

4. The program is in `build\bin`: `STAR.exe`, `pcsx2gs.dll`, `SDL3.dll`, `shaderc_shared.dll` and `resources\`.
   Copy `STAR settings.ini` next to it, or let the launcher create one. `Start-STAR.cmd` in the repository's
   folder starts it with a log.

`boot` is also the way to check any build without a window: it runs hidden for the given time and prints the end
of its log. Exit code 124 means it was still running when the time was up, which is the good outcome.

## Making a release

`python -I tools\package.py` puts the program, the default settings file, a start script, the README and every
licence into `build\release\STAR-windows-x64` and zips it. Run it in a clean checkout: it refuses a settings file
that holds somebody's own disc image, preset or controls.

## After changing code

`python -I tools\build.py build` again. Two things to know before you start, both explained in
`docs/TECHNICAL_NOTES.md`:

- Do not edit a header that the generated code includes (`ps2_runtime.h`, `ps2_memory.h`, `ps2_vu1.h`,
  `ps2_vu1_hooks.h`), or all 19,500 files compile again.
- The program you recompile must be the exact one STAR is made for. Its SHA-256 is at the top of
  `docs/TECHNICAL_NOTES.md`; every hook address belongs to that file.

## Linux

x86-64 Linux with GCC 13+ or Clang 17+. The same steps as on Windows, with `python3` and `/` paths. Tested on
Debian 13 (trixie) with GCC 14.

### What you need

- CMake 3.21+, Ninja, a C/C++ compiler, Python 3, Git, an internet connection (the first configure downloads raylib,
  SDL3, ImGui, libchdr, shaderc and stb_image), and about 15 GB of free disk space.
- The X11, Vulkan, sound and D-Bus development packages. On Debian or Ubuntu:

  ```
  sudo apt install build-essential cmake ninja-build pkg-config python3 git \
      libx11-dev libxext-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libxss-dev libxkbcommon-dev \
      libwayland-dev libgl-dev libegl-dev libvulkan-dev libasound2-dev libpulse-dev libdbus-1-dev libudev-dev
  ```

  Fedora: `sudo dnf install gcc-c++ cmake ninja-build python3 git libX11-devel libXext-devel libXrandr-devel
  libXinerama-devel libXcursor-devel libXi-devel libXScrnSaver-devel libxkbcommon-devel wayland-devel mesa-libGL-devel
  mesa-libEGL-devel vulkan-loader-devel alsa-lib-devel pulseaudio-libs-devel dbus-devel systemd-devel`.
- To play: a GPU with a Vulkan driver (Mesa RADV/ANV, or NVIDIA's), and an X11 or Wayland desktop. On Wayland
  STAR runs through XWayland. PCSX2's renderer draws into an X11 window, and GLFW is put on X11 by itself when
  `$DISPLAY` is set.
- About 12 GB of RAM for the game-code compile. `STAR_JOBS=5` worked on 6 cores with 12 GB; set it lower if the
  compiler runs out of memory. The full compile took 45 minutes there (GCC 14).
- **Your own disc image** (SLPS-25217 with the 2011 English patch). The repository holds no game code or data.

### Steps

```
mkdir -p game
python3 -I tools/iso_extract.py "<path to your disc image>.iso" SLPS_252.17 game/SLPS_252.17
python3 -I tools/build.py recomp
python3 -I tools/build.py generate
python3 -I tools/build.py vu
python3 -I tools/build.py build
python3 -I tools/build.py boot --iso "<path to your disc image>.iso" --seconds 40
python3 -I tools/build.py vu
python3 -I tools/build.py build
```

`tools/build.py` runs CMake directly on Linux (no Visual Studio environment). `STAR_JOBS=<n>` sets the parallel
jobs. `boot` needs a display: on a machine without one, run it under `xvfb-run -a` with Mesa's software Vulkan
(`VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json`), or with `PS2X_GS_RENDERER=native` for the runtime's
own GS.

The program is in `build/bin`: `STAR`, `libpcsx2gs.so`, `libshaderc_shared.so.1`, `libSDL3.so.0` and `resources/`.
The program finds the libraries next to itself (RPATH `$ORIGIN`), so the folder can be moved. Start it with
`./start-star.sh` from the repository's folder. The script keeps the log in `build/bin/logs/play_last.log`, rotates
the three runs before it, and raises the stack limit to the 16 MB that Windows links in. Without a disc image chosen,
the launcher opens: drop the `.iso` or `.chd` file on its window, because there is no file dialog on Linux yet.

A `.chd` image plays as it is, but `tools/iso_extract.py` reads only ISO images. For step 1, make an ISO once with
MAME's `chdman` (Debian: `mame-tools`): `chdman extractdvd -i game.chd -o game.iso`.

### Without a disc: a build check

`tools/linux/stub_game_code.py` writes a stand-in for the recompiled code, so the whole program can be compiled and
linked on a new system:

```
python3 -I tools/linux/stub_game_code.py build/stub-generated
cmake -S . -B build/stub -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DSTAR_GENERATED_DIR=$PWD/build/stub-generated
cmake --build build/stub --target star
```

That STAR opens its launcher but cannot play the game (`STUB-GAME-CODE.txt` next to it says so).

### Not on Linux yet

The launcher's file dialog (drop the file on the window instead), the updater ("Updates are not built for this
system"), raw mouse input (mouse look uses the window's mouse movement instead), the host thread sampler (a debug
tool), and a release package.

