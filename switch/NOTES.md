# Switch port: working notes

Where the port stands, how to measure it and what is left. Build and run steps are in README.md.

## State (2026-12-13)

- **NEW BENCH STATE 2026-12-14 ~15:40 (combat):** an enemy in front, gun out; the old state ended in a movie. Bench with
  `--back` (the left stick half back the whole time; standing still, the enemy kills the player ~54 s in and the
  game-over screen spoils the figure). Baseline, build ad58e8f + `--back`: **26.43 / 26.57 / 26.73 fps** (avg 26.58),
  EE 94-97% for the first ~15 s, then 86-88% (sessions 20261214-154236/154420/154601). Handheld, CPU/GPU/memory
  1020/384/1331 MHz (the user's baseline from here on). Combat is much heavier than the old state (29.67): compare only runs on this state from here on.
- SPU2 on the combat state (Dec 14): PS2X_AUDIO_OFF=1 29.45 fps (ceiling), PS2X_SPU2_REVERB=0 27.4. Of the 48 voices
  ~42 are off with a pitch set and were stepped sample by sample (2M steps/s; ~4 voices sound). Off voices now move in
  address words (skipOffVoice) and through a whole advanceTo batch at once: 26.6 -> 26.9/27.2 (words only) ->
  **28.15 / 28.22 / 28.18 / 28.08** (batch; avg 28.16; the last two with the state loaded at 10 s, bench.py's default now).
  Steady part ~29 fps (57-59 flips/2 s); the first ~15 s after the load ~24. Batches: 12-19 samples per advanceTo. IOP thread: mixCore 33% -> 12%; skipOffVoice 7.5% and the batch scan 6.3% left (batches
  are short): next, catch off voices up only when something reads them.
- Game thread on the combat state (Dec 14): it is ~63% busy, not the limit; most of its waiting is the pacing spin
  (sched_yield) before the vblank. The limit is all five threads on three cores (~2.45 cores busy), so CPU saved on
  any thread counts. Its memcpy (5.9%) is the VIF1 chain gather: ~70 MB/s, ~27 chains/s of ~2.6 MB in ~11k pieces
  (a PS2X_COPY_STATS count, not kept); scratchpad DMA ~13 MB/s; GIF chains copy nothing. GS queue: raw GIF records
  now start 16-byte aligned (an Op::Pad record before them), so the GS thread no longer copies each packet to an
  aligned buffer for PCSX2's parser (half its memcpy): 28.3 fps (noise-level; kept). The GIF thread's own copy into
  the queue (Enqueue, ~38% of that thread) is next to look at.
- GIF thread zero-copy (Dec 14): ~33k raw GIF packets/s, ~70 MB/s, half <= 256 bytes. The GIF thread copied each
  into the GS queue: memcpy 38% of the thread plus ~25% in mutexUnlock (its release barrier waiting for those stores,
  not contention: the hot PC is right after the stlxr). Now the GIF thread lends each chunk's buffer
  (ps2xGsLendBegin/End): packets inside it go in the queue as {pointer, length} (Op::RawGifRef) and the buffer
  follows them (Op::FreeLent) back to a pool. **29.13 fps** (was ~28.2), EE 71-75% in the steady part.
  PS2X_GS_LEND=0 = copy as before.
- New bench state Dec 14 ~18:45 (an enemy hops about, does not attack): `--strafe` (left stick left 2 s, right
  2 s). 25.43 fps (lend on) / 25.58 (PS2X_GS_LEND=0): no difference here. EE 97%; threads not saturated (game 62%,
  IOP 52%, VU 31%, GS 29%, GIF 11%); the game thread is ~38% in sched_yield (the profiler now walks past it to name
  the loop).
- EE <-> IOP serialization (Dec 14, strafe state): the game thread's yields were joins on the IOP worker (EE join
  wait ~37%, IOP worker busy ~47%: they took turns). Once a frame the EE skips to the vblank and hands the IOP
  ~8.8M EE cycles at once (a frame of IOP time; posts >= 256k cycles 53/s), and the next RPC / SIF DMA waited it out.
  Fixes (runtime/ps2xIOP/src/iop_subsystem.cpp): isMemoryRange no join (25.72); IOP memory writes queued behind a
  running batch, applied in order with the EE cycles before them, onSifTransfer no wait while busy
  (PS2X_IOP_ASYNC_WRITES=0 off): 26.75 / 27.13; batches run in 131k-cycle slices and an RPC / the lag limit stops
  the batch at the next slice, the rest going back to pending (the IOP serves that RPC up to a frame behind in its
  time; PS2X_IOP_YIELD=0 off): **29.45 fps**, EE join wait 4.5%. PS2X_IOP_THREAD_STATS now also prints lag joins
  and big posts. Needs a listen (sound timing) and a play check (loads, CD streaming).
- Boat bench (Dec 14 ~19:20, user's new save: on a boat going down water, lots of effects; NO movement, plain
  bench.py): **22.53 fps**; the slow part is ~50 s, then 30 again. VU1-bound: VU thread 74% busy, game thread waits
  60% in asyncvif::sync; GS 26%, IOP 46%. One VU1 block, 0x8724A2B3A5BC150D (vu1_part_0002.cpp, pc 0xEC8.., 85 KB of
  code, hot samples over ~40 KB), is 39% of the VU thread. Its hottest PCs sit on rsqrtOp's FDIV/FSQRT, but an
  FRSQRTE + Newton version gave 22.3 (no gain; reverted): skid. Hot samples land on far-branch targets: I-cache
  pressure from the block's size is the next suspect (A57 L1I 48 KB).
  -Os for that file (85 -> 55 KB) gave 22.3 too: not I-cache. The real shape: the loop 0xF10..0xF98 (17 pairs,
  ~90% of the block) ran as three pieces because the ESADD at 0xF30 (an EFU op) always ended a segment; each edge
  stored/reloaded ~20 registers and redid the ready checks. vu1_recomp gEfuSeg (VU1_RECOMP_EFU_SEG=0 off): EFU ops
  (not WAITP) stand inside segments (sources written to memory first, the EFU-unit stall on its own line that a self
  loop never skips): the loop is one self-looping segment (37 self-looping segments, was 31). **23.93 fps**
  (was ~22.4). Retested the FRSQRTE rsqrt on top: 23.77, no gain again (the hot samples on its FSQRT/FDIV are skid).
  Kept-register rule relaxed (VU1_RECOMP_KEEP_STORED=0 off): a memory read of a written register is fine when the
  straight-line body stores the whole register there first (here the move at 0xF50, then the blend at 0xF90). Self
  loops keeping registers 31 -> 34, the boat loop among them: **24.92 fps**.
- Boat save re-taken (Dec 14 ~20:40; the old one was lost): baseline with 0134b6d (both recompiler changes) **24.48
  fps**, no movement; slow from the load to ~t=70 s. VU thread 74% busy, game thread waits 53% in asyncvif::sync;
  block 0x99DDE20EF2124EE1 (vu1_part_0002.cpp, the same vertex program) 33% of the VU thread. Not comparable with the old boat numbers.
  execLower was 12% of the VU thread, nearly all the loop's ESADD going through the interpreter's decode. vu1_recomp
  now computes ESADD/ERSADD/ELENG/ERLENG in place from the normalized copy (interpreter's formula and order) and
  queues it with efuQueue (commitEfu + queueP), no source write-back (VU1_RECOMP_EFU_NATIVE=0 off; 17 sites):
  **26.28 fps** (was 24.48).
  Tried, no gain (reverted): stq skipping the XGKICK sync for stores outside the packet once its EOP tag is known
  (25.6; the EOP tag is reached late, few stores qualify). Remaining VU thread (26.28 run): rsqrtOp 12% (skid,
  replacing it gave nothing twice), stq 9%, FMACs 9%, normalizeResult 8%, rmax 5.5%, commitEfu 4.5%; boat block
  47%, 0x18762BC77B2551D8 12.5%, 0x579C641A9C9A39D3 10%.
  VU thread priority: the game waits for VU1's job at every vblank (sceGsSyncPath, ~5.5 ms a frame) and with five
  busy threads on three cores the VU thread lost its core now and then. Switch now defaults
  STAR_CORES=VUThread=-1:0x2C (any core, ahead of libnx's default 0x3B; STAR_CORES set by hand replaces it):
  **27.5 fps** (26.92, 27.08 with it set by hand; was 26.28).
  Boat loop (0F10..0F98, a 19-pair vertex loop, ~27% of the VU thread) re-read nine ready cycles from memory on each
  pass: the loop-ready skip was off because vf23.x is written at the pass's end (MADD, latency 4) and read at its top.
  vu1_recomp now waits on the previous pass's write there (its cycle variable) and skips the rest
  (VU1_RECOMP_LOOP_CARRY=0 off; 12 reads in 3 loops): **27.95 fps**, game sync wait 22.5% -> 18.5% of its waits.
  Tried, no gain (reverted): normalizeOperand/normalizeResult/DIV/RSQRT branch-free (mask arithmetic; plain selects
  came back as branches): 27.53, VU thread +2%. The out-of-line common cases were predicted fine; the samples on
  far-branch targets after FSQRT/FDIV are not branch cost.
  Boat timeline (MTVU trace, 40-46 s, 27.2 fps run): one big VU1 job per frame, kicked 2.6 ms after the flip, runs
  28.2 ms (wall, VU thread alone); the EE syncs on it from ~5 ms before its end. The field-1 vblank is held until
  the job ends (fires 0.3 ms after it, ~14.4 ms late); the 10 ms catch-up then brings field 2 only 6.7 ms later:
  frame = 2.6 + 28.2 + 0.3 + 6.7 = 38 ms. With PS2X_MTVU_CATCHUP_MS=16 (the clamp) field 2 keeps its deadline
  (flip + 33.3) while the job ends by ~30.7 ms: 30 fps without a faster VU1. In a 30 fps game the late field-1
  vblank only shows the old image again. Tested: **29.8 fps** (60 flips in nearly every 2 s window); now the Switch
  default (PS2X_MTVU_CATCHUP_MS=16). User play check (Dec 15): audio fine, boat pretty smooth, one or two split-second
  hitches. Default build: 29.77. Those hitches: a few 2 s windows with vblanks 30-48 ms late (spikes, not steady
  overruns). Tried: clamp raised to 50 and 25 ms catch-up: 29.63, no gain (reverted; the spikes are past 25 too).
  Next: what the spike frames are (PS2X_VBLANK_WAIT_LOG=1, or a trace started at ~20 s), and VU1 job headroom.
- **Tunnel save (Dec 15): walls/floor missing at the screen's sides — fixed (ec78e55).** Not widescreen, not the
  fast FMACs: the ARM64 `signBitsRev` (ee5f3fd, Dec 13) dropped the MAC zero/sign bits of x, y and z in all
  compiled FMACs. In the drawing program (image 39813c50, entry 04b0) SUB.x vf31, vf31, vf1 (1.0 - 1.0) at 0x1138
  then gave no zero flag to FSAND at 0x1158, and the branch at 0x1168 skipped the triangles. Found with the new
  verifier tools (e558600): `--env PS2X_VU1_VERIFY=obs --env PS2X_VU1_VERIFY_BISECT=<entry> --env
  PS2X_VU1_VERIFY_STEP=1` (bisect over interpreted pair ranges, then a pair-by-pair lockstep against the interpreter
  that prints the first real divergence and the pending flag records); PS2X_VU1_INTERP_PCS=<entries> interprets
  whole programs for a visual check. Tunnel walk (`--walk`, handheld): 29.97 fps; user confirmed: no missing walls. Any other x/y/z flag reader
  (FMAND, FMEQ, branches on MAC/status) was wrong on the Switch before this too: other glitches since Dec 13 may be
  the same bug.
- **Memory card (Dec 15).** "No memory card" at boot and at save stations: the card path was made "absolute" by
  putting the working folder in front of sdmc:/... (sdmc:/switch/STAR/sdmc:/switch/STAR/memcards), so the card was never
  created (2bffb2b; device paths kept as they are, as on the Vita). Saving then took ~1 min: every 128-byte write was
  flushed to the SD card on its own -> card image in memory, written behind in one pass (28ebf35; ~10 ms per save
  now). Then ~20 s: the EE's time ran at ~28% while libmc's sceMcSync polled SifCheckStatRpc -> RPC busy-poll skip
  (c6927e7, PS2X_RPC_SPIN_SKIP=0 off): full emulated speed, ~10-12 s a save (the game's own pace; a faster-than-real
  card would be the next step).
- Bench save state changed 2026-12-13 ~14:50 (new quick save); compare only runs after that. fps below is flips per
  second over the measured window of the netlog (same as bench.py's figure when it prints one).

- In-game, walking, sys-clk 1785 MHz: **29.5–29.6 of 30 game frames a second** (99% of fields). Graphics: PCSX2's
  Vulkan GS on NVK, the default renderer.
- Stock clock (1020 MHz), same build: **23.3 game frames a second** (78% of fields). VU1-bound: VU1 busy 17.0k of
  29.0k samples, the EE waits 45% of its idle time in `asyncvif::sync` (for VU1). EE 10.3k, IOP 12.1k, GS 9.3k,
  GIF 2.4k. Three VU1 programs (fastBlock hashes 10711634961815289137, 11262513254852790305, 279811100552489364)
  are 57% of VU1. Log: netlogs/session-20261213-100632.log.
- After 35d9d88 (sticky status bits only where read): **25.7 fps at 1020 MHz**, VU1 −17% per frame. New VU profile
  (session-20261213-101427.log): MADD saturation check in fmacFastImpl ~14% (likely FMAC latency skid), memcpy 6%,
  qaddr 5%, readScene 5%, normalizeResult 3%, ready/stall bookkeeping (rmax, setReady4) ~5%.
- Busy samples per thread in a 60 s bench (~29,300 samples each = one full core):

  | Thread | Busy | Notes |
  |---|---|---|
  | VU1 | 12.6k | generated VU1 code; ~66% FMACs |
  | EE game | 8.6k | game code, scratchpad DMA memmove |
  | IOP | 8.4k | SPU2 mix, IOP interpreter |
  | GS | ~8.0k | mostly PCSX2's own work |
  | GIF | 1.3k | ~45% queue copy (memmove in Enqueue) |

  About 1.3 of the 3 cores in total. At 1785 MHz the limit is no longer total CPU but which thread holds up a frame.

- Handheld clocks (1020 / 384 / 1331 MHz), b8c180b: **29.25, 29.05, 29.24 fps** (docked 1020 / 768 / 1600: 29.67).
  Thread load as docked (GS 40%, VU 46%, EE 43%); the vblanks come up to ~13 ms late, past the 10 ms catch-up
  (session-20261213-174933.log).

- **Heavy room, Dec 15 evening (turn.state, `--turn`, handheld 1020):** baseline 25.47 / 25.83 / 25.67. Tried, no gain:
  GameThread at priority 0x2C as well as VUThread (24.52; that run hung the loader at its exit); GSThread behind the
  others (0x3D: 25.52); sharp shadows, shadows up close and shadow walls all off (25.87: the shadow work is not the
  cost). The profiler now also prints each thread's real CPU time (`cpu N%`, the kernel's tick count): "samples running"
  counts a thread that is ready but has no core. Real CPU: Game 80%, GS 71-74%, VU 65-67%, IOP 51-53%, GIF 5% (~2.78 of
  3 cores). The game thread does ~31 ms of work per 39 ms frame and waits ~12% (VU at the vblank ~5%, IOP RPC ~2%):
  30 fps needs ~15% less game-thread work. Its profile is flat: guest code ~55% (libvu0 sceVu0RotMatrixY/Z, MulMatrix,
  ecossin, ApplyMatrix ~8% together), callGuestFunction ~4-7% (its function-table load misses; TLS read of the jump
  serial), checkpoints ~5%, VIF1 chain gather memmove ~3%.
  libvu0 native (0a54494, star/native_vu0.cpp; STAR_NATIVE_VU0=0 off): sceVu0RotMatrixX/Y/Z, _sceVu0ecossin,
  MulMatrix, ApplyMatrix with the same ops, overflow paths, registers and checkpoints; STAR_NATIVE_VU0_CHECK=1 compared
  ~6M calls (whole R5900Context + output memory), 0 differ. Heavy room 25.47/25.83/25.67/25.55 (avg 25.63) ->
  25.9/26.0/26.05/26.38 (avg 26.08). Calls/s in the room: ecossin ~26k, RotY/Z ~12k each, ApplyMatrix ~18k.
  Tried, worse (reverted): g_guestJumpSerial as a relaxed global instead of thread_local (removes the
  __aarch64_read_tp call per guest call, but 25.55/25.53/25.63; perhaps a shared cache line).

  **Input lag (2026-12-16, 236ee52, 9f33a37).** Heavy room, right stick turns (bench `--lag`: 2 s still, 1 s right,
  2 s still, 1 s left; `--lag-right` / `--lag-left` one way only; the view swings onto walls then, so use `--lag`).
  Measure: `STAR_LAG_TRACE=1` prints on the steady clock: T = the walk hook (pad x, yaw), V = the camera a 3D job
  draws with (frame_double prepare), K/S/E = VIF job hand-over/start/end, J = a 3D job ran (its frame number),
  D = that number's marker went through the renderer, W = the worker's wait. Input -> D per turn from the log alone
  (no pictures needed). Pictures: PS2X_PCSX2_RING_SIZE=160x120 + RING_COUNT=2500, list.txt has each picture's
  `job N`; the slide of the view between pictures (column profile) gives the first moved picture.
  Found: the renderer is slower than the game in the room's wide views and the GIF queue (64 chunks / 150 ms) let the
  game run 3-4 frames ahead: ~45 ms each, turns ~250 ms in those views (~1 in 3-7 turns) against ~90 elsewhere.
  Fix: each 3D job is numbered in enqueue and a marker (kind 20) carries the number through the renderer
  (noteFrameDrawn); the worker holds a 3D job until the renderer is at most PS2X_GS_FRAMES_AHEAD frames behind
  (default 1; 0 = fully caught up; -1 = off), at most 100 ms. Input -> drawn: left 92 / right 98 ms (off: 90 / 256);
  fps 26.18/26.12 (off 26.02). 0 ahead: 21.8 fps and slower (113-122 ms). Early turn (default; STAR_EARLY_TURN=0
  off): the stick's yaw is added before the frame's logic, one frame (~38 ms) sooner. Tried, worse: waiting for the
  renderer before the pad read (the game builds a frame's lists during the next frame, so it held back the wrong
  frame: 25.55 fps, right turns 128 ms). Left: ~20 ms to the pad read, ~30 the game's own frame of delay, ~30 VU,
  15-45 drawing. Next lever: a stick live view (turn each job's camera by the stick at prepare time, like the
  mouse's low-delay look; the in-view margins must carry over).

  **Upstream 0.9.4-0.9.6 merged (2026-12-16).** README.md stays STAR-NX's; upstream's README changes are in
  README-STAR-PC.md. gs_threaded_backend.cpp and GSDeviceVK.cpp are LF here and CRLF upstream: merge them with the
  line ends stripped (git merge-file), or every line conflicts. Heavy room `--turn` 25.95/25.62/26.30 (before
  26.18/26.12), hallway `--walk` 30.37/30.27. Turn lag the same within the noise: 5 runs each, the turn lag lands in a
  fast (~85-95 ms) or a slow (~145 ms) mode per run and direction. Per-job J -> D (tools: drawlag.py turn lag,
  jobdraw.py J -> D and frames behind at the wait) median 20 ms before / 27 after, overlapping; no merged change
  explains it (the renderer's load clock reads, the shader-build and GPU-wait timers, the VIF helper fix for
  smooth-motion passes only). PS2X_PCSX2_KEPT_KICK=0 (upstream's early command-buffer send when pictures are left out)
  no better. Blind play test: "not a huge deal, pretty decent".

## Measuring

- Bench: `python3 -I switch/bench.py <switch-ip> --nro build-switch/bin/STAR.nro --bench 60 --walk
  [--env N=V] [--put L:R]`. Logs: `--logs <dir>` or `$STAR_NETLOGS` (default `netlogs/`).
- **Loader runs:** hbloader runs each .nro in the same process. Since 2026-12-15 the fast exit gives the GPU memory
  back (see Crashes) and runs no longer pile up: 5 runs in a row on one loader start, the same 193 MB reclaimed each
  time. Leave ~15 s between runs (a bench started while the last run is still closing gets no log).
  `--get REMOTE:LOCAL` / `--ls REMOTE` pull files (save states, cards) from `sdmc:/switch/` without a run.
- bench.py sends the prof_syms.txt next to the .nro; a copied .nro without one runs with the Switch's older symbols
  (fps right, profile names wrong). Copy prof_syms.txt along, or bench build-switch/bin/STAR.nro.
- PC samples for one thread: `--env STAR_PROF_PCS=<thread name>`; map the addresses with
  `/opt/devkitpro/devkitA64/bin/aarch64-none-elf-addr2line -e build-switch/bin/STAR -i -s -a -f` (in the docker image).
- Heavy room: `--turn` (turn right/left, step forward/back; 8 s loop) for fps, `--lag` (still / full right / still / full
  left; prints `[lag] input ... at <ns>`) with the recorder for input-to-picture time: ring list.txt lines carry
  `; at <ns> ns` on the same clock. Left turns measure cleaner than right (twice the picture change).
- `PS2X_IOP_THREAD_LOG=1`: per-IOP-thread run and idle cycles.
- PCSX2 GS options: `PS2X_PCSX2_<KEY>` (gs_pcsx2_backend.cpp `kOptions`).
- Build: `sudo docker run --rm -v "$PWD":/w -v <nvk-sdk>:/nvk:ro -w /w devkitpro/devkita64
  ninja -C build-switch star [star-loader]`. Editing `ps2_runtime.h`, `ps2_memory.h`, `ps2_vu1.h` or
  `ps2_vu1_hooks.h` rebuilds the ~18,600 game files (~30 min).
- Regenerating VU1 code after a `vu1_recomp` change (x86 host build in `build/`):
  ```
  cmake --build build --target vu1_recomp -- -j6
  rm -rf build/vu1_staging && mkdir build/vu1_staging
  LD_LIBRARY_PATH=build/bin build/runtime/ps2xTest/vu1_recomp build/vu1_images build/vu1_staging
  cp build/vu1_staging/*.cpp generated/vu1/
  ```

## What was done (from ~23 game fps)

| Change | Commit | Effect |
|---|---|---|
| INTC_STAT spin skip (guest vblank poll) | 6fc5cc8 | EE no longer spins ~70% |
| PCSX2 Vulkan GS on NVK; no VK memory budget; no Mesa shader disk cache | 1acb1f5, dd20d65, 619abae | picture |
| No full renormalization after generic EFU ops | 2a21148 | ~2% of VU1 |
| NEON sign tests in the FMAC path (`signAnyIn`, `signAllIn`, `signBitsRev`, `blendFull`) | ee5f3fd | 23 → 26 fps |
| Fast FMACs in flag-live segments (`VU1_RECOMP_LIVE_FASTV`, default on) | 13cbccc | → 28.4 fps |
| Fast record FMACs (`fmacFastF`, `fmacFastR`); heap skips memory a previous run left | 1cb2ed9 | → 29.1 fps; fixes the random crashes |
| IOP loop and SPU2 voice stepping cheaper; SPU2 inlining | 157064b, 3527535 | IOP −26% |
| VU1 self loops keep registers across passes (`VU1_RECOMP_LOOP_REGS`, default on) | b459f52 | VU1 −5.5% → 29.5 fps |
| EE checkpoints reuse their event deque | a83e900 | small |
| Sticky status only for images that read bits 6-11 (FSAND 0x001 does not) | 35d9d88 | stock 23.3 → 25.7 fps |
| MADD saturation check with `signAnyIn` instead of movemask | aea7d4e | stock 25.7 → 26.4 fps |
| No saturation check before a MADD's sum on ARM64 (select on the product after it) | 1ce3bc9 | stock 26.4 → 27.3 fps |
| No frame_double scene walk while smooth motion is off (~8% of the VU thread) | f9cf15f | stock 27.3 → 27.8 fps |
| EFU ops via efuLower (no genericLower syncing); no pipeline clears in resetScheduler | f37971d | stock 27.8 → 28.2 fps (28.2, 28.2, 27.9 in three runs) |
| Self loops skip the loop-top ready reads and the end-of-pass ready stores on the back edge (`VU1_RECOMP_LOOP_READY`, default on; 22 of 31 kept loops) | 2302325 | stock 28.41 → 28.69 fps (3 runs each, new save state); VU busy −2.4% |
| Late vblanks catch up 10 ms instead of 2 (`PS2X_MTVU_CATCHUP_MS`, Switch default 10) | 6a875cf | stock 28.67 → 29.67 fps (6 ms: 29.50). Found with the MTVU trace: one field in ~6 has a ~19 ms VU1 job, its vblank ~5 ms late, 3 ms lost for good at 2 ms |
| Fresh pad at the usual pad read (`STAR_FRESH_PAD`, default on with late input): heavy scenes never pass the late-read gate, so the pad still came from PADMAN's last poll; now the IOP is settled (`ps2x::pad::settleIop`: its batch stopped and its DMA done, backlog not run) and the pad as it is now goes in libpad's buffer | (this) | heavy room (`turn.state`) left turns 183/187 → 137–180 ms input to picture; full catch-up there cost 3 fps, settle ~0 |

**Accuracy trade to watch:** the fast FMACs drop sticky O/U flags and the MADD tiny-cancel case. If graphics glitch,
regenerate with `VU1_RECOMP_LIVE_FASTV=0`.

## Tried, no gain

- Dec 13, after f37971d (28.2 in one run): flush to zero (FPCR.FZ) for VU runs + divOp without normalizeResult: 27.3,
  VU work per frame up 7% (FZ changes what the VU code does; not kept, and the fast FMACs' comment assuming FTZ is not
  true on the Switch's VU thread). divOp with a branch-free normalization alone: 27.6. Same-build noise (f37971d:
  28.2, 28.2, 27.9) is about +-0.3 fps: a change under ~0.5 fps needs two runs or more. bench.py sometimes prints no summary (the "measuring end" marker lands inside a
  vblank-stats line); the flips rate can be taken from those lines.
- Dec 13, libraries and toolchain checked: GCC 15.2, newlib's memcpy is ARM's optimized-routines one, sse2neon 1.8.0
  (its slow ops already replaced in the hot VU paths), NVK the only Vulkan driver. Frame pointers off
  (`-DSTAR_SWITCH_FP=OFF`) + no FPCR write per GIF packet when the rounding mode stays: 28.51 fps vs 28.59 for the same
  build with them (one run each; that build's five runs: 28.45-28.84). No gain, and without frame pointers the
  profiler cannot tell waits from work, so they stay on. The FPCR skip is kept (GIF thread, fesetround was 3.4% of it).
  TLS reads (`-mtp=soft` is libnx's: each thread_local read is a call to __aarch64_read_tp, ~1.4% of the VU thread)
  come from per-run code, no single hot spot.
- MADD saturation check: a fused multiply-add in saturated lanes (lengthens the accumulator chain) and a select built
  from the product's sign bit gave nothing; the select on the product itself (1ce3bc9) did.
- Core placement `STAR_CORES=GameThread=0,GIFThread=0,VUThread=1,GSThread=2,IOPThread=2` (stock): 26.4 → 23.9 fps,
  GIF busy doubled. The default placement stays.
- `-O3` on VU1 code; a shorter IOP idle spin; `PS2X_MTVU_VBLANK_WAIT=0`.
- GS options: preloading 1 (same), preloading 0 (+20% GS), blending 0 (same). Defaults kept.
- The GIF→GS double copy: ~2% of a core in all. Removing it needs a different queue design. Not worth it now.
- Register caching across VU1 segments in general: entry/exit/stalls are only ~14% of VU1 time.

## Crashes and their causes (fixed)

- Crash in `nvInitialize`/`tmemCreate`/malloc, or no log at all: GPU memory from the previous run in the same process
  was still borrowed. Fix: STAR's own `__libnx_initheap` (switch/star_switch.cpp). `nvExit` at exit hangs, so the
  fast exit keeps the pause + unmap + `__libnx_exit` path.
- Loader needed a reset after 3 runs (4th crashed in nv init): each run left ~635 MB with the GPU service, and the
  heap had to start above it. Cause: the compositor still held the swapchain images, and nv's session was never
  closed (STAR holds one nv reference, the GPU driver another; one `nvExit` closed nothing). Fix (fast exit):
  NVK runtime shutdown, `nwindowReleaseBuffers` on the default window, `nvExit` until closed with libnx's wait for
  the transfer memory capped (`--wrap=tmemWaitForPermission`), all on a helper thread with a 4 s limit. The
  buffers' uncached mark stays; the next run's initheap takes it off (and flushes the range) and uses the memory.
  `STAR_EXIT_GPU=0` = old exit. Exit log: `[switch] exit: display released (0), GPU sessions closed, ...`.
- The crash report prints the heap bounds and the fault page's memory info. Allocator frames are skipped to name the
  real caller.

- Hallway light strips flickered while walking (2026-12-15): the PCSX2 GS's start-up options (precise depth, target
  boost / sharp shadows, no self shadow, shadow walls, DOF) were read from the environment by static initialisers.
  Linked statically on the Switch they ran before main() put STAR's defaults and the player's settings there, so
  precise depth stayed on (PC: off; the PC loads the GS with dlopen, after main) and its depth refit turned `zfloor`
  off for the strips, whose depth ties with the wall then passed and failed frame by frame. Fix:
  `pcsx2gs::ReadStartOptions()` at GS open (compat/Bridge.cpp). Measured with the picture recorder: 5-15 glow dips
  per 350 pictures before, 0 after (two runs). NOTE: sharp shadows, self shadows off and shadow walls now really
  apply on the Switch (they never did): watch shadows. Also on the exit: the window's lock and the nv close request
  and free no longer block (star_switch.cpp wraps).
- Flicker hunt tools (all off unless set): `PS2X_PCSX2_DRAW_STATS=1` (draws per field, early returns by line),
  `PS2X_PCSX2_DRAW_LOG=1` (per draw: what it reads, texture/palette hashes, uploads, final GPU config with iip/zfloor
  inputs), `PS2X_PCSX2_SOFTWARE=1` (PCSX2 software renderer, reference), `PS2X_PCSX2_TEX_BARRIERS=0/1`. Recorder on
  the Switch: `--env PS2X_PCSX2_RING=1 --env PS2X_PCSX2_RING_SAVE_AT=55:sdmc:/switch/STAR/ring` (folder must exist),
  then `bench.py --get STAR/ring:<dir>`.

## Next steps

0. **Done 2026-12-13 late: item 1 below found the missing fps** (vblank catch-up, 29.67 fps at stock). Trace how-to:
   `--env PS2X_MTVU_TRACE=32 --env PS2X_MTVU_TRACE_LOG=1` (200k events, ~13 s, printed to the log). The dump is long:
   the run froze at its exit when the dump was still going; let it finish (or end the bench later) and reset the
   loader after. Left: the ~19 ms VU1 job itself (still over a field), smooth motion with the 10 ms catch-up untested.
   0. **Plan as of 2026-12-13 (end of session).** At stock no thread is saturated (session-20261213-152117.log, 28.59
   fps): IOP 51%, VU1 44% (97% of its waits are for the next job), EE 42% (waits: vblank pacing 48%, yield 29%,
   `asyncvif::sync` on VU1 20%, ~11% of wall time), GS 39%, GIF 14%. About one field in 2 s is dropped, a few ms
   late: the serial chain EE -> VIF/VU1 -> GIF -> GS runs long in some frames, not a throughput limit. Order:
   1. Timeline of the late frames (PS2X_MTVU_TRACE / PS2X_MTVU_STATS, [vblate] lines): which stage holds a late
      frame. 1-2 runs, no code.
   2. The EE's waits for VU1 (asyncvif::sync sites): a wait that is not needed lets the two overlap. Likely the
      biggest lever; accuracy risk.
   3. VU1 work: static ready tracking for non-loop segments (rmax ~5% of VU; recompiler only, low risk); the PATH1
      double copy (parked: needs a PATH1 arena of blocks the GIF chunks reference, ps2_vu1.h + async VIF + pass
      helpers + GIF loop, full rebuild, ~+0.5 fps); stq, divOp.
   4. EE: callGuestFunction ~6%, scratchpad DMA copy, m_ioRegisters (full rebuild).
   5. Core contention: 5 busy threads on 3 cores; SPU2 mix + reverb ~40% of the IOP thread.
1. **Stock clock (1020 MHz) is ~28 fps, VU1-bound** (2026-12-13; the EE waits in `asyncvif::sync`). ~7% more off the
   VU1 path is needed for 30. `seg_1C80` of program 0x61517E43733693C9 (vu1_part_0004.cpp, a per-vertex self loop) is
   30% of the VU thread; inside it divOp (1/w) ~14%, stq/xgkickSync. The remaining per-instruction costs are each
   likely under the +-0.3 fps noise. Ready tracking on self-loop back edges is done (+0.3 fps, not the ~10% the
   profile suggested: those loads hit cache).
   VU thread PC profile after 2302325 (session-20261213-150921.log, 28.71 fps): stq ~11% (real VU memory stores and
   partial-dest read-modify-writes), memcpy 8% (5% is the PATH1 packet copied a second time: VU memory ->
   m_xgkick.packet in xgkickAdvance, then the whole packet -> the GIF chunk in asyncvif::submitGif; chunks are already
   recycled, so it is the copy itself), divOp 6% (the fdiv's first consumer, normalizeResult, takes the samples),
   rmax in non-loop segments 5%, VIF unpack 4%. Candidate: build the PATH1 packet straight in the GIF chunk (one copy
   fewer on the VU thread; the PATH1 filter's in-place edit and before/extra packets need care).
2. VU1: stall checks at loop tops; register keeping for segments that are not self loops.
3. EE: scratchpad DMA memmove (real work); `m_ioRegisters` is an unordered_map in a protected header (full rebuild).
6. **Intro videos: solved 2026-12-14 (c7f690f, default on the Switch).** sceMpegGetPicture is replaced by libmpeg2
   0.5.1 (thirdparty/libmpeg2, src/star/native_mpeg.cpp; output identical to the game's decoder on a PC). Opening
   movie from boot: 60 fields/s (was 16.2), EE ~53-65% busy, smooth picture and good audio (user), all 2265 pictures,
   the change to the title screen fine (session-20261214-083759.log). Needs the rotation spin skip: without it 12 fields/s
   (EE 99%); native_mpeg.cpp turns it on while a movie plays (Dec 14: 60 fields/s with no options,
   session-20261214-101326.log). PROLOGUE/ENDING not tried yet. STAR_NATIVE_MPEG=0 brings back the emulated decoder.
   Dec 14: movies could not be skipped with the native decoder: the feed loop FUN_001ecab0 calls its pad skip check only
   once mp->frameCount (mp+8) >= 11, and only the library's _decodeOrSkipFrame set it. native_mpeg.cpp now sets it
   (picture index): Circle at 25 s ended the intro after 353 pictures, on to the title screen (session-20261214-152419.log). History below.
   Old: ~1/10 speed (session-20261213-175908.log, quick save state in an intro video; bench --bench 30, no
   --walk): 13 fields per 2 s, each ~170 ms late, EE 98% busy, no disc/VU/sync time. Game-thread PCs: EE scheduler
   bookkeeping ~45% (checkpointDue 8.5%, atomic loads ~13%, accountCycles 4.5%, processPendingEvents,
   dispatchGsInterrupt, loadSharedVu0Random, the m_ioRegisters hash lookups, eeCheckpoint*), the IPU decoder ~19%
   (bit_peek 6.1%, idct_8x8 5.7%, decode_macroblock ~5%, csc_pixel 3%, emit_rgb 1%), the rest the SDK's MPEG code
   (_doMC, _sysbitFlush). Reading: the MPEG library polls IPU/DMA status while it waits, each poll a guest call +
   checkpoints + hash lookup that moves emulated time a little: emulated time crawls. Plan: (1) a spin skip for those
   polls (as the INTC_STAT one, 6fc5cc8): first a run logging which register is polled; (2) fixed-point IDCT, cheaper
   bit reader, NEON CSC; (3) m_ioRegisters (full rebuild).
   Dec 13 later: not register polling (PS2X_IO_READ_HIST printed nothing: < ~80k I/O reads/s). PS2X_SCHED_STATS=1:
   ~300k scheduler-loop calls/s, emulated EE ~30M cycles/s (10%). Cause of the calls: the SDK's MPEG bit reader
   tail-jumps (J _sysbitFlush etc.) and dispatchGuestBranch(DirectJump) unwound to the scheduler loop for each.
   Calling tail-jump targets directly (PS2X_EE_TAIL_JUMPS=1, opt-in) halved the calls (~130k/s) but the video did not
   speed up (~14 fields / 2 s). New game-thread profile (session-20261213-185844.log): checkpointDue 20% + accountCycles
   6.5% (its full path, not the deferral), IPU decode ~28% (decode_macroblock 8.4, bit_peek 7.7, idct 7.3, csc 4.8).
   That explains ~2x, not 10x: likely a guest loop waiting on something in RAM, each pass a checkpoint and little
   emulated time. Next: a guest-PC histogram at the checkpoints' full path (which guest loop), read that MPEG code, and
   skip the wait like INTC_STAT; then the decoder. The quick save state on the SD card is in an intro video.
   Dec 13 evening: no single guest wait loop. Guest-PC histogram at checkpointDue's full path (PS2X_CKPT_PC_HIST=1,
   also prints why each deferral window ended): ~1.4M full checkpoints/s at ~17 cycles each, spread over the MPEG
   code. Cause: no EE timer interrupt is armed in the video, the timer budget is UINT64_MAX and m_eeCycle + budget
   wrapped below m_eeCycle, so no checkpoint was ever deferred. Fixed (distances compared): ~130k full/s, windows 256
   cycles, video 5.2 -> 6.9 fields/s (session-20261213-191125.log; 60 is full speed). Emulated EE still ~30M cycles/s,
   game thread 97% busy, profile now flat: IPU decode ~17% (decode_macroblock 6.3, bit_peek 5.5, emit_rgb 3.0,
   ipu_command 1.5), scheduler loop ~15% (run 4.5, processPendingEvents 4.6, dispatchGsInterrupt 2.2 + GS serials 1.9,
   GuestThread hash find 1.7), callGuestFunction 4.4 + function lookups ~3, the SDK's MPEG/bit-reader guest code the
   rest. Needs ~8x more: no one fix. Ideas: IPU decode on its own thread (the EE waits on it anyway?), why the
   scheduler loop iterates so much in the video (PS2X_SCHED_STATS), dispatchGsInterrupt per pending event. The in-game
   walk bench was not rerun (the SD quick state is in the video); the fix only changes runs with no EE timer interrupt.
   Dec 13 night: PS2X_IPU_STATS=1. ~6-8 pictures/s decoded (CSC 6-8/s), 30 needed; FDEC 50-77k/s, nearly all FDEC 8
   returning 0: _nextStartCode (0x106a78) skipping the movies' zero stuffing (PROLOGUE.PSS: 6 Mbit/s CBR, 14 of 52 MB of
   video is zero runs, ~6.7 KB a picture; the zeros are in the file, not a DMA bug). 75d1d34: the IPU skips them in one
   go (star/game_fixes.cpp nextStartCodeHook): FDEC 8 ~0, but only 13-14 -> 15-16 fields / 2 s. Profile still flat
   (IPU decode ~17%, scheduler loop ~15%, guest MPEG/demux code, callGuestFunction). Seen on the Switch: audio plays
   (skipping), the picture stays on the first frame (or black) with and without today's changes. Next: STAR_TRACE_MOVIE=1
   (the movie's vblank/GIF-end handlers: are decoded pictures shown at all?), then the scheduler-loop cost per guest
   call (~360k calls/s).
   STAR_TRACE_MOVIE=2 (session-20261213-194321.log): the decoded-picture count (0x4bdecc) stays at 5 = the queue is
   FULL; every display cycle the vblank handler sends one, gif-end frees it (5->4), the decoder refills at once. So
   decoding is not the limit; the vblanks are (~7/s: emulated time ~36M cycles/s, EE 97% busy, never idle). And the
   screen keeps the first frame although pictures are sent (a separate GS/display problem; the user sees scan lines
   in some runs, a clean frame in others). Cycle-weighted PCs (PS2X_CKPT_PC_HIST=1, session-20261213-194448.log):
   memset 0x123cdc ~20% (48-byte clears from FUN_0015f540, a per-slot state machine over 0x317230 + i*0x58 that asks
   the sound code 0x1d7af0/0x1d7e90/0x1d7de8; ~20k calls/s = likely a thread polling), memcpy 0x123b14 7-15% (from
   0x1ec1d0/0x1ebf78), _sysbitFlush 13% (PSS demux), _doMC, 0x1d71f8. Next: who calls FUN_0015f540 that often
   (PS2X_CALL_WATCH_FN=15f540) and whether it is a busy-wait to skip (as INTC_STAT); then why the GS shows only the
   first picture (dump the movie's GIF uploads / DISPFB).
   Dec 13 night, the spinning found: the movie player's feed loop FUN_001ecab0 (skip-check callback FUN_00180f10 =
   pad read FUN_0015fc10 -> FUN_0015f540, the memsets; two volume calls FUN_001d87f0; sceMpegDemuxPssRing) ends each
   pass with RotateThreadReadyQueue(1): ~4,400 passes/s, ~14,800 yields/s over the three priority-1 threads (1, 6, 7),
   all yielding while they wait for the next field. PS2X_CALL_WATCH_COUNT=1 (new) gives calls/s per call site.
   PS2X_ROTATE_SPIN_SKIP=1 (opt-in; =2 logs): when every other ready thread at the caller's priority also yielded
   within the last round, after 4 such yields the EE's time jumps to the next event (skipToNextEvent, as INTC_STAT).
   Video 16 -> 32 fields / 2 s (session-20261213-200304.log), yields ~850/s. Game thread now: IPU decode ~33%
   (decode_macroblock 14, bit_peek 12, emit_rgb 7), the SDK's MPEG code (_doMC 5, _getRef0 4, _decMB0, _motionComp0).
   Next: (a) gameplay check with the skip on (does anything in-game rotate? needs an in-game quick state) and make it
   the default; (b) does the picture move now (user to watch); (c) the IPU decoder: bit reader, macroblock decode,
   NEON CSC/emit_rgb.
   Dec 13 night, the frozen movie picture: NOT a GS/NVK bug. PS2X_GS_UPLOAD_LOG=<s>:<lines> (new, one line per field:
   host->local transfers, distinct data hashes, a fingerprint) shows every picture reaching the GS whole and different
   (1120 16x16 macroblocks to dbp 0x1180, 640x448; DISPFB2 flips 0x1400/0x1446), and the user saw the movie move from
   a normal start (New Game). Only after loading a state saved mid-movie does the screen keep the restored picture
   (minor; save states in movies). PS2X_PCSX2_TEXTURE_PRELOADING=0 made no difference. bench.py --load-at -1: no state
   load (from the boot; 78 s did not reach a movie, the title screen idles).
   Dec 13 night, from the boot (bench.py --load-at -1 --press 8: Circle past the no-memory-card notice into the
   intro movie; fields/s = sum of vblank-stats fields over the measured window): skip on, 21.3 fields/s
   (session-20261213-202058.log). IPU: integer Chen-Wang IDCT instead of the double one (+-1 on ~0.6% of pixels,
   ~6x faster; PS2X_IPU_IDCT_FLOAT=1 the old one) and an 8-byte bit_peek: 23.9 fields/s (session-20261213-202412.log;
   decode_macroblock 20 -> 5.9%, bit_peek 9 -> 4.5%). The game thread runs 78% now and is the limit; left: emit_rgb
   7%, the SDK's MPEG code ~21% (_doMC, _getRef0, _decMB0, _motionComp0, _getAllRefs, _slice0, _ipuVdec), scheduler
   + memory-access overhead ~10-15%, CHD reads (fsFileRead 13% of its waits). GS/GIF/VU threads idle. 60 needs 2.5x.
   Dec 13 night: sta.iso (from ~/star-disc, SHA-1 = the CHD's data SHA-1) on the SD card; STAR now takes an .iso
   before a .chd; bench.py --put streams (2 min for 1.5 GB). Movie 23.9 -> 24.4 fields/s, fsFileRead 13 -> 3% of
   the game thread's waits (session-20261213-203018.log). In-game the CHD hitches (30-80 ms reads) should be gone.
   Scratchpad shortcut in PS2Runtime::Load*/Store* (aligned accesses skip PS2Memory's general path) and emit_rgb 4
   pixels at a time (GCC vector extensions, bit-exact against csc_pixel on 8M random pixels): 24.4 -> 25.2 fields/s
   (session-20261213-203438.log; emit_rgb 7.0 -> 3.9%). The game thread still waits ~21% of the time, 70% of it in
   processDueDeadlines although the movie runs far behind real time: find out what for (PS2X_PACING_STATS=1,
   PS2X_VBLANK_WAIT_LOG=1).
   CORRECTION (Dec 13 night): the fields/s above averaged the whole measured window, whose first ~8 s are still the
   logos (paced, eeCpu ~15%, 60 fields/s). Movie only (vblank-stats lines with eeCpu >= 90): baseline with the skip
   11.0, integer IDCT + bit_peek 14.5, .iso 15.1, scratchpad + vector CSC 16.2 fields/s (of 60). In the movie the EE
   never sleeps (PS2X_PACING_STATS: no waits; eeCpu 97%): the game thread's "waits" were the logo seconds. 3.7x left.
4. Not CPU: Switch controls for the hotkeys (F2 menu). (The .iso is on the SD card since Dec 13.)
5. The user declined trying the 4th core (forwarder / core 3) for now.

## Dec 16: codegen, inline RAM accesses + fewer pc stores (96237c5, local)
- READ/WRITE macros: RAM (< 0x10000000) inline + likely; the rest in cold helpers. GCC had put the RAM path out of line.
- Recompiler stores ctx->pc only before calls/branches (PS2X_CODEGEN_PC=all = old). Regenerate generated/ after recompiler changes.
- Hallway walk 17.9 -> 21.27/21.55 fps; heavy room turn 30.2 (capped). FUN_0016d380 6715 -> ~2700 insns.
- Tried __restrict on rdram: ~1% fewer insns, but risky across calls that write guest RAM. Not used.

## Dec 16 evening: bug room (bugroom-20261216.state, `--turn`)
- User's save: room with several moving bug enemies, objects on the ground, shadows. Saved as
  ~/projects/STAR-switch-pull/bugroom-20261216.state (now the SD's quick.state).
- Pre-codegen build (STAR-classic-baseline.nro) 18.65 fps; after 96237c5 22.05 / 22.15.
- VU1-bound: one big VU1 job per frame, ~40 ms of VU thread CPU (not preemption: kernel CPU time = samples);
  frame ~46 ms = kick 3.5 ms after the flip + 40 ms job + ~2.4 ms to the vblank. Game thread ~26 ms a frame.
  For 30 fps the job must get to ~27 ms. Trace: `--env PS2X_MTVU_TRACE=30 --env PS2X_MTVU_TRACE_SECONDS=20`
  (b5a3a65), then `bench.py --get STAR/mtvu_trace.txt:<file>`.
- In generated VU1 code: FMACs 22%, VU memory 19%, DIV/SQRT 14%, clip queue 10%, segment entry loads ~10%,
  exit stores ~4%, ready/stall + entry checks ~6%. Hot programs: 0x800 vertex program 19% of the VU thread,
  0xEC8 12.8%, shadow volumes (image 39813c50, entry 33c0) 9.3% + STAR's programStart 4%, 0x0 8.5%, 0x1B80 7%.
- Direct clips (976ac1e, VU1_RECOMP_CLIP_DIRECT=0 off): 23.73 / 24.67 / 24.55 fps. Verifier (PS2X_VU1_VERIFY=obs)
  12015 vs 12017 mismatches before: unchanged (the fast FMACs' rounding).
- Shadow volumes natively (7022c80, STAR_VOLUME_NATIVE=0 off): every prism made in shadow_volumes.cpp and the
  game's program 0x33C0 not run (the program-start hook returns true). Skipping the program outright (test
  PS2X_TEST_SKIP_VU1_PROGRAM=33c0, shadows missing) gave 26.87 = the ceiling. The old all-native test mode was
  18 fps: the GS thread hit 96% because the volume batcher took only strips (PRIM 4); it now merges lists too.
  Then a fast path for uncut prisms (6 projections, not ~18), 64-byte triangle writes, no 64-matrix zero-fill:
  **25.03 / 25.4 fps** (from ~24.3). User play check Dec 16: no issues, "much more performant". Was a visual check (the program's register state after a run is no longer
  left behind: vf3-9, vf24-31, ACC, vi1-6, vi10, vi15; no other program is known to read them).
  One boot hang (no frame at all) in a run with the raw test skip (any image's 0x33C0); not seen with the hook.
- Next candidates: the per-vertex loop crosses ~4 segments a pass, each storing/reloading ~16 vf (raw + norm);
  status-flag records like the clip ones.
- Dec 16 late: segment register carry (vu1_recomp `VU1_RECOMP_SEG_CARRY=1`, OFF by default, default output
  byte-identical): register locals per block; a segment's memory entry loads its carry set (its registers plus what
  its jump targets carry, fixpoint), a jump to another segment enters past the loads (`segd_`), refreshing only stale
  raw copies. 1369 jumps, 12557 loads skipped. Bug room A/B `--turn`, alternating, 3 runs each: 24.84/24.72/24.83
  vs 24.88/24.91/24.81 = **no gain**; VU thread 75.2% -> 74.0%. The PC samples on segment loads were stall skid, not
  load cost. Not verified for correctness (never run with PS2X_VU1_VERIFY) -> verify before ever turning it on.
- Profiler gotcha again: names come from the SD's prof_syms.txt, so for any .nro other than build-switch's the
  fastBlock names are wrong (cpu% per thread still right).
