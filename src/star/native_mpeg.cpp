// STAR (Switch port, 2026-12-14): the movies' MPEG-2 video decoded natively with libmpeg2 (thirdparty/libmpeg2).
//
// The intro movies ran at about a quarter of their speed with the game's own decoder: Sony's libmpeg on the EE drives
// the IPU command by command (VDEC, motion compensation with its own DMA, CSC) and the EE was 97% busy. Here
// sceMpegGetPicture (0x109c38) is replaced as a whole. The decode loop FUN_001e9ef0 calls it with a1 = one of the five
// picture buffers (640x448 RGB32 as 1120 16x16 macroblocks, column by column: k = mx * 28 + my, each macroblock's
// pixels row by row, alpha 0x80: the IPU's CSC with dte 0, th0 = th1 = 0) and a2 = the macroblock count. The output
// is the game decoder's exactly (compared on a PC with its pictures 0-2, 2026-12-14).
//
// The video comes from the IPU's input, as the IPU commands would read it (ps2_ipu_take pulls the toIPU chain), so the
// game's ring buffer and its timestamp lookup (which reads the DMA and IPU_BP registers) see the stream read as
// before. When the chain has nothing more the library calls the game's no-data callback, which feeds the audio, lets
// the other threads run (RotateThreadReadyQueue) and restarts the chain. A thread switch unwinds the host stack, so
// the callback cannot be called from here: it is jumped to with ra = 0x109c38 and the native state kept here; its
// return enters this hook again, which goes on where it stopped. The same for the timestamp callback (once a picture,
// it takes the picture's entry off the game's timestamp list) and the background one (audio) after each picture.
// mp->frameCount is kept as the library keeps it (the game's skip check waits for picture 11).
// At the sequence end code the library's end flag (*(mp->sys)) is set: sceMpegIsEnd then ends the game's loop, which
// calls sceMpegReset (0x109d70; hooked: the native decoder starts over).
//
// While a movie plays (from the first picture asked for to sceMpegReset) the scheduler's rotation spin skip is on:
// the movie's feed loop and the other priority-1 threads only yield to each other while they wait for the next field,
// and without the skip that held the movie to 12 fields a second (Dec 14).
//
// STAR_NATIVE_MPEG=1 turns it on.

#include "star/native_mpeg.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C"
{
#include "mpeg2.h"
    uint32_t ps2_ipu_take(uint8_t *dst, uint32_t max); // runtime/ps2xRuntime/src/lib/ipu/ps2_ipu.c
}
void ps2x_rotate_spin_skip_movie(bool on); // runtime/ps2xRuntime/src/lib/Kernel/EeScheduler.cpp

namespace star
{
    namespace
    {
        constexpr uint32_t kGetPicture = 0x109C38u, kMpegReset = 0x109D70u;
        constexpr uint32_t kCbNoData = 1u, kCbBackground = 4u, kCbTimeStamp = 5u;

        PS2Runtime::RecompiledFunction g_reset = nullptr;
        mpeg2dec_t *g_dec = nullptr;
        uint8_t g_chunk[16384];

        enum class Next
        {
            Decode,        // go on decoding
            AfterTimeStamp, // the picture is out, the timestamp callback done: the background callback
            Finish,        // return to the caller
        };

        struct Call
        {
            bool active = false;
            uint32_t mp = 0, buffer = 0, macroblocks = 0, ra = 0, sp = 0;
            Next next = Next::Decode;
        } g_call;

        int g_y[256], g_crR[256], g_crG[256], g_cbG[256], g_cbB[256];
        uint64_t g_pictures = 0, g_noData = 0;

        uint32_t word(uint8_t *rdram, uint32_t address)
        {
            uint32_t v = 0;
            std::memcpy(&v, rdram + (address & 0x1FFFFFFu), 4);
            return v;
        }

        void putWord(uint8_t *rdram, uint32_t address, uint32_t v)
        {
            std::memcpy(rdram + (address & 0x1FFFFFFu), &v, 4);
        }

