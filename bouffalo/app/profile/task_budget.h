#pragma once
#include <freertos/task.h>
// Upstream activation runs HTTPS and C++ JSON parsing on this task.
inline BaseType_t app_create_task(TaskFunction_t fn, const char* name, uint32_t bytes, void* arg,
                                  UBaseType_t priority, TaskHandle_t* handle) {
    return bl_esp_task_create(fn, name, bytes < 20480 ? 20480 : bytes, arg, priority, handle);
}
#undef xTaskCreate
#define xTaskCreate app_create_task
extern "C" void esp_restart(void) __attribute__((noreturn));
