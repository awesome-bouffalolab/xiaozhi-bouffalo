#include "audio_tasks.h"

#include <esp_log.h>
#include <esp_timer.h>
#include <chrono>
#include <cstring>

// The toolchain's steady_clock is RTC-backed. The audio power timer requires
// monotonic elapsed time, not the wall clock or its calibration offsets.
extern "C" std::chrono::steady_clock::time_point __wrap__ZNSt6chrono3_V212steady_clock3nowEv() {
    return std::chrono::steady_clock::time_point(std::chrono::microseconds(esp_timer_get_time()));
}

namespace {
// Reserve audio stacks in PSRAM so Wi-Fi and TLS have internal RAM. One instance
// per boot; only query the handles while all three workers are still alive.
alignas(16) __attribute__((section(".psram_noinit.audio")))
StackType_t input_stack[8192 / sizeof(StackType_t)];
alignas(16) __attribute__((section(".psram_noinit.audio")))
StackType_t output_stack[8192 / sizeof(StackType_t)];
alignas(16) __attribute__((section(".psram_noinit.audio")))
StackType_t opus_stack[49152 / sizeof(StackType_t)];
struct Worker {
    const char* name;
    StackType_t* stack;
    size_t bytes;
    size_t min_reserve;
    StaticTask_t tcb{};
    TaskHandle_t handle = nullptr;
};
Worker workers[] = {{"audio_input", input_stack, sizeof(input_stack), 1024},
                    {"audio_output", output_stack, sizeof(output_stack), 1024},
                    {"opus_codec", opus_stack, sizeof(opus_stack), 4096}};
}  // namespace

BaseType_t app_audio_task_create(TaskFunction_t entry, const char* name, uint32_t bytes, void* arg,
                                 UBaseType_t priority, TaskHandle_t* out) {
    if (!out || !entry || !name)
        return pdFAIL;
    *out = nullptr;
    for (auto& worker : workers) {
        if (std::strcmp(name, worker.name))
            continue;
        if (worker.handle || bytes > worker.bytes)
            break;
        worker.handle = xTaskCreateStatic(entry, name, worker.bytes / sizeof(StackType_t), arg,
                                          priority, worker.stack, &worker.tcb);
        *out = worker.handle;
        return worker.handle ? pdPASS : pdFAIL;
    }
    ESP_LOGE("audio_tasks", "Unexpected task or stack request: %s", name);
    return pdFAIL;
}

bool app_audio_tasks_ready() {
    for (const auto& worker : workers)
        if (!worker.handle)
            return false;
    return true;
}

bool app_audio_check_stacks() {
    if (!app_audio_tasks_ready())
        return false;
    bool ok = true;
    for (const auto& worker : workers) {
        // The compatibility header already scales the watermark to bytes.
        const auto free = uxTaskGetStackHighWaterMark(worker.handle);
        ESP_LOGI("audio_tasks", "%s stack reserve %lu/%lu bytes", worker.name, (unsigned long)free,
                 (unsigned long)worker.bytes);
        ok = ok && free >= worker.min_reserve && free <= worker.bytes;
    }
    return ok;
}