        void makeTables()
        {
            // the IPU's CSC (ps2_ipu.c csc_pixel): R = (Y' + Cr') / 2 etc. in 1/64 steps
            for (int i = 0; i < 256; ++i)
            {
                g_y[i] = (0x095 * (i - 16)) >> 6;
                g_crR[i] = (0x0CC * (i - 128)) >> 6;
                g_crG[i] = (0x068 * (i - 128)) >> 6;
                g_cbG[i] = (0x032 * (i - 128)) >> 6;
                g_cbB[i] = (0x102 * (i - 128)) >> 6;
            }
        }

        inline uint32_t clamp255(int v)
        {
            return v < 0 ? 0u : (v > 255 ? 255u : static_cast<uint32_t>(v));
        }

        // One picture into the game's buffer: macroblocks column by column, RGB32 with alpha 0x80.
        void writePicture(uint8_t *rdram, const mpeg2_fbuf_t *fb, unsigned width, unsigned height)
        {
            const unsigned mbw = width / 16u, mbh = height / 16u, cw = width / 2u;
            uint8_t *out = rdram + (g_call.buffer & 0x1FFFFFFu);
            for (unsigned mx = 0; mx < mbw; ++mx)
                for (unsigned my = 0; my < mbh; ++my)
                {
                    const unsigned k = mx * mbh + my;
                    if (k >= g_call.macroblocks)
                        continue;
                    uint32_t *mb = reinterpret_cast<uint32_t *>(out + k * 1024u);
                    for (unsigned y = 0; y < 16u; ++y)
                    {
                        const unsigned py = my * 16u + y;
                        const uint8_t *yl = fb->buf[0] + py * width + mx * 16u;
                        const uint8_t *cbl = fb->buf[1] + (py / 2u) * cw + mx * 8u;
                        const uint8_t *crl = fb->buf[2] + (py / 2u) * cw + mx * 8u;
                        for (unsigned x = 0; x < 16u; x += 2u)
                        {
                            const int cb = cbl[x / 2u], cr = crl[x / 2u];
                            const int r = g_crR[cr] + 1, g = 1 - g_cbG[cb] - g_crG[cr], b = g_cbB[cb] + 1;
                            for (unsigned i = 0; i < 2u; ++i)
                            {
                                const int y3 = g_y[yl[x + i]];
                                mb[y * 16u + x + i] = clamp255((y3 + r) >> 1) | (clamp255((y3 + g) >> 1) << 8) |
                                                      (clamp255((y3 + b) >> 1) << 16) | 0x80000000u;
                            }
                        }
                    }
                }
        }

        // Jumps to the game's callback of that type (as _dispatchMpegCallback calls it: a0 = mp, a1 = the callback
        // data on the stack, a2 = the data given with sceMpegAddCallback), returning into this hook. False: none.
        bool callBack(uint8_t *rdram, R5900Context *ctx, uint32_t type, Next next)
        {
            const uint32_t sys = word(rdram, g_call.mp + 0x40u);
            const uint32_t fn = word(rdram, sys + 8u * type + 0xCu), data = word(rdram, sys + 8u * type + 0x10u);
            if (fn == 0u)
                return false;
            const uint32_t sp = g_call.sp - 0x40u;
            std::memset(rdram + (sp & 0x1FFFFFFu), 0, 0x20);
            putWord(rdram, sp, type);
            SET_GPR_U32(ctx, 29, sp);
            SET_GPR_U32(ctx, 4, g_call.mp);
            SET_GPR_U32(ctx, 5, sp);
            SET_GPR_U32(ctx, 6, data);
            SET_GPR_U32(ctx, 31, kGetPicture);
            ctx->pc = fn;
            g_call.next = next;
            return true;
        }

        void finish(R5900Context *ctx)
        {
            SET_GPR_U32(ctx, 29, g_call.sp);
            SET_GPR_U32(ctx, 31, g_call.ra);
            SET_GPR_S32(ctx, 2, 1);
            ctx->pc = g_call.ra;
            g_call.active = false;
        }

