#pragma once

#include "esp_audio_dec.h"

#ifdef __cplusplus
extern "C" {
#endif

// Keep the same ordering as the encoder: callers cast between the two enums.
typedef enum {
    ESP_OPUS_DEC_FRAME_DURATION_2_5_MS,
    ESP_OPUS_DEC_FRAME_DURATION_5_MS,
    ESP_OPUS_DEC_FRAME_DURATION_10_MS,
    ESP_OPUS_DEC_FRAME_DURATION_20_MS,
    ESP_OPUS_DEC_FRAME_DURATION_40_MS,
    ESP_OPUS_DEC_FRAME_DURATION_60_MS,
    ESP_OPUS_DEC_FRAME_DURATION_80_MS,
    ESP_OPUS_DEC_FRAME_DURATION_100_MS,
    ESP_OPUS_DEC_FRAME_DURATION_120_MS,
} esp_opus_dec_frame_duration_t;

typedef struct {
    uint32_t sample_rate;
    uint8_t channel;
    esp_opus_dec_frame_duration_t frame_duration;
    bool self_delimited;
} esp_opus_dec_cfg_t;

esp_audio_err_t esp_opus_dec_open(void* cfg, uint32_t cfg_size, void** handle);
esp_audio_err_t esp_opus_dec_decode(void* handle, esp_audio_dec_in_raw_t* in,
                                    esp_audio_dec_out_frame_t* out, esp_audio_dec_info_t* info);
esp_audio_err_t esp_opus_dec_reset(void* handle);
void esp_opus_dec_close(void* handle);

#ifdef __cplusplus
}
#endif
