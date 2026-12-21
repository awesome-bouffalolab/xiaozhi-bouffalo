#pragma once
#include <stdint.h>
#include "esp_lcd_panel_ops.h"
// Board-owned backend. draw consumes all pixels before returning. Coordinates
// follow ESP-IDF: x1 and y1 are exclusive. Boundaries must be multiples of x_align.
struct esp_lcd_panel {
    uint16_t width, height, x_align;
    esp_err_t (*draw)(int x0, int y0, int x1, int y1, const void* pixels);
    esp_err_t (*power)(bool on);
    esp_err_t (*destroy)(void);
};