        void getPictureHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *)
        {
            if (!g_dec)
            {
                g_dec = mpeg2_init();
                makeTables();
            }
            if (!g_call.active)
            {
                g_call.active = true;
                g_call.mp = getRegU32(ctx, 4);
                g_call.buffer = getRegU32(ctx, 5);
                g_call.macroblocks = getRegU32(ctx, 6);
                g_call.ra = getRegU32(ctx, 31);
                g_call.sp = getRegU32(ctx, 29);
                g_call.next = Next::Decode;
                ps2x_rotate_spin_skip_movie(true);
                putWord(rdram, word(rdram, g_call.mp + 0x40u), 0u); // the end flag (as _getpic clears it)
                if ((g_call.buffer & 0x1FFFFFFu) + g_call.macroblocks * 1024u > PS2_RDRAM_SIZE)
                    g_call.macroblocks = 0;
            }
            SET_GPR_U32(ctx, 29, g_call.sp);
            for (;;)
            {
                if (g_call.next == Next::Finish)
                {
                    finish(ctx);
                    return;
                }
                if (g_call.next == Next::AfterTimeStamp)
                {
                    if (!callBack(rdram, ctx, kCbBackground, Next::Finish))
                        finish(ctx);
                    return;
                }
                const mpeg2_info_t *info = mpeg2_info(g_dec);
                const mpeg2_state_t state = mpeg2_parse(g_dec);
                if (state == STATE_BUFFER)
                {
                    const uint32_t n = ps2_ipu_take(g_chunk, sizeof(g_chunk));
                    if (n != 0u)
                    {
                        mpeg2_buffer(g_dec, g_chunk, g_chunk + n);
                        continue;
                    }
                    ++g_noData;
                    if (callBack(rdram, ctx, kCbNoData, Next::Decode))
                        return;
                    finish(ctx); // (no callback: nothing to wait with)
                    return;
                }
                const bool end = state == STATE_END || state == STATE_INVALID_END;
                if ((state == STATE_SLICE || end) && info->display_fbuf && info->sequence)
                {
                    if (g_call.macroblocks)
                        writePicture(rdram, info->display_fbuf, info->sequence->width, info->sequence->height);
                    // mp->frameCount, as _decodeOrSkipFrame sets it: the movie's skip check (FUN_001ecab0) only
                    // reads the pad from picture 11 on, so without it a movie could not be skipped
                    putWord(rdram, g_call.mp + 8u, static_cast<uint32_t>(g_pictures));
                    ++g_pictures;
                    if (end)
                        putWord(rdram, word(rdram, g_call.mp + 0x40u), 1u);
                    if (!callBack(rdram, ctx, kCbTimeStamp, Next::AfterTimeStamp))
                    {
                        g_call.next = Next::AfterTimeStamp;
                        continue;
                    }
                    return;
                }
                if (end)
                {
                    putWord(rdram, word(rdram, g_call.mp + 0x40u), 1u);
                    finish(ctx);
                    return;
                }
            }
        }

        void resetHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_dec)
                mpeg2_reset(g_dec, 1);
            std::printf("[native mpeg] sceMpegReset after %llu pictures (%llu waits for data)\n",
                        static_cast<unsigned long long>(g_pictures), static_cast<unsigned long long>(g_noData));
            g_pictures = g_noData = 0;
            g_call = Call{};
            ps2x_rotate_spin_skip_movie(false);
            g_reset(rdram, ctx, runtime);
        }
    }

    bool installNativeMpeg(PS2Runtime &runtime)
    {
        const char *on = std::getenv("STAR_NATIVE_MPEG");
        if (!on || *on != '1')
            return false;
        if (!runtime.hasFunction(kGetPicture) || !runtime.hasFunction(kMpegReset))
            return false;
        g_reset = runtime.lookupFunction(kMpegReset);
        runtime.replaceFunction(kMpegReset, &resetHook);
        runtime.replaceFunction(kGetPicture, &getPictureHook);
        return true;
    }
}
