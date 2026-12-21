#include "timer_platform.h"
#include <limits.h>
#include "FreeRTOS.h"
#include "bflb_mtimer.h"
#include "bflb_timer.h"
#include "task.h"

#if !defined(BL616CL)
#error "The microsecond alarm backend currently targets BL616CL timer1"
#endif
// timer1 is reserved by this port. FreeRTOS owns the mtimer interrupt; only
// read its monotonic counter. Never reconfigure mtimer or the RTOS tick.
static struct bflb_device_s* alarm_device;
static TaskHandle_t worker;
// Only touched by the timer worker, including the recheck after programming.
static bool redispatch;
static StaticTask_t worker_tcb;
#ifdef BL_ESP_PROVISION
static StackType_t worker_stack[16384 / sizeof(StackType_t)] __attribute__((section(".psram_noinit.wifi"),aligned(16)));
#else
static StackType_t worker_stack[4096 / sizeof(StackType_t)] __attribute__((aligned(16)));
#endif

static void AlarmIrq(int irq, void* arg) {
    (void)irq;
    (void)arg;
    if (!bflb_timer_get_compint_status(alarm_device, TIMER_COMP_ID_0))
        return;
    bflb_timer_compint_mask(alarm_device, TIMER_COMP_ID_0, true);
    bflb_timer_compint_clear(alarm_device, TIMER_COMP_ID_0);
    BaseType_t wake = pdFALSE;
    vTaskNotifyGiveFromISR(worker, &wake);
    portYIELD_FROM_ISR(wake);
}
bool BouffaloTimerPlatformInit(void (*entry)(void*)) {
    alarm_device = bflb_device_get_by_name("timer1");
    if (!alarm_device)
        return false;
    // The verified BL616CL board has a 40 MHz crystal: divide to 1 MHz.
    const struct bflb_timer_config_s config = {.counter_mode = TIMER_COUNTER_MODE_UP,
                                               .clock_source = TIMER_CLKSRC_XTAL,
                                               .clock_div = 39,
                                               .trigger_comp_id = TIMER_COMP_NONE,
                                               .comp0_val = UINT32_MAX,
                                               .comp1_val = UINT32_MAX,
                                               .comp2_val = UINT32_MAX,
                                               .preload_val = 0};
    bflb_timer_init(alarm_device, &config);
    if (bflb_irq_attach(alarm_device->irq_num, AlarmIrq, NULL) != 0) {
        bflb_timer_deinit(alarm_device);
        return false;
    }
    worker = xTaskCreateStatic(entry, "esp_timer", sizeof(worker_stack) / sizeof(StackType_t), NULL,
                               12, worker_stack, &worker_tcb);
    if (!worker) {
        bflb_irq_detach(alarm_device->irq_num);
        bflb_timer_deinit(alarm_device);
        return false;
    }
    bflb_irq_enable(alarm_device->irq_num);
    bflb_timer_start(alarm_device);
    return true;
}
void BouffaloTimerLock(void) { taskENTER_CRITICAL(); }
void BouffaloTimerUnlock(void) { taskEXIT_CRITICAL(); }
uint64_t BouffaloTimerNow(void) { return bflb_mtimer_get_time_us(); }
void BouffaloTimerDisarm(void) {
    bflb_timer_compint_mask(alarm_device, TIMER_COMP_ID_0, true);
    bflb_timer_compint_clear(alarm_device, TIMER_COMP_ID_0);
}
void BouffaloTimerArm(uint64_t absolute_us) {
    BouffaloTimerDisarm();
    const uint64_t now = BouffaloTimerNow();
    uint64_t delta = absolute_us > now ? absolute_us - now : 0;
    // Allow for register programming latency. Long timers get an intermediate
    // wakeup rather than losing their 64-bit deadline at counter wraparound.
    if (delta < 20)
        delta = 20;
    if (delta > INT32_MAX)
        delta = INT32_MAX;
    const uint32_t counter = bflb_timer_get_countervalue(alarm_device);
    bflb_timer_set_compvalue(alarm_device, TIMER_COMP_ID_0, counter + (uint32_t)delta);
    bflb_timer_compint_mask(alarm_device, TIMER_COMP_ID_0, false);
    // If the compare edge passed during programming, a full counter wrap
    // would otherwise delay the next callback. Request another dispatch.
    if ((uint32_t)(bflb_timer_get_countervalue(alarm_device) - counter) >= delta) {
        BouffaloTimerDisarm();
        redispatch = true;
    }
}
void BouffaloTimerWake(void) { xTaskNotifyGive(worker); }
void BouffaloTimerWait(void) {
    if (redispatch) {
        redispatch = false;
        return;
    }
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
}
void BouffaloTimerYield(void) { vTaskDelay(1); }
