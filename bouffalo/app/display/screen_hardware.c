#include "screen_hardware.h"
#include <stdint.h>
#include <stdio.h>
#include "bflb_gpio.h"
#include "lcd.h"
#if !defined(BL616CL)
#error "This U10 pin mapping is for BL616CL only"
#endif

/* BL616CL 0821 schematic, U2 -> U10; also matches the SDK ave_v10 overlay.
 * CS=GPIO0, WR=GPIO2, DC=BOOT/GPIO36, D0..7=GPIO12..19.
 * Do not use the generic bl616cldk LCD GPIO helper: GPIO1 is audio MCLK
 * and GPIO3 is routed to DVP_MCLK3. This module is write-only. */
void XiaozhiLcdDbiGpioInit(void) {
    struct bflb_device_s* gpio = bflb_device_get_by_name("gpio");
    static const uint8_t pins[] = {0, 2, 36, 12, 13, 14, 15, 16, 17, 18, 19};

    for (unsigned int i = 0; i < sizeof(pins) / sizeof(pins[0]); ++i) {
        bflb_gpio_init(gpio, pins[i],
                       GPIO_FUNC_DBI_B | GPIO_ALTERNATE | GPIO_PULLUP | GPIO_SMT_EN | GPIO_DRV_2);
    }
}

int InitializeBouffaloScreen(void) {
    static int ready = 0;
    if (ready)
        return 0;
    /* The SDK LCD initializer expects all three device handles to exist. */
    if (bflb_device_get_by_name("gpio") == NULL || bflb_device_get_by_name("dbi") == NULL ||
        bflb_device_get_by_name(LCD_DBI_DMA_NAME) == NULL) {
        printf("[E][SCREEN] SCREEN_DEVICE_MISSING: gpio/dbi/dma0_ch3\r\n");
        return -1;
    }

    printf("[I][SCREEN] ST7796_BEGIN: U10, DBI 8080 x8, RGB565; preserve audio GPIO1\r\n");
    if (lcd_init() != 0) {
        printf("[E][SCREEN] SCREEN_INIT_FAILED\r\n");
        return -1;
    }
    /* SDK lcd_set_dir() returns the selected direction (0..3), not a
     * zero-only success code. Landscape direction 1 is a successful result. */
    const int direction = lcd_set_dir(1, 0);
    if (direction < 0) {
        printf("[E][SCREEN] SCREEN_DIRECTION_FAILED: result=%d\r\n", direction);
        return -1;
    }
    ready = 1;
    return 0;
}
