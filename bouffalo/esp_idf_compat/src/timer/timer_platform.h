#pragma once
#include <stdbool.h>
#include <stdint.h>
// Only this boundary knows FreeRTOS or the timer1 peripheral. The scheduler
// itself is also exercised on the host with a deterministic microsecond clock.
bool BouffaloTimerPlatformInit(void (*task)(void*));
void BouffaloTimerLock(void);
void BouffaloTimerUnlock(void);
uint64_t BouffaloTimerNow(void);
void BouffaloTimerArm(uint64_t absolute_us);
void BouffaloTimerDisarm(void);
void BouffaloTimerWake(void);
void BouffaloTimerWait(void);
void BouffaloTimerYield(void);
void BouffaloTimerDispatch(void);
