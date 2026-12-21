#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
uint32_t board_psram_size_get(void);
static inline size_t esp_psram_get_size(void) { return board_psram_size_get(); }
#ifdef __cplusplus
}
#endif
