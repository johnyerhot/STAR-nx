#!/usr/bin/env bash
# Starts STAR (Shadow Tower Abyss recomp) on Linux: the launcher first (the disc image, presets and options), then the game.
# The disc image named in game/iso_path.txt is the launcher's choice until you pick one there.
# The run's log goes to build/bin/logs/play_last.log. F11 = full screen, F12 = the runtime debugger.
# (Linux counterpart of Start-STAR.cmd. In a release folder, run ./STAR next to this script's copy instead.)
set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BIN="$ROOT/build/bin"
[ -x "$BIN/STAR" ] || BIN="$ROOT"   # a release folder: STAR next to this script
if [ ! -x "$BIN/STAR" ]; then
    echo "STAR is not built yet: python3 -I tools/build.py build"
    exit 1
fi
if [ -z "${STAR_ISO:-}" ] && [ -f "$ROOT/game/iso_path.txt" ]; then
    STAR_ISO="$(head -n1 "$ROOT/game/iso_path.txt")"
    export STAR_ISO
fi
# Windows links STAR with a 16 MB main stack (deep guest call chains run on the host stack); Linux takes it from here.
ulimit -s 16384 2>/dev/null || ulimit -s unlimited 2>/dev/null || true
mkdir -p "$BIN/logs"
cd "$BIN" || exit 1
# The three runs before this one are kept (play_previous_1 is the newest).
for n in 2 1; do
    [ -f "logs/play_previous_$n.log" ] && mv -f "logs/play_previous_$n.log" "logs/play_previous_$((n + 1)).log"
done
[ -f logs/play_last.log ] && mv -f logs/play_last.log logs/play_previous_1.log
echo "STAR is running. This terminal shows the result when the game closes."
./STAR "$@" > logs/play_last.log 2>&1
code=$?
echo
echo "STAR closed (exit code $code). Log: $BIN/logs/play_last.log"
exit $code
