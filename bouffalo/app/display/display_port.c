#include "display_port.h"
#include <stdio.h>
#include "FreeRTOS.h"
#include "bl_lcd_panel.h"
#include "lcd.h"
#include "screen_hardware.h"
#include "semphr.h"
#include "task.h"

static SemaphoreHandle_t dma_done;
static unsigned transfers;
unsigned ScreenTransfers(void) { return transfers; }
static void OnDmaDone(void) {
    BaseType_t wake = pdFALSE;
    xSemaphoreGiveFromISR(dma_done, &wake);
    portYIELD_FROM_ISR(wake);
}

static esp_err_t Draw(int x0, int y0, int x1, int y1, const void* data) {
    if ((uintptr_t)data % 4 != 0)
        return ESP_ERR_INVALID_ARG;
    // The ESP interface uses exclusive endpoints. The SDK takes inclusive endpoints.
    if (lcd_draw_picture_nonblocking(x0, y0, x1 - 1, y1 - 1, (lcd_color_t*)data) < 0)
        return ESP_FAIL;
    if (xSemaphoreTake(dma_done, pdMS_TO_TICKS(1000)) != pdTRUE) {
        printf("[E][DISPLAY] DISPLAY_DMA_TIMEOUT\r\n");
        // Preserve buffer ownership until the DMA engine has stopped. The
        // compatibility layer latches the error and stops future transfers.
        while (lcd_draw_is_busy())
            vTaskDelay(pdMS_TO_TICKS(10));
        return ESP_ERR_TIMEOUT;
    }
    ++transfers;
    return ESP_OK;
}
esp_lcd_panel_handle_t OpenU10Panel(void) {
    static struct esp_lcd_panel panel = {.width = 480, .height = 320, .x_align = 2, .draw = Draw};
    if (dma_done || InitializeBouffaloScreen() != 0)
        return NULL;
    dma_done = xSemaphoreCreateBinary();
    if (!dma_done)
        return NULL;
    if (lcd_async_callback_register(OnDmaDone) < 0) {
        vSemaphoreDelete(dma_done);
        dma_done = NULL;
        return NULL;
    }
    return &panel;
}
