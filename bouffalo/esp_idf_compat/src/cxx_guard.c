// GCC RV32 reserves eight bytes for a function-local static's guard. Its
// prebuilt libsupc++ uses a 4-byte pthread mutex, not this SDK's 92-byte
// FreeRTOS POSIX object. Wrap just the guard ABI, not pthread itself.
#include <stdint.h>
#include <stdlib.h>

#include "FreeRTOS.h"
#include "task.h"

typedef struct {
    uint32_t initialized;  // GCC tests the first byte (RV32 little-endian).
    TaskHandle_t owner;
} static_guard_t;
_Static_assert(sizeof(static_guard_t) == 8, "requires RV32 C++ guard ABI");

int __wrap___cxa_guard_acquire(static_guard_t* guard) {
    // Constructors may themselves initialize other statics. Do not hold a
    // global lock, suspend the scheduler or mask interrupts during construction.
    const BaseType_t state = xTaskGetSchedulerState();
    const TaskHandle_t self =
        state == taskSCHEDULER_NOT_STARTED ? (TaskHandle_t)1 : xTaskGetCurrentTaskHandle();
    for (;;) {
        if (__atomic_load_n(&guard->initialized, __ATOMIC_ACQUIRE))
            return 0;
        TaskHandle_t expected = NULL;
        if (__atomic_compare_exchange_n(&guard->owner, &expected, self, 0, __ATOMIC_ACQUIRE,
                                        __ATOMIC_RELAXED)) {
            // Release may have raced with the first load.
            if (!__atomic_load_n(&guard->initialized, __ATOMIC_ACQUIRE))
                return 1;
            __atomic_store_n(&guard->owner, NULL, __ATOMIC_RELEASE);
            return 0;
        }
        if (expected == self || state != taskSCHEDULER_RUNNING)
            abort();  // Recursive initialization or blocking outside task context.
        vTaskDelay(1);
    }
}

void __wrap___cxa_guard_release(static_guard_t* guard) {
    __atomic_store_n(&guard->initialized, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&guard->owner, NULL, __ATOMIC_RELEASE);
}

void __wrap___cxa_guard_abort(static_guard_t* guard) {
    __atomic_store_n(&guard->owner, NULL, __ATOMIC_RELEASE);
}
