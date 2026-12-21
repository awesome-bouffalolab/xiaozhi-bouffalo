#include "esp_timer.h"
#include <limits.h>
#include <stddef.h>
#include <string.h>
#include "timer_platform.h"

#define TIMER_CAPACITY 24
#define DISPATCH_BUDGET 32
struct esp_timer {
    bool used, active, executing, deleting, skip;
    esp_timer_cb_t callback;
    void* arg;
    uint64_t alarm, period;
    char name[24];
};
static struct esp_timer timers[TIMER_CAPACITY];
static bool initialized, initializing;

static bool Valid(esp_timer_handle_t timer) {
    // Do not dereference a stale/arbitrary handle before membership checking.
    for (unsigned i = 0; i < TIMER_CAPACITY; ++i)
        if (timer == &timers[i])
            return timer->used && !timer->deleting;
    return false;
}
static uint64_t NextAlarm(bool wake_only) {
    uint64_t next = INT64_MAX;
    for (unsigned i = 0; i < TIMER_CAPACITY; ++i)
        if (timers[i].active && (!wake_only || !timers[i].skip) && timers[i].alarm < next)
            next = timers[i].alarm;
    return next;
}
static void TimerTask(void* unused) {
    (void)unused;
    for (;;) {
        BouffaloTimerDispatch();
        BouffaloTimerWait();
    }
}
esp_err_t esp_timer_init(void) {
    BouffaloTimerLock();
    if (initialized || initializing) {
        BouffaloTimerUnlock();
        return ESP_ERR_INVALID_STATE;
    }
    initializing = true;
    BouffaloTimerUnlock();
    // RISC-V task creation can yield through ecall. Keep it outside the
    // critical section; the new worker may safely wait before its handle is
    // returned, and hardware IRQs are enabled only after the handle is saved.
    const bool ready = BouffaloTimerPlatformInit(TimerTask);
    BouffaloTimerLock();
    initialized = ready;
    initializing = false;
    BouffaloTimerUnlock();
    return ready ? ESP_OK : ESP_ERR_NO_MEM;
}
esp_err_t esp_timer_create(const esp_timer_create_args_t* args, esp_timer_handle_t* out) {
    if (!args || !out || !args->callback)
        return ESP_ERR_INVALID_ARG;
    *out = NULL;
    if (args->dispatch_method != ESP_TIMER_TASK)
        return ESP_ERR_NOT_SUPPORTED;
    BouffaloTimerLock();
    const bool ready = initialized;
    BouffaloTimerUnlock();
    if (!ready) {
        const esp_err_t result = esp_timer_init();
        if (result != ESP_OK) {
            BouffaloTimerLock();
            const bool became_ready = initialized;
            BouffaloTimerUnlock();
            if (!became_ready)
                return result;
        }
    }
    BouffaloTimerLock();
    for (unsigned i = 0; i < TIMER_CAPACITY; ++i) {
        struct esp_timer* timer = &timers[i];
        if (timer->used)
            continue;
        memset(timer, 0, sizeof(*timer));
        timer->used = true;
        timer->callback = args->callback;
        timer->arg = args->arg;
        timer->skip = args->skip_unhandled_events;
        if (args->name) {
            strncpy(timer->name, args->name, sizeof(timer->name) - 1);
        }
        *out = timer;
        BouffaloTimerUnlock();
        return ESP_OK;
    }
    BouffaloTimerUnlock();
    return ESP_ERR_NO_MEM;
}
static esp_err_t Start(esp_timer_handle_t timer, uint64_t timeout, bool periodic, bool restart) {
    BouffaloTimerLock();
    if (!Valid(timer)) {
        BouffaloTimerUnlock();
        return ESP_ERR_INVALID_ARG;
    }
    const uint64_t now = BouffaloTimerNow();
    if (!timeout || timeout >= (uint64_t)INT64_MAX - now) {
        BouffaloTimerUnlock();
        return ESP_ERR_INVALID_ARG;
    }
    if (timer->active != restart) {
        BouffaloTimerUnlock();
        return ESP_ERR_INVALID_STATE;
    }
    if (restart)
        periodic = timer->period != 0;
    timer->alarm = now + timeout;
    timer->period = periodic ? timeout : 0;
    timer->active = true;
    BouffaloTimerUnlock();
    BouffaloTimerWake();
    return ESP_OK;
}
esp_err_t esp_timer_start_once(esp_timer_handle_t timer, uint64_t us) {
    return Start(timer, us, false, false);
}
esp_err_t esp_timer_start_periodic(esp_timer_handle_t timer, uint64_t us) {
    return Start(timer, us, true, false);
}
esp_err_t esp_timer_restart(esp_timer_handle_t timer, uint64_t us) {
    return Start(timer, us, false, true);
}
esp_err_t esp_timer_stop(esp_timer_handle_t timer) {
    BouffaloTimerLock();
    if (!Valid(timer)) {
        BouffaloTimerUnlock();
        return ESP_ERR_INVALID_ARG;
    }
    if (!timer->active) {
        BouffaloTimerUnlock();
        return ESP_ERR_INVALID_STATE;
    }
    timer->active = false;
    timer->alarm = 0;
    BouffaloTimerUnlock();
    BouffaloTimerWake();
    return ESP_OK;
}
esp_err_t esp_timer_delete(esp_timer_handle_t timer) {
    BouffaloTimerLock();
    if (!Valid(timer)) {
        BouffaloTimerUnlock();
        return ESP_ERR_INVALID_ARG;
    }
    if (timer->active) {
        BouffaloTimerUnlock();
        return ESP_ERR_INVALID_STATE;
    }
    if (timer->executing)
        timer->deleting = true;
    else
        memset(timer, 0, sizeof(*timer));
    BouffaloTimerUnlock();
    BouffaloTimerWake();
    return ESP_OK;
}
bool esp_timer_is_active(esp_timer_handle_t timer) {
    BouffaloTimerLock();
    const bool active = Valid(timer) && timer->active;
    BouffaloTimerUnlock();
    return active;
}
int64_t esp_timer_get_time(void) { return (int64_t)BouffaloTimerNow(); }
int64_t esp_timer_get_next_alarm(void) {
    BouffaloTimerLock();
    const int64_t next = (int64_t)NextAlarm(false);
    BouffaloTimerUnlock();
    return next;
}
int64_t esp_timer_get_next_alarm_for_wake_up(void) {
    BouffaloTimerLock();
    const int64_t next = (int64_t)NextAlarm(true);
    BouffaloTimerUnlock();
    return next;
}
esp_err_t esp_timer_get_period(esp_timer_handle_t timer, uint64_t* period) {
    BouffaloTimerLock();
    const bool valid = period && Valid(timer);
    if (valid)
        *period = timer->period;
    BouffaloTimerUnlock();
    return valid ? ESP_OK : ESP_ERR_INVALID_ARG;
}
esp_err_t esp_timer_get_expiry_time(esp_timer_handle_t timer, uint64_t* expiry) {
    BouffaloTimerLock();
    esp_err_t result = ESP_ERR_INVALID_ARG;
    if (expiry && Valid(timer)) {
        result = timer->period ? ESP_ERR_NOT_SUPPORTED : ESP_OK;
        if (result == ESP_OK)
            *expiry = timer->alarm;
    }
    BouffaloTimerUnlock();
    return result;
}
esp_err_t esp_timer_dump(FILE* stream) {
    if (!stream)
        return ESP_ERR_INVALID_ARG;
    fputs("Name                     Period(us) Alarm(us) Active\n", stream);
    for (unsigned i = 0; i < TIMER_CAPACITY; ++i) {
        BouffaloTimerLock();
        const struct esp_timer snapshot = timers[i];
        BouffaloTimerUnlock();
        if (snapshot.used && !snapshot.deleting)
            fprintf(stream, "%-24s %llu %llu %u\n", snapshot.name,
                    (unsigned long long)snapshot.period, (unsigned long long)snapshot.alarm,
                    snapshot.active);
    }
    return ESP_OK;
}
void BouffaloTimerDispatch(void) {
    for (unsigned count = 0; count < DISPATCH_BUDGET; ++count) {
        BouffaloTimerLock();
        const uint64_t now = BouffaloTimerNow();
        struct esp_timer* due = NULL;
        for (unsigned i = 0; i < TIMER_CAPACITY; ++i)
            if (timers[i].active && timers[i].alarm <= now &&
                (!due || timers[i].alarm < due->alarm))
                due = &timers[i];
        if (!due) {
            const uint64_t next = NextAlarm(false);
            if (next == INT64_MAX)
                BouffaloTimerDisarm();
            else
                BouffaloTimerArm(next);
            BouffaloTimerUnlock();
            return;
        }
        due->executing = true;
        if (due->period) {
            // skip=true coalesces missed expirations. Otherwise retain phase
            // and replay overdue callbacks, as ESP_TIMER_TASK does.
            const uint64_t steps = due->skip ? (now - due->alarm) / due->period + 1 : 1;
            if (steps > ((uint64_t)INT64_MAX - due->alarm) / due->period) {
                due->active = false;
                due->alarm = 0;
            } else {
                due->alarm += steps * due->period;
            }
        } else {
            due->active = false;
            due->alarm = 0;
        }
        esp_timer_cb_t callback = due->callback;
        void* arg = due->arg;
        BouffaloTimerUnlock();
        callback(arg);  // Never call application code while interrupts are disabled.
        BouffaloTimerLock();
        due->executing = false;
        if (due->deleting)
            memset(due, 0, sizeof(*due));
        BouffaloTimerUnlock();
    }
    // Bound catch-up work so an overloaded callback cannot monopolize a batch.
    BouffaloTimerWake();
    BouffaloTimerYield();
}
