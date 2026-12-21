#pragma once

#include <stdint.h>

#include "esp_ae_types.h"
#include "esp_audio_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct esp_ae_rate_cvt* esp_ae_rate_cvt_handle_t;

typedef enum {
    ESP_AE_RATE_CVT_PERF_TYPE_MEMORY,
    ESP_AE_RATE_CVT_PERF_TYPE_SPEED,
} esp_ae_rate_cvt_perf_type_t;

typedef struct {
    uint32_t src_rate;                      // Hz, 8000..48000
    uint32_t dest_rate;                     // Hz, 8000..48000
    uint8_t channel;                        // Interleaved mono or stereo
    uint8_t bits_per_sample;                // Signed PCM16 only
    uint8_t complexity;                     // SpeexDSP quality 0..10
    esp_ae_rate_cvt_perf_type_t perf_type;  // Hint; the SDK selects its own filter layout.
} esp_ae_rate_cvt_cfg_t;

// A handle owns one stream. Serialize calls to the same handle, including reset and close.
esp_ae_err_t esp_ae_rate_cvt_open(const esp_ae_rate_cvt_cfg_t* cfg,
                                  esp_ae_rate_cvt_handle_t* handle);

// Counts and capacities are per channel. This upper bound is independent of phase.
esp_ae_err_t esp_ae_rate_cvt_get_max_out_sample_num(esp_ae_rate_cvt_handle_t handle,
                                                    uint32_t in_sample_num,
                                                    uint32_t* out_sample_num);

// Supply the above capacity in *out_sample_num; receive the number actually written (0 on error).
// A short buffer consumes no input. Use separate, int16_t-aligned buffers when rates differ.
// The first frame includes the filter delay, e.g. 1 ms for 24 <-> 16 kHz at complexity 2.
esp_ae_err_t esp_ae_rate_cvt_process(esp_ae_rate_cvt_handle_t handle, esp_ae_sample_t in_samples,
                                     uint32_t in_sample_num, esp_ae_sample_t out_samples,
                                     uint32_t* out_sample_num);

esp_ae_err_t esp_ae_rate_cvt_reset(esp_ae_rate_cvt_handle_t handle);
void esp_ae_rate_cvt_close(esp_ae_rate_cvt_handle_t handle);

#ifdef __cplusplus
}
#endif
