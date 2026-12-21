#pragma once

#include <stdbool.h>

#include "driver/gpio.h"
#include "driver/i2s_common.h"

#ifdef __cplusplus
extern "C" {
#endif

#define I2S_GPIO_UNUSED (-1)

typedef enum { I2S_MCLK_MULTIPLE_768 = 768 } i2s_mclk_multiple_t;
typedef enum { I2S_DATA_BIT_WIDTH_16BIT = 16 } i2s_data_bit_width_t;
typedef enum { I2S_SLOT_MODE_MONO = 1, I2S_SLOT_MODE_STEREO = 2 } i2s_slot_mode_t;

typedef struct {
    uint32_t sample_rate_hz;
    i2s_mclk_multiple_t mclk_multiple;
} i2s_std_clk_config_t;

typedef struct {
    i2s_data_bit_width_t data_bit_width;
    i2s_slot_mode_t slot_mode;
    bool bit_shift;
} i2s_std_slot_config_t;

typedef struct {
    gpio_num_t mclk;
    gpio_num_t bclk;
    gpio_num_t ws;
    gpio_num_t dout;
    gpio_num_t din;
} i2s_std_gpio_config_t;

typedef struct {
    i2s_std_clk_config_t clk_cfg;
    i2s_std_slot_config_t slot_cfg;
    i2s_std_gpio_config_t gpio_cfg;
} i2s_std_config_t;

#define I2S_STD_CLK_DEFAULT_CONFIG(rate) \
    {.sample_rate_hz = (rate), .mclk_multiple = I2S_MCLK_MULTIPLE_768}
#define I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(width, mode) \
    {.data_bit_width = (width), .slot_mode = (mode), .bit_shift = true}

// BL616CL: nominal 16 kHz, 16-bit stereo. Like the working BL616CL examples,
// use a one-bit Philips delay without LHAL's optional FS inversion. Verify WS
// polarity and L/R order on the board rather than assuming exact ESP behavior.
// MCLK is available after init; capture requires an explicit RX enable.
esp_err_t i2s_channel_init_std_mode(i2s_chan_handle_t channel, const i2s_std_config_t* config);

#ifdef __cplusplus
}
#endif
