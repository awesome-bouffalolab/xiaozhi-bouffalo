#pragma once
#include "freertos/FreeRTOS.h"
#ifdef __cplusplus
extern "C" {
#endif
#include <task.h>
#ifdef __cplusplus
}
#endif

// ESP callers request bytes. Keep native task.h and all SDK tasks in words.
static inline BaseType_t bl_esp_task_create(TaskFunction_t entry, const char* name, uint32_t bytes,
                                            void* arg, UBaseType_t priority, TaskHandle_t* out) {
    if (!bytes)
        return pdFAIL;
    uint32_t words = (bytes - 1) / sizeof(StackType_t) + 1;
    if ((configSTACK_DEPTH_TYPE)words != words)
        return pdFAIL;
    return xTaskCreate(entry, name, (configSTACK_DEPTH_TYPE)words, arg, priority, out);
}
#define xTaskCreate bl_esp_task_create
#if INCLUDE_uxTaskGetStackHighWaterMark
static inline UBaseType_t bl_esp_task_watermark(TaskHandle_t handle) {
    return uxTaskGetStackHighWaterMark(handle) * sizeof(StackType_t);
}
#define uxTaskGetStackHighWaterMark bl_esp_task_watermark
#endif
