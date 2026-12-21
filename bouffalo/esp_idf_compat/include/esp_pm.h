#pragma once
#include <stdio.h>
#include "esp_err.h"

// This SDK profile runs at a fixed clock without dynamic PM locks. Follow
// ESP-IDF's PM-disabled path, including for callers which retain a NULL handle.
typedef struct esp_pm_lock* esp_pm_lock_handle_t;
typedef enum { ESP_PM_CPU_FREQ_MAX, ESP_PM_APB_FREQ_MAX, ESP_PM_NO_LIGHT_SLEEP } esp_pm_lock_type_t;
static inline esp_err_t esp_pm_lock_create(esp_pm_lock_type_t type, int arg, const char* name,
                                           esp_pm_lock_handle_t* out) {
    (void)type;
    (void)arg;
    (void)name;
    if (!out)
        return ESP_ERR_INVALID_ARG;
    *out = NULL;
    return ESP_ERR_NOT_SUPPORTED;
}
static inline esp_err_t esp_pm_lock_acquire(esp_pm_lock_handle_t lock) {
    (void)lock;
    return ESP_ERR_NOT_SUPPORTED;
}
static inline esp_err_t esp_pm_lock_release(esp_pm_lock_handle_t lock) {
    (void)lock;
    return ESP_ERR_NOT_SUPPORTED;
}
static inline esp_err_t esp_pm_lock_delete(esp_pm_lock_handle_t lock) {
    (void)lock;
    return ESP_ERR_NOT_SUPPORTED;
}
static inline esp_err_t esp_pm_dump_locks(FILE* out) {
    (void)out;
    return ESP_ERR_NOT_SUPPORTED;
}
