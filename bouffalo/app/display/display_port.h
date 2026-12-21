#pragma once
#include "esp_lcd_panel_ops.h"
#ifdef __cplusplus
extern "C" {
#endif
unsigned ScreenTransfers(void);
esp_lcd_panel_handle_t OpenU10Panel(void);
#ifdef __cplusplus
}
#endif
