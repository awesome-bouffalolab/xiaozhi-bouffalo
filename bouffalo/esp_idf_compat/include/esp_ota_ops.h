#pragma once
#include <stddef.h>
#include "esp_app_desc.h"
#include "esp_err.h"
#include "esp_partition.h"
#ifdef __cplusplus
extern "C" {
#endif
const esp_partition_t* esp_ota_get_running_partition(void);
// Read-only compatibility: an ESP image must never be installed on a BL chip.
typedef uint32_t esp_ota_handle_t;
typedef enum {
    ESP_OTA_IMG_NEW,
    ESP_OTA_IMG_PENDING_VERIFY,
    ESP_OTA_IMG_VALID
} esp_ota_img_states_t;
#define ESP_ERR_OTA_VALIDATE_FAILED 0x1503
#define OTA_WITH_SEQUENTIAL_WRITES 0xfffffffeU
const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t* start);
esp_err_t esp_ota_get_state_partition(const esp_partition_t* p, esp_ota_img_states_t* state);
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void);
esp_err_t esp_ota_begin(const esp_partition_t* p, size_t size, esp_ota_handle_t* handle);
esp_err_t esp_ota_write(esp_ota_handle_t handle, const void* data, size_t size);
esp_err_t esp_ota_abort(esp_ota_handle_t handle);
esp_err_t esp_ota_end(esp_ota_handle_t handle);
esp_err_t esp_ota_set_boot_partition(const esp_partition_t* p);
#ifdef __cplusplus
}
#endif
