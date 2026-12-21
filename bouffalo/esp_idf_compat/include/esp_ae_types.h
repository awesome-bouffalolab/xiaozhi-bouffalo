#pragma once

typedef void* esp_ae_sample_t;

typedef enum {
    ESP_AE_ERR_OK = 0,
    ESP_AE_ERR_FAIL = -1,
    ESP_AE_ERR_INVALID_PARAMETER = -2,
    ESP_AE_ERR_MEM_LACK = -3,
    ESP_AE_ERR_NOT_SUPPORT = -4,
    ESP_AE_ERR_BUFFER_NOT_ENOUGH = -5,
} esp_ae_err_t;
