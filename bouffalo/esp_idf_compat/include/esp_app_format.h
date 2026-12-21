#pragma once
#include <stdint.h>
// Sizes for source code inspecting ESP headers; the OTA writer is not supported.
typedef struct {
    uint8_t bytes[24];
} esp_image_header_t;
typedef struct {
    uint32_t load_addr, data_len;
} esp_image_segment_header_t;
