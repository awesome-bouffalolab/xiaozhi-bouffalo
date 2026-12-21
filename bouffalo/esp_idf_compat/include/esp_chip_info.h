#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    int model;
    uint32_t features;
    uint16_t revision;
    uint8_t cores;
} esp_chip_info_t;
#define CHIP_FEATURE_WIFI_BGN (1U << 1)
void esp_chip_info(esp_chip_info_t* info);
#ifdef __cplusplus
}
#endif
