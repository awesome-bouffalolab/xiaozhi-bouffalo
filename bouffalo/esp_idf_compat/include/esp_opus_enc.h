#pragma once

#include "esp_audio_enc.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ESP_OPUS_BITRATE_AUTO (-1000)

typedef enum {
    ESP_OPUS_ENC_FRAME_DURATION_2_5_MS,
    ESP_OPUS_ENC_FRAME_DURATION_5_MS,
    ESP_OPUS_ENC_FRAME_DURATION_10_MS,
    ESP_OPUS_ENC_FRAME_DURATION_20_MS,
    ESP_OPUS_ENC_FRAME_DURATION_40_MS,
    ESP_OPUS_ENC_FRAME_DURATION_60_MS,
    ESP_OPUS_ENC_FRAME_DURATION_80_MS,
    ESP_OPUS_ENC_FRAME_DURATION_100_MS,
    ESP_OPUS_ENC_FRAME_DURATION_120_MS,
} esp_opus_enc_frame_duration_t;

typedef enum {
    ESP_OPUS_ENC_APPLICATION_VOIP,
    ESP_OPUS_ENC_APPLICATION_AUDIO,
    ESP_OPUS_ENC_APPLICATION_LOWDELAY,
} esp_opus_enc_application_t;

typedef struct {
    uint32_t sample_rate;
    uint8_t channel;
    uint8_t bits_per_sample;
    int bitrate;
    esp_opus_enc_frame_duration_t frame_duration;
    esp_opus_enc_application_t application_mode;
    int complexity;
    bool enable_fec;
    bool enable_dtx;
    bool enable_vbr;
} esp_opus_enc_config_t;

esp_audio_err_t esp_opus_enc_open(void* cfg, uint32_t cfg_size, void** handle);
// Exact PCM input size and required packet capacity, both in bytes.
esp_audio_err_t esp_opus_enc_get_frame_size(void* handle, int* in_size, int* out_size);
esp_audio_err_t esp_opus_enc_process(void* handle, esp_audio_enc_in_frame_t* in,
                                     esp_audio_enc_out_frame_t* out);
esp_audio_err_t esp_opus_enc_reset(void* handle);
void esp_opus_enc_close(void* handle);

#ifdef __cplusplus
}
#endif
