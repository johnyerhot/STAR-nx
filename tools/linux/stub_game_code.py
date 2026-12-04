"""Writes a stand-in for the recompiled game code, so STAR builds without a disc (a check of the build on a new system).

    python -I tools/linux/stub_game_code.py <folder>
    cmake -S . -B build/stub -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DSTAR_GENERATED_DIR=<folder>
    cmake --build build/stub --target star

The real generated/ folder comes from your own disc image (python -I tools/build.py generate) and holds the game's
code translated to C++. This one holds only what STAR links against: the function table's globals (empty, one slot)
and the two headers the precompiled header names. A STAR built on it opens its launcher and stops at the first game
function; it can never play the game. The folder gets a STAR_STUB marker, and src/CMakeLists.txt then writes
STUB-GAME-CODE.txt next to the program.

From God Hand: Rearmed's tools/linux/stub_game_code.py (GPL-3.0).
"""
import sys
from pathlib import Path

HEADER = '#pragma once\n#include <cstdint>\n#include "ps2_runtime.h"\n'

REGISTER = """// Stand-in written by tools/linux/stub_game_code.py: no game code, only what STAR links against.
#include "ps2_runtime.h"
#include <ps2_recompiled_functions.h>

extern const uint32_t g_ps2RecompiledFunctionTableBase = 0x100000u;
extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0x100004u;
extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = 1u;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[1u] = {};
"""

MARKER = "This folder is a stand-in written by tools/linux/stub_game_code.py, not the game's recompiled code.\n"

FILES = {
    "ps2_recompiled_functions.h": HEADER,
    "ps2_recompiled_stubs.h": HEADER,
    "register_functions.cpp": REGISTER,
    "STAR_STUB": MARKER,
}


def write(folder: Path) -> None:
    folder.mkdir(parents=True, exist_ok=True)
    if (folder / "register_functions.cpp").exists() and not (folder / "STAR_STUB").exists():
        # Never overwrite real generated code (build.py generate's output).
        raise SystemExit(f"{folder} holds real generated code (no STAR_STUB marker); not touching it")
    for name, text in FILES.items():
        path = folder / name
        if not path.exists() or path.read_text() != text:  # unchanged files keep their time: no rebuild
            path.write_text(text)


def main(argv):
    if len(argv) != 2:
        print(__doc__.strip().splitlines()[2].strip())
        return 2
    write(Path(argv[1]))
    print(f"stand-in game code: {argv[1]}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
