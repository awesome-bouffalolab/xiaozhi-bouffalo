#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct bl_i2s_channel* i2s_chan_handle_t;
typedef int i2s_role_t;

#define I2S_NUM_0 0
// Match the LHAL role macros without exposing its headers to C++ callers.
#define I2S_ROLE_MASTER 0
#define I2S_ROLE_SLAVE 1

typedef struct {
    int id;
    i2s_role_t role;
    uint32_t dma_desc_num;
    uint32_t dma_frame_num;
} i2s_chan_config_t;

#define I2S_CHANNEL_DEFAULT_CONFIG(port, mode) \
    {.id = (port), .role = (mode), .dma_desc_num = 8, .dma_frame_num = 160}

// One externally serialized, half-duplex I2S0 pair. Calls may come from different
// tasks, never from an ISR. Disable the active side before changing direction.
esp_err_t i2s_new_channel(const i2s_chan_config_t* config, i2s_chan_handle_t* tx,
                          i2s_chan_handle_t* rx);
esp_err_t i2s_del_channel(i2s_chan_handle_t channel);
esp_err_t i2s_channel_enable(i2s_chan_handle_t channel);
esp_err_t i2s_channel_disable(i2s_chan_handle_t channel);

// Lengths are bytes, in whole 4-byte stereo frames. On timeout the optional
// byte count includes the prefix already transferred. Zero timeout never waits.
esp_err_t i2s_channel_read(i2s_chan_handle_t rx, void* dest, size_t size, size_t* bytes_read,
                           uint32_t timeout_ms);
esp_err_t i2s_channel_write(i2s_chan_handle_t tx, const void* src, size_t size,
                            size_t* bytes_written, uint32_t timeout_ms);

// Write queues a copy. Wait for the final sample before muting/disabling TX;
// disabling without this call cancels any remaining audio.
esp_err_t bl_i2s_wait_tx_done(i2s_chan_handle_t tx, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif
