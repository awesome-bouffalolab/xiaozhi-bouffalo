#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// One task owns I2C0. Configure MCLK (768 x LRCK) and I2S0 before init.
// Start either mode with DMA stopped; both leave the DAC muted. A mode
// request after a transfer fault retries init, including bias settling.
esp_err_t bl_es8388_init(void);
esp_err_t bl_es8388_playback(void);
// Microphone: right slot, upper 16 bits of merged RX.
esp_err_t bl_es8388_capture(void);
// Unmute only after playback and TX have started.
esp_err_t bl_es8388_mute(bool muted);
// Stop DMA/I2S even if this returns an error.
esp_err_t bl_es8388_idle(void);

#ifdef __cplusplus
}
#endif
