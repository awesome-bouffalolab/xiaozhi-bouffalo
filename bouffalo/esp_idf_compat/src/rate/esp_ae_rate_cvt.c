#include "esp_ae_rate_cvt.h"

#include <speex/speex_resampler.h>
#include <stdlib.h>
#include <string.h>

struct esp_ae_rate_cvt {
    SpeexResamplerState* state;  // NULL for a bit-exact pass-through.
    uint32_t src_rate;
    uint32_t dest_rate;
    uint8_t channel;
};

esp_ae_err_t esp_ae_rate_cvt_open(const esp_ae_rate_cvt_cfg_t* cfg,
                                  esp_ae_rate_cvt_handle_t* handle) {
    if (!handle) {
        return ESP_AE_ERR_INVALID_PARAMETER;
    }
    *handle = NULL;
    if (!cfg || !cfg->src_rate || !cfg->dest_rate || !cfg->channel ||
        cfg->complexity > SPEEX_RESAMPLER_QUALITY_MAX ||
        (cfg->perf_type != ESP_AE_RATE_CVT_PERF_TYPE_MEMORY &&
         cfg->perf_type != ESP_AE_RATE_CVT_PERF_TYPE_SPEED)) {
        return ESP_AE_ERR_INVALID_PARAMETER;
    }
    if (cfg->bits_per_sample != ESP_AUDIO_BIT16 || cfg->channel > ESP_AUDIO_DUAL ||
        cfg->src_rate < ESP_AUDIO_SAMPLE_RATE_8K || cfg->src_rate > ESP_AUDIO_SAMPLE_RATE_48K ||
        cfg->dest_rate < ESP_AUDIO_SAMPLE_RATE_8K || cfg->dest_rate > ESP_AUDIO_SAMPLE_RATE_48K) {
        return ESP_AE_ERR_NOT_SUPPORT;
    }

    esp_ae_rate_cvt_handle_t cvt = calloc(1, sizeof(*cvt));
    if (!cvt) {
        return ESP_AE_ERR_MEM_LACK;
    }
    cvt->src_rate = cfg->src_rate;
    cvt->dest_rate = cfg->dest_rate;
    cvt->channel = cfg->channel;
    if (cfg->src_rate != cfg->dest_rate) {
        int err;
        cvt->state = speex_resampler_init(cfg->channel, cfg->src_rate, cfg->dest_rate,
                                          cfg->complexity, &err);
        if (!cvt->state) {
            free(cvt);
            return err == RESAMPLER_ERR_ALLOC_FAILED ? ESP_AE_ERR_MEM_LACK : ESP_AE_ERR_FAIL;
        }
        // Do not skip the initial filter delay: real-time frames must retain their duration.
    }
    *handle = cvt;
    return ESP_AE_ERR_OK;
}

esp_ae_err_t esp_ae_rate_cvt_get_max_out_sample_num(esp_ae_rate_cvt_handle_t cvt,
                                                    uint32_t in_sample_num,
                                                    uint32_t* out_sample_num) {
    if (!out_sample_num) {
        return ESP_AE_ERR_INVALID_PARAMETER;
    }
    *out_sample_num = 0;
    if (!cvt) {
        return ESP_AE_ERR_INVALID_PARAMETER;
    }

    // Round up only for capacity. Speex carries the actual fractional position between calls.
    uint64_t count = ((uint64_t)in_sample_num * cvt->dest_rate + cvt->src_rate - 1) / cvt->src_rate;
    // Bound both byte spans on RV32, and Speex's internally signed sample counts.
    uint32_t limit = UINT32_MAX / (cvt->channel * sizeof(int16_t));
    if (in_sample_num > limit || count > limit) {
        return ESP_AE_ERR_INVALID_PARAMETER;
    }
    *out_sample_num = (uint32_t)count;
    return ESP_AE_ERR_OK;
}

esp_ae_err_t esp_ae_rate_cvt_process(esp_ae_rate_cvt_handle_t cvt, esp_ae_sample_t in_samples,
                                     uint32_t in_sample_num, esp_ae_sample_t out_samples,
                                     uint32_t* out_sample_num) {
    if (!out_sample_num) {
        return ESP_AE_ERR_INVALID_PARAMETER;
    }
    uint32_t capacity = *out_sample_num;
    *out_sample_num = 0;
    uint32_t needed;
    esp_ae_err_t err = esp_ae_rate_cvt_get_max_out_sample_num(cvt, in_sample_num, &needed);
    if (err != ESP_AE_ERR_OK || !in_sample_num) {
        return err;
    }
    if (capacity < needed) {
        return ESP_AE_ERR_BUFFER_NOT_ENOUGH;
    }
    size_t frame_bytes = cvt->channel * sizeof(int16_t);
    size_t input_bytes = in_sample_num * frame_bytes;
    size_t output_bytes = needed * frame_bytes;
    uintptr_t src = (uintptr_t)in_samples;
    uintptr_t dst = (uintptr_t)out_samples;
    if (!src || !dst || src > UINTPTR_MAX - input_bytes || dst > UINTPTR_MAX - output_bytes) {
        return ESP_AE_ERR_INVALID_PARAMETER;
    }
    if (!cvt->state) {
        memmove(out_samples, in_samples, input_bytes);
        *out_sample_num = in_sample_num;
        return ESP_AE_ERR_OK;
    }
    if ((src | dst) % _Alignof(int16_t) || (src < dst + output_bytes && dst < src + input_bytes)) {
        return ESP_AE_ERR_INVALID_PARAMETER;
    }

    spx_uint32_t consumed = in_sample_num;
    spx_uint32_t written = needed;
    int rc = speex_resampler_process_interleaved_int(cvt->state, in_samples, &consumed, out_samples,
                                                     &written);
    if (rc != RESAMPLER_ERR_SUCCESS) {
        return ESP_AE_ERR_FAIL;
    }
    if (consumed < in_sample_num) {
        // Speex stops at a full output buffer, even if a final input chunk produces no output
        // (e.g. sample 161 at 48 -> 16 kHz). Feed that tail so it reaches the filter history.
        const int16_t* tail = (const int16_t*)in_samples + consumed * cvt->channel;
        spx_uint32_t remaining = in_sample_num - consumed;
        spx_uint32_t extra = 1;
        int16_t scratch[ESP_AUDIO_DUAL];
        rc = speex_resampler_process_interleaved_int(cvt->state, tail, &remaining, scratch, &extra);
        if (rc != RESAMPLER_ERR_SUCCESS || extra || remaining != in_sample_num - consumed) {
            return ESP_AE_ERR_FAIL;
        }
    }
    *out_sample_num = written;
    return ESP_AE_ERR_OK;
}

esp_ae_err_t esp_ae_rate_cvt_reset(esp_ae_rate_cvt_handle_t cvt) {
    if (!cvt) {
        return ESP_AE_ERR_INVALID_PARAMETER;
    }
    if (cvt->state && speex_resampler_reset_mem(cvt->state) != RESAMPLER_ERR_SUCCESS) {
        return ESP_AE_ERR_FAIL;
    }
    return ESP_AE_ERR_OK;
}

void esp_ae_rate_cvt_close(esp_ae_rate_cvt_handle_t cvt) {
    if (cvt && cvt->state) {
        speex_resampler_destroy(cvt->state);
    }
    free(cvt);
}
