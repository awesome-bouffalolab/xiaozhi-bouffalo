#pragma once
#include <freertos/task.h>

// Apply this policy only to the three workers in upstream audio_service.cc.
BaseType_t app_audio_task_create(TaskFunction_t entry, const char* name, uint32_t bytes, void* arg,
                                 UBaseType_t priority, TaskHandle_t* out);
bool app_audio_tasks_ready();
bool app_audio_check_stacks();

#ifdef BL_APP_AUDIO_TASK_BUDGET
#undef xTaskCreate
#define xTaskCreate app_audio_task_create
#endif
