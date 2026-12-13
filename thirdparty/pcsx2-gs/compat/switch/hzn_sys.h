#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
uint64_t hznThreadTicks(uint32_t handle);
uint64_t hznTickFrequency(void);
uint64_t hznNowNs(void);
void hznSleepNs(int64_t ns);
uint64_t hznMemoryTotal(void);
uint64_t hznMemoryUsed(void);
#ifdef __cplusplus
}
#endif
