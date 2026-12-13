// The libnx calls of the Horizon layer (HznThreads.cpp, HznMisc.cpp), in C on their own: <switch.h> defines u128 and
// s128, which PCSX2's types define too.
#include <switch.h>
#include <stdint.h>

uint64_t hznThreadTicks(uint32_t handle) // handle 0: the calling thread
{
    u64 ticks = 0;
    if (R_FAILED(svcGetInfo(&ticks, InfoType_ThreadTickCount, handle ? handle : CUR_THREAD_HANDLE, ~0ull)))
        return 0;
    return ticks;
}
uint64_t hznTickFrequency(void) { return armGetSystemTickFreq(); }
uint64_t hznNowNs(void) { return armTicksToNs(armGetSystemTick()); }
void hznSleepNs(int64_t ns) { svcSleepThread(ns); }
uint64_t hznMemoryTotal(void)
{
    u64 v = 0;
    svcGetInfo(&v, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    return v;
}
uint64_t hznMemoryUsed(void)
{
    u64 v = 0;
    svcGetInfo(&v, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    return v;
}
