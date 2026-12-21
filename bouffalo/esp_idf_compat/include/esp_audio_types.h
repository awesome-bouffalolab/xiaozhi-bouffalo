#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    ESP_AUDIO_ERR_OK = 0,
    ESP_AUDIO_ERR_FAIL = -1,
    ESP_AUDIO_ERR_MEM_LACK = -2,
    ESP_AUDIO_ERR_INVALID_PARAMETER = -3,
    ESP_AUDIO_ERR_NOT_SUPPORT = -4,
    ESP_AUDIO_ERR_BUFF_NOT_ENOUGH = -5,
    ESP_AUDIO_ERR_DATA_LACK = -6,
} esp_audio_err_t;

typedef enum {
    ESP_AUDIO_SAMPLE_RATE_8K = 8000,
    ESP_AUDIO_SAMPLE_RATE_12K = 12000,
    ESP_AUDIO_SAMPLE_RATE_16K = 16000,
    ESP_AUDIO_SAMPLE_RATE_24K = 24000,
    ESP_AUDIO_SAMPLE_RATE_48K = 48000,
} esp_audio_sample_rate_t;

typedef enum { ESP_AUDIO_MONO = 1, ESP_AUDIO_DUAL = 2 } esp_audio_channel_t;
typedef enum { ESP_AUDIO_BIT16 = 16 } esp_audio_bit_t;
