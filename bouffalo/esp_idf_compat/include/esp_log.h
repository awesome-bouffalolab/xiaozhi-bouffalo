#pragma once
#include <stdio.h>
#include "esp_err.h"

// Single printf per record through the SDK console. Level is set per consumer.
#ifndef BL_ESP_LOG_LEVEL
#define BL_ESP_LOG_LEVEL 3
#endif
#define BL_ESP_LOG(level, letter, tag, fmt, ...)                          \
    do {                                                                  \
        if ((level) <= BL_ESP_LOG_LEVEL)                                  \
            printf("[" letter "][%s] " fmt "\r\n", (tag), ##__VA_ARGS__); \
    } while (0)
#define ESP_LOGE(tag, ...) BL_ESP_LOG(1, "E", tag, __VA_ARGS__)
#define ESP_LOGW(tag, ...) BL_ESP_LOG(2, "W", tag, __VA_ARGS__)
#define ESP_LOGI(tag, ...) BL_ESP_LOG(3, "I", tag, __VA_ARGS__)
#define ESP_LOGD(tag, ...) BL_ESP_LOG(4, "D", tag, __VA_ARGS__)
#define ESP_LOGV(tag, ...) BL_ESP_LOG(5, "V", tag, __VA_ARGS__)
