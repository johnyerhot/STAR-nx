// libvu0 (the SDK's VU0 macro-mode math) done natively: sceVu0RotMatrixX/Y/Z with their sin/cos helper _sceVu0ecossin,
// sceVu0MulMatrix and sceVu0ApplyMatrix. In the heavy rooms these were ~8% of the game thread (Dec 15), mostly not the
// math: each VU op stored ctx->pc, read and wrote its registers in ctx, and ran the overflow check through an emulated
// movemask; the rotations called ecossin through the full guest call.
//
// The results are the generated code's, bit for bit: the same ops in the same order on the same values, each op's
// overflow (a lane at or past FLT_MAX) sent to the runtime's own exact path (ps2VuAdd / ps2VuMul / ps2VuMadd), the
// same registers left behind (GPRs, FPU, vf, ACC, Q, status, branch_pc) and the same checkpoints (the call to ecossin,
// each loop back edge), so emulated time and interrupts fall where they did. A resume inside a function (ctx->pc not
// its entry, after a checkpoint yielded) goes to the generated function, which has the labels for it.
// STAR_NATIVE_VU0=0: the generated code. STAR_NATIVE_VU0_CHECK=1: every call runs both and compares (log lines
// "[native vu0] ... differs"; a once-a-second count otherwise).

#include "star/native_vu0.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ee_scheduler.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace star
{
    namespace
    {
        constexpr uint32_t kMulMatrix = 0x1027e0u;
        constexpr uint32_t kApplyMatrix = 0x1027b0u;
        constexpr uint32_t kEcossin = 0x102b00u;
        constexpr uint32_t kRotMatrixZ = 0x102b78u;
        constexpr uint32_t kRotMatrixX = 0x102c20u;
        constexpr uint32_t kRotMatrixY = 0x102cc8u;

        PS2Runtime::RecompiledFunction g_mulMatrix, g_applyMatrix, g_ecossin, g_rotZ, g_rotX, g_rotY;
        bool g_check = false;

        // ps2VuPastMaxLanes != 0 without the movemask (sse2neon builds it from several instructions)
        PS2_FORCEINLINE bool pastMax(__m128 r)
        {
#if defined(__aarch64__)
            const uint32x4_t magnitude = vandq_u32(vreinterpretq_u32_f32(r), vdupq_n_u32(0x7FFFFFFFu));
            return vmaxvq_u32(vcgtq_u32(magnitude, vdupq_n_u32(0x7F7FFFFDu))) != 0u;
#else
            return ps2VuPastMaxLanes(r) != 0;
#endif
        }

        // The default-mode ps2VuAdd / ps2VuSub / ps2VuMul / ps2VuMadd: the host result, the runtime's own op when a
        // lane is past FLT_MAX (it finds the same lanes and redoes them exactly).
        PS2_FORCEINLINE __m128 add(__m128 a, __m128 b)
        {
            const __m128 r = _mm_add_ps(a, b);
            return pastMax(r) ? ps2VuAdd(a, b) : r;
        }
        PS2_FORCEINLINE __m128 sub(__m128 a, __m128 b)
        {
            return add(a, _mm_xor_ps(b, _mm_castsi128_ps(_mm_set1_epi32(int(0x80000000u)))));
        }
        PS2_FORCEINLINE __m128 mul(__m128 a, __m128 b)
        {
            const __m128 r = _mm_mul_ps(a, b);
            return pastMax(r) ? ps2VuMul(a, b) : r;
        }
        PS2_FORCEINLINE __m128 madd(__m128 acc, __m128 a, __m128 b)
        {
            const __m128 p = _mm_mul_ps(a, b), r = _mm_add_ps(acc, p);
            return pastMax(p) || pastMax(r) ? ps2VuMadd(acc, a, b) : r;
        }

        template <int I>
        PS2_FORCEINLINE __m128 lane(__m128 v)
        {
            return _mm_shuffle_ps(v, v, _MM_SHUFFLE(I, I, I, I));
        }

        // dest field masks (x is the lowest lane)
        enum : int
        {
            X = 1,
            Y = 2,
            Z = 4,
            W = 8
        };
        template <int M>
        PS2_FORCEINLINE __m128 blend(__m128 dst, __m128 res)
        {
            const __m128i mask = _mm_set_epi32((M & W) ? -1 : 0, (M & Z) ? -1 : 0, (M & Y) ? -1 : 0, (M & X) ? -1 : 0);
            return _mm_blendv_ps(dst, res, _mm_castsi128_ps(mask));
        }

        // The VU0 registers these functions touch, in locals; written back before a checkpoint can run and at the end.
        struct Vu
        {
            __m128 v0, v4, v5, v6, v7, v8, v9, acc;
            explicit Vu(const R5900Context *ctx)
                : v0(ctx->vu0_vf[0]), v4(ctx->vu0_vf[4]), v5(ctx->vu0_vf[5]), v6(ctx->vu0_vf[6]), v7(ctx->vu0_vf[7]),
                  v8(ctx->vu0_vf[8]), v9(ctx->vu0_vf[9]), acc(ctx->vu0_acc)
            {
            }
            void store(R5900Context *ctx) const
            {
                ctx->vu0_vf[4] = v4, ctx->vu0_vf[5] = v5, ctx->vu0_vf[6] = v6, ctx->vu0_vf[7] = v7;
                ctx->vu0_vf[8] = v8, ctx->vu0_vf[9] = v9, ctx->vu0_acc = acc;
            }
        };

        // _sceVu0ecossin's body (0x102b00..0x102b6c) on the locals: sin/cos of vf6.x into vf4.xy, by $a3's sign choice
        void ecossinBody(uint8_t *rdram, R5900Context *ctx, Vu &u)
        {
            SET_GPR_S32(ctx, 8, (int32_t)ADD32((uint32_t)31 << 16, 4294958848u)); // lui + addiu $t0 = 0x1edf00
            u.v5 = _mm_castsi128_ps(FAST_READ128(0x1EDF00u));
            u.v6 = blend<W>(u.v6, _mm_shuffle_ps(u.v6, u.v6, _MM_SHUFFLE(0, 3, 2, 1))); // vmr32.w
            u.v4 = blend<X>(u.v4, add(u.v0, lane<0>(u.v6)));
            u.v6 = blend<X>(u.v6, mul(u.v6, u.v6));
            u.v4 = blend<Y | Z | W>(u.v4, mul(u.v4, lane<0>(u.v0)));
            u.v8 = mul(u.v5, lane<3>(u.v6));
            u.v5 = sub(u.v0, u.v0);
            u.v8 = mul(u.v8, lane<0>(u.v6));
            u.v8 = blend<X | Y | Z>(u.v8, mul(u.v8, lane<0>(u.v6)));
            u.v4 = blend<X>(u.v4, add(u.v4, lane<3>(u.v8)));
            u.v8 = blend<X | Y>(u.v8, mul(u.v8, lane<0>(u.v6)));
            u.v4 = blend<X>(u.v4, add(u.v4, lane<2>(u.v8)));
            u.v8 = blend<X>(u.v8, mul(u.v8, lane<0>(u.v6)));
            u.v4 = blend<X>(u.v4, add(u.v4, lane<1>(u.v8)));
            u.v4 = blend<X>(u.v4, add(u.v4, lane<0>(u.v8)));
            u.v4 = blend<X | Y>(u.v4, add(u.v5, lane<0>(u.v4)));
            u.v7 = blend<X>(u.v7, mul(u.v4, u.v4));
            u.v7 = blend<W>(u.v7, sub(u.v0, lane<0>(u.v7)));
            ctx->vu0_q = ps2VuSqrt(ctx->vu0_status, _mm_cvtss_f32(lane<3>(u.v7))); // vsqrt Q, vf7w
            const bool negative = GPR_U64(ctx, 7) != 0u;                           // bnez $a3
            u.v7 = blend<X>(u.v7, add(u.v0, _mm_set1_ps(ctx->vu0_q)));             // (delay slot)
            ctx->branch_pc = 0x102B58u;
            if (negative)
                u.v4 = blend<X>(u.v4, sub(u.v5, lane<0>(u.v7)));
            else
            {
                u.v4 = blend<X>(u.v4, add(u.v5, lane<0>(u.v7))); // (the b's delay slot)
                ctx->branch_pc = 0x102B60u;
            }
        }

        void ecossin(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc != kEcossin)
                return g_ecossin(rdram, ctx, runtime);
            Vu u(ctx);
            ecossinBody(rdram, ctx, u);
            u.store(ctx);
            ctx->in_delay_slot = false;
            ctx->pc = GPR_U32(ctx, 31);
        }

        // The rotations: angle in $f12, matrix $a1 -> $a0. Per axis: the j's address, the return address of the jal
        // to ecossin, the loop top and the loop's bne.
        struct Axis
        {
            uint32_t jump, jalReturn, loopTop, loopBranch;
        };

        template <int A>
        void rotate(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, const Axis &axis)
        {
            // mtc1 $zero,$f0; c.lt.s $f12,$f0; lui/ori $at = pi/2; mtc1 $at,$f0; bc1f
            { uint32_t bits = GPR_U32(ctx, 0); std::memcpy(&ctx->f[0], &bits, sizeof(bits)); }
            ctx->fcr31 = (FPU_C_OLT_S(ctx->f[12], ctx->f[0])) ? (ctx->fcr31 | 0x800000) : (ctx->fcr31 & ~0x800000);
            SET_GPR_S32(ctx, 1, (int32_t)((uint32_t)16329 << 16));
            SET_GPR_U64(ctx, 1, GPR_U64(ctx, 1) | (uint64_t)(uint16_t)4059);
            { uint32_t bits = GPR_U32(ctx, 1); std::memcpy(&ctx->f[0], &bits, sizeof(bits)); }
            if (!(ctx->fcr31 & 0x800000))
            {
                ctx->f[12] = FPU_SUB_S(ctx->f[0], ctx->f[12]);
                SET_GPR_U64(ctx, 7, (uint64_t)GPR_U64(ctx, 0) + (uint64_t)GPR_U64(ctx, 0));
            }
            else
            {
                ctx->f[12] = FPU_ADD_S(ctx->f[0], ctx->f[12]);
                ctx->branch_pc = axis.jump; // j (its delay slot: addiu $a3, $zero, 1)
                SET_GPR_S32(ctx, 7, (int32_t)ADD32(GPR_U32(ctx, 0), 1));
                ctx->in_delay_slot = false;
            }
            // mfc1 $t0,$f12; qmtc2 $t0,$vf6; daddu $a2,$ra,$zero; jal ecossin
            { uint32_t bits; std::memcpy(&bits, &ctx->f[12], sizeof(bits)); SET_GPR_U32(ctx, 8, bits); }
            ctx->vu0_vf[6] = _mm_castsi128_ps(GPR_VEC(ctx, 8));
            SET_GPR_U64(ctx, 6, (uint64_t)GPR_U64(ctx, 31) + (uint64_t)GPR_U64(ctx, 0));
            SET_GPR_U32(ctx, 31, axis.jalReturn);
            ctx->pc = kEcossin;
            if (runtime->eeCheckpointDue(EeScheduler::kGuestDispatchCycles))
                return; // as callGuestFunction: resumes at ecossin, then at jalReturn in the generated function
            Vu u(ctx);
            ecossinBody(rdram, ctx, u);
            SET_GPR_U64(ctx, 31, (uint64_t)GPR_U64(ctx, 6) + (uint64_t)GPR_U64(ctx, 0)); // daddu $ra,$a2,$zero

            if constexpr (A == 0) // X
            {
                u.v6 = u.v5, u.v7 = u.v5, u.v8 = u.v5, u.v9 = u.v5;
                u.v6 = blend<X>(u.v6, add(u.v5, lane<3>(u.v0)));
                u.v9 = blend<W>(u.v9, add(u.v5, lane<3>(u.v0)));
                u.v4 = blend<Z | W>(u.v4, sub(u.v4, u.v4));
                u.v7 = blend<Z>(u.v7, add(u.v5, lane<0>(u.v4)));
                u.v7 = blend<Y>(u.v7, add(u.v5, lane<1>(u.v4)));
                u.v8 = blend<Y>(u.v8, sub(u.v5, lane<0>(u.v4)));
                u.v8 = blend<Z>(u.v8, add(u.v5, lane<1>(u.v4)));
            }
            else if constexpr (A == 1) // Y
            {
                u.v6 = u.v5, u.v7 = u.v5, u.v8 = u.v5, u.v9 = u.v5;
                u.v7 = blend<Y>(u.v7, add(u.v5, lane<3>(u.v0)));
                u.v9 = blend<W>(u.v9, add(u.v5, lane<3>(u.v0)));
                u.v4 = blend<Z | W>(u.v4, sub(u.v4, u.v4));
                u.v6 = blend<Z>(u.v6, sub(u.v5, lane<0>(u.v4)));
                u.v6 = blend<X>(u.v6, add(u.v5, lane<1>(u.v4)));
                u.v8 = blend<X>(u.v8, add(u.v5, lane<0>(u.v4)));
                u.v8 = blend<Z>(u.v8, add(u.v5, lane<1>(u.v4)));
            }
            else // Z
            {
                u.v6 = u.v5, u.v7 = u.v5, u.v9 = u.v0;
                u.v9 = blend<X | Y | Z>(u.v9, sub(u.v9, u.v9));
                u.v8 = _mm_shuffle_ps(u.v9, u.v9, _MM_SHUFFLE(0, 3, 2, 1)); // vmr32.xyzw
                u.v4 = blend<Z | W>(u.v4, sub(u.v4, u.v4));
                u.v6 = blend<Y>(u.v6, add(u.v5, lane<0>(u.v4)));
                u.v6 = blend<X>(u.v6, add(u.v5, lane<1>(u.v4)));
                u.v7 = blend<X>(u.v7, sub(u.v5, lane<0>(u.v4)));
                u.v7 = blend<Y>(u.v7, add(u.v5, lane<1>(u.v4)));
            }
            SET_GPR_S32(ctx, 7, (int32_t)ADD32(GPR_U32(ctx, 0), 4));
            for (;;)
            {
                u.v4 = _mm_castsi128_ps(READ128(ADD32(GPR_U32(ctx, 5), 0)));
                u.acc = mul(u.v6, lane<0>(u.v4));
                u.acc = madd(u.acc, u.v7, lane<1>(u.v4));
                u.acc = madd(u.acc, u.v8, lane<2>(u.v4));
                u.v5 = madd(u.acc, u.v9, lane<3>(u.v4));
                WRITE128(ADD32(GPR_U32(ctx, 4), 0), _mm_castps_si128(u.v5));
                { uint32_t tmp; bool ov; ADD32_OV(GPR_U32(ctx, 7), (int32_t)4294967295, tmp, ov); if (ov) runtime->SignalException(ctx, EXCEPTION_INTEGER_OVERFLOW); else SET_GPR_S32(ctx, 7, (int32_t)tmp); }
                { uint32_t tmp; bool ov; ADD32_OV(GPR_U32(ctx, 5), (int32_t)16, tmp, ov); if (ov) runtime->SignalException(ctx, EXCEPTION_INTEGER_OVERFLOW); else SET_GPR_S32(ctx, 5, (int32_t)tmp); }
                const bool again = GPR_U64(ctx, 7) != 0u;
                ctx->branch_pc = axis.loopBranch;
                { uint32_t tmp; bool ov; ADD32_OV(GPR_U32(ctx, 4), (int32_t)16, tmp, ov); if (ov) runtime->SignalException(ctx, EXCEPTION_INTEGER_OVERFLOW); else SET_GPR_S32(ctx, 4, (int32_t)tmp); }
                if (!again)
                    break;
                if (!runtime->eeCheckpointQuiet())
                {
                    u.store(ctx);
                    ctx->in_delay_slot = false;
                    ctx->pc = axis.loopTop;
                    if (runtime->eeCheckpointFull())
                        return;
                }
            }
            u.store(ctx);
            ctx->in_delay_slot = false;
            ctx->pc = GPR_U32(ctx, 31);
        }

        constexpr Axis kAxisX{0x102C40u, 0x102C64u, 0x102C98u, 0x102CB8u};
        constexpr Axis kAxisY{0x102CE8u, 0x102D0Cu, 0x102D40u, 0x102D60u};
        constexpr Axis kAxisZ{0x102B98u, 0x102BBCu, 0x102BECu, 0x102C0Cu};

        void rotX(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc != kRotMatrixX)
                return g_rotX(rdram, ctx, runtime);
            rotate<0>(rdram, ctx, runtime, kAxisX);
        }
        void rotY(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc != kRotMatrixY)
                return g_rotY(rdram, ctx, runtime);
            rotate<1>(rdram, ctx, runtime, kAxisY);
        }
        void rotZ(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc != kRotMatrixZ)
                return g_rotZ(rdram, ctx, runtime);
            rotate<2>(rdram, ctx, runtime, kAxisZ);
        }

        // sceVu0MulMatrix(a0 = a1 x a2): the a1 rows loaded once, the a2 rows one per pass
        void mulMatrix(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc != kMulMatrix)
                return g_mulMatrix(rdram, ctx, runtime);
            Vu u(ctx);
            u.v4 = _mm_castsi128_ps(READ128(ADD32(GPR_U32(ctx, 5), 0)));
            u.v5 = _mm_castsi128_ps(READ128(ADD32(GPR_U32(ctx, 5), 16)));
            u.v6 = _mm_castsi128_ps(READ128(ADD32(GPR_U32(ctx, 5), 32)));
            u.v7 = _mm_castsi128_ps(READ128(ADD32(GPR_U32(ctx, 5), 48)));
            SET_GPR_S32(ctx, 7, (int32_t)ADD32(GPR_U32(ctx, 0), 4));
            for (;;)
            {
                u.v8 = _mm_castsi128_ps(READ128(ADD32(GPR_U32(ctx, 6), 0)));
                u.acc = mul(u.v4, lane<0>(u.v8));
                u.acc = madd(u.acc, u.v5, lane<1>(u.v8));
                u.acc = madd(u.acc, u.v6, lane<2>(u.v8));
                u.v9 = madd(u.acc, u.v7, lane<3>(u.v8));
                WRITE128(ADD32(GPR_U32(ctx, 4), 0), _mm_castps_si128(u.v9));
                { uint32_t tmp; bool ov; ADD32_OV(GPR_U32(ctx, 7), (int32_t)4294967295, tmp, ov); if (ov) runtime->SignalException(ctx, EXCEPTION_INTEGER_OVERFLOW); else SET_GPR_S32(ctx, 7, (int32_t)tmp); }
                { uint32_t tmp; bool ov; ADD32_OV(GPR_U32(ctx, 6), (int32_t)16, tmp, ov); if (ov) runtime->SignalException(ctx, EXCEPTION_INTEGER_OVERFLOW); else SET_GPR_S32(ctx, 6, (int32_t)tmp); }
                const bool again = GPR_U64(ctx, 7) != 0u;
                ctx->branch_pc = 0x102814u;
                { uint32_t tmp; bool ov; ADD32_OV(GPR_U32(ctx, 4), (int32_t)16, tmp, ov); if (ov) runtime->SignalException(ctx, EXCEPTION_INTEGER_OVERFLOW); else SET_GPR_S32(ctx, 4, (int32_t)tmp); }
                if (!again)
                    break;
                if (!runtime->eeCheckpointQuiet())
                {
                    u.store(ctx);
                    ctx->in_delay_slot = false;
                    ctx->pc = 0x1027F4u;
                    if (runtime->eeCheckpointFull())
                        return;
                }
            }
            u.store(ctx);
            ctx->in_delay_slot = false;
            ctx->pc = GPR_U32(ctx, 31);
        }

        // sceVu0ApplyMatrix(a0 = a1 x a2 vector)
        void applyMatrix(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc != kApplyMatrix)
                return g_applyMatrix(rdram, ctx, runtime);
            Vu u(ctx);
            u.v4 = _mm_castsi128_ps(READ128(ADD32(GPR_U32(ctx, 5), 0)));
            u.v5 = _mm_castsi128_ps(READ128(ADD32(GPR_U32(ctx, 5), 16)));
            u.v6 = _mm_castsi128_ps(READ128(ADD32(GPR_U32(ctx, 5), 32)));
            u.v7 = _mm_castsi128_ps(READ128(ADD32(GPR_U32(ctx, 5), 48)));
            u.v8 = _mm_castsi128_ps(READ128(ADD32(GPR_U32(ctx, 6), 0)));
            u.acc = mul(u.v4, lane<0>(u.v8));
            u.acc = madd(u.acc, u.v5, lane<1>(u.v8));
            u.acc = madd(u.acc, u.v6, lane<2>(u.v8));
            u.v9 = madd(u.acc, u.v7, lane<3>(u.v8));
            u.store(ctx);
            ctx->branch_pc = 0x1027D4u;
            WRITE128(ADD32(GPR_U32(ctx, 4), 0), _mm_castps_si128(u.v9));
            ctx->in_delay_slot = false;
            ctx->pc = GPR_U32(ctx, 31);
        }

        // STAR_NATIVE_VU0_CHECK=1: the native function on a copy of ctx, then the generated one on the real ctx (its
        // memory and registers are what the game goes on with), then the two compared. Only for outputs in plain RAM.
        template <PS2Runtime::RecompiledFunction *Original>
        void checked(PS2Runtime::RecompiledFunction native, const char *name, uint32_t entry, uint32_t outBytes,
                     uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            static std::atomic<uint64_t> calls{0}, differ{0};
            static auto lastLog = std::chrono::steady_clock::now();
            const uint32_t out = GPR_U32(ctx, 4) & ~0xFu;
            if (ctx->pc != entry || PS2Runtime::isSpecialAddress(out) || PS2Runtime::isSpecialAddress(out + outBytes - 1u))
                return (*Original)(rdram, ctx, runtime);
            alignas(16) uint8_t before[64], nativeOut[64];
            std::memcpy(before, rdram + (out & PS2_RAM_MASK), outBytes);
            R5900Context *copy = new R5900Context(*ctx);
            native(rdram, copy, runtime);
            const uint32_t ra = GPR_U32(ctx, 31);
            const bool nativeDone = copy->pc == ra;
            std::memcpy(nativeOut, rdram + (out & PS2_RAM_MASK), outBytes);
            std::memcpy(rdram + (out & PS2_RAM_MASK), before, outBytes);
            (*Original)(rdram, ctx, runtime);
            if (nativeDone && ctx->pc == ra)
            {
                ++calls;
                const bool memSame = std::memcmp(nativeOut, rdram + (out & PS2_RAM_MASK), outBytes) == 0;
                const bool ctxSame = std::memcmp(copy, ctx, sizeof(R5900Context)) == 0;
                if (!memSame || !ctxSame)
                {
                    if (differ++ < 40)
                    {
                        size_t at = 0;
                        const uint8_t *a = reinterpret_cast<const uint8_t *>(copy), *b = reinterpret_cast<const uint8_t *>(ctx);
                        while (at < sizeof(R5900Context) && a[at] == b[at])
                            ++at;
                        std::printf("[native vu0] %s differs: memory %s, context %s (first byte %zu of %zu)\n", name,
                                    memSame ? "same" : "DIFFERENT", ctxSame ? "same" : "DIFFERENT", at, sizeof(R5900Context));
                    }
                }
            }
            delete copy;
            const auto now = std::chrono::steady_clock::now();
            if (now - lastLog >= std::chrono::seconds(2))
            {
                lastLog = now;
                std::printf("[native vu0] check: %s %llu calls compared, %llu differ\n", name,
                            static_cast<unsigned long long>(calls.load()), static_cast<unsigned long long>(differ.load()));
            }
        }

        void checkEcossin(uint8_t *r, R5900Context *c, PS2Runtime *p) { checked<&g_ecossin>(&ecossin, "ecossin", kEcossin, 16u, r, c, p); }
        void checkRotX(uint8_t *r, R5900Context *c, PS2Runtime *p) { checked<&g_rotX>(&rotX, "RotMatrixX", kRotMatrixX, 64u, r, c, p); }
        void checkRotY(uint8_t *r, R5900Context *c, PS2Runtime *p) { checked<&g_rotY>(&rotY, "RotMatrixY", kRotMatrixY, 64u, r, c, p); }
        void checkRotZ(uint8_t *r, R5900Context *c, PS2Runtime *p) { checked<&g_rotZ>(&rotZ, "RotMatrixZ", kRotMatrixZ, 64u, r, c, p); }
        void checkMul(uint8_t *r, R5900Context *c, PS2Runtime *p) { checked<&g_mulMatrix>(&mulMatrix, "MulMatrix", kMulMatrix, 64u, r, c, p); }
        void checkApply(uint8_t *r, R5900Context *c, PS2Runtime *p) { checked<&g_applyMatrix>(&applyMatrix, "ApplyMatrix", kApplyMatrix, 16u, r, c, p); }
    }

    // libgcc's __fixunssfdi (float -> unsigned 64-bit), STAR 2026-12-16: the game's build does it through the soft
    // double routines (fptodp, dpcmp, dpmul, dptoul, floatdidf, dpadd, dpsub: a dozen guest calls), ~2.7% of the game
    // thread in the hallway with the bugs. Its steps: d = $f12 as a double; d < 0 -> 0; else hi = (u32)(d * 2^-32),
    // lo = d - hi * 2^32, result hi << 32 | lo. For a finite float in [0, 2^64) every step is exact: the result is the
    // value truncated. NaN, infinities (the EE has none, but the soft routines read the bits) and 2^64 or more go to
    // the generated code. Same result in $v0 (64 bits) and the same saved registers; the scratch registers and the
    // stack below $sp the routines leave behind differ (no caller reads them). STAR_NATIVE_SOFTFLOAT=0: the generated
    // code; STAR_NATIVE_SOFTFLOAT_CHECK=1: both, $v0 compared (a count of differences once a second).
    namespace
    {
        constexpr uint32_t kFixunssfdi = 0x11f650u;
        PS2Runtime::RecompiledFunction g_fixunssfdi = nullptr;
        bool nativeFixunssfdi(const R5900Context *ctx, uint64_t &out)
        {
            const float f = ctx->f[12];
            if (!(f >= 0.0f) || !(f < 18446744073709551616.0f)) // NaN, negative, too large
            {
                if (f < 0.0f) // (negative, -inf included: the d < 0 branch returns 0)
                {
                    out = 0u;
                    return true;
                }
                return false;
            }
            out = static_cast<uint64_t>(f);
            return true;
        }
        void fixunssfdi(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            uint64_t value;
            if (ctx->pc != kFixunssfdi || !nativeFixunssfdi(ctx, value))
                return g_fixunssfdi(rdram, ctx, runtime);
            SET_GPR_U64(ctx, 2, value);
            ctx->in_delay_slot = false;
            ctx->pc = GPR_U32(ctx, 31);
        }
        void checkFixunssfdi(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            uint64_t value;
            const bool native = ctx->pc == kFixunssfdi && nativeFixunssfdi(ctx, value);
            const float in = ctx->f[12];
            const uint32_t ret = GPR_U32(ctx, 31);
            g_fixunssfdi(rdram, ctx, runtime);
            static uint64_t calls = 0, differ = 0;
            static long long last = 0;
            const bool returned = ctx->pc == ret; // (not when it yielded at a checkpoint: it ends later)
            calls += returned;
            if (native && returned && GPR_U64(ctx, 2) != value)
            {
                if (++differ <= 20)
                    std::printf("[native softfloat] __fixunssfdi(%.9g) differs: guest %llx native %llx\n", static_cast<double>(in),
                                static_cast<unsigned long long>(GPR_U64(ctx, 2)), static_cast<unsigned long long>(value));
            }
            const long long now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            if (now - last >= 1000)
            {
                std::printf("[native softfloat] check: %llu calls, %llu differ\n", static_cast<unsigned long long>(calls),
                            static_cast<unsigned long long>(differ));
                last = now;
                calls = 0;
            }
        }
    }

    bool installNativeSoftFloat(PS2Runtime &runtime)
    {
        const char *on = std::getenv("STAR_NATIVE_SOFTFLOAT");
        if ((on && *on == '0') || !runtime.hasFunction(kFixunssfdi))
            return false;
        g_fixunssfdi = runtime.lookupFunction(kFixunssfdi);
        const char *check = std::getenv("STAR_NATIVE_SOFTFLOAT_CHECK");
        const bool checked = check && *check == '1';
        runtime.replaceFunction(kFixunssfdi, checked ? &checkFixunssfdi : &fixunssfdi);
        std::printf("[native softfloat] __fixunssfdi native%s\n", checked ? " (checked against the generated code)" : "");
        return true;
    }

    bool installNativeVu0(PS2Runtime &runtime)
    {
        const char *on = std::getenv("STAR_NATIVE_VU0");
        if (on && *on == '0')
            return false;
        for (uint32_t address : {kMulMatrix, kApplyMatrix, kEcossin, kRotMatrixZ, kRotMatrixX, kRotMatrixY})
            if (!runtime.hasFunction(address))
                return false;
        g_mulMatrix = runtime.lookupFunction(kMulMatrix);
        g_applyMatrix = runtime.lookupFunction(kApplyMatrix);
        g_ecossin = runtime.lookupFunction(kEcossin);
        g_rotZ = runtime.lookupFunction(kRotMatrixZ);
        g_rotX = runtime.lookupFunction(kRotMatrixX);
        g_rotY = runtime.lookupFunction(kRotMatrixY);
        const char *check = std::getenv("STAR_NATIVE_VU0_CHECK");
        g_check = check && *check == '1';
        runtime.replaceFunction(kMulMatrix, g_check ? &checkMul : &mulMatrix);
        runtime.replaceFunction(kApplyMatrix, g_check ? &checkApply : &applyMatrix);
        runtime.replaceFunction(kEcossin, g_check ? &checkEcossin : &ecossin);
        runtime.replaceFunction(kRotMatrixZ, g_check ? &checkRotZ : &rotZ);
        runtime.replaceFunction(kRotMatrixX, g_check ? &checkRotX : &rotX);
        runtime.replaceFunction(kRotMatrixY, g_check ? &checkRotY : &rotY);
        std::printf("[native vu0] libvu0 rotations, MulMatrix, ApplyMatrix native%s\n", g_check ? " (checked against the generated code)" : "");
        return true;
    }
}
