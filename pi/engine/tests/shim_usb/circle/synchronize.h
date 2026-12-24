// shim_usb/circle/synchronize.h - one core; the "interrupts" run where the test lets them (test_usb_unplug.cpp)
#pragma once
#include <circle/types.h>
#define TASK_LEVEL 0
#define IRQ_LEVEL 1
#define FIQ_LEVEL 2
#define DMA_BUFFER(type, name, num) alignas (64) type name[num]
#define DataSyncBarrier() ((void) 0)
#define DataMemBarrier() ((void) 0)
inline void EnterCritical (unsigned = IRQ_LEVEL) {}
inline void LeaveCritical (void) {}
inline void CleanAndInvalidateDataCacheRange (uintptr, size_t) {}
