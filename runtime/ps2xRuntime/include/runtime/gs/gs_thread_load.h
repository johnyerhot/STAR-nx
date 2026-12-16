#pragma once

#include <cstdint>

// STAR 2026-12-14: how the renderer's thread (gs_threaded_backend.cpp, "GSThread") is doing, for whoever decides how
// much work it gets (star/frame_double.cpp: how many of the screen's refreshes get a picture of their own).
//
// That thread does every draw of every picture, one after the other. Where a view asks more of it than it has time
// for, the chunks of GIF data wait in its queue longer and longer, until the oldest has waited 150 ms: from there the
// game itself is held (PublishLocked), which is a stutter. (GitHub issue 7: a nest of creatures in view on a 240 Hz
// screen, 3,000 draws a picture, four pictures a field.)
// (A header of its own: the generated code includes none of this.)
namespace ps2x::gsload
{
    // The time that thread has spent at work so far (executing chunks and presenting pictures; a running sum in
    // nanoseconds). Two readings some time apart give the share of the time it was at work.
    // A chunk's time is added when the chunk is done. On purpose: while the thread stands still inside one chunk for
    // a long time (a shader compiled for the first time, a stop from outside the program) the share so read falls,
    // and where it simply has too much to do the share is high. Whoever reads it can tell the two apart.
    uint64_t busyNs();

    // How far behind it is at this moment, in nanoseconds: how long the oldest chunk still in its queue has waited
    // (0: none waits). A few milliseconds at the most while it keeps up. A reading of the moment on purpose: after a
    // single stop of that thread (a shader compiled for the first time) it falls from one reading to the next, and
    // where the thread has too much to do it does not.
    int64_t behindNs();
}
