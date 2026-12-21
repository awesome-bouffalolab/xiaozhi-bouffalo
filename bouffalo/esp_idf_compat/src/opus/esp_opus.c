#include "esp_opus_dec.h"
#include "esp_opus_enc.h"

#include <opus/opus.h>
#include <stdlib.h>

#ifdef CONFIG_PSRAM
#include "esp_heap_caps.h"
#endif

// One allocation per stream. The SDK's encoder/decoder state follows the header;
// it needs no further allocation or destruction when using the *_init APIs.
typedef struct {
    uint32_t rate;
    int samples;  // Per channel, not PCM bytes.
    uint16_t packet_bytes;
    uint8_t channels;
    bool encoder;
    void* state;
} opus_stream_t;

enum { MAX_PACKET_BYTES = 4096 };

static esp_audio_err_t opus_status(int rc) {
    switch (rc) {
        case OPUS_OK:
            return ESP_AUDIO_ERR_OK;
        case OPUS_BAD_ARG:
            return ESP_AUDIO_ERR_INVALID_PARAMETER;
        case OPUS_BUFFER_TOO_SMALL:
            return ESP_AUDIO_ERR_BUFF_NOT_ENOUGH;
        case OPUS_ALLOC_FAIL:
            return ESP_AUDIO_ERR_MEM_LACK;
        case OPUS_UNIMPLEMENTED:
            return ESP_AUDIO_ERR_NOT_SUPPORT;
        default:
            return ESP_AUDIO_ERR_FAIL;
    }
}

static esp_audio_err_t new_stream(uint32_t rate, uint8_t channels, unsigned duration, bool encoder,
                                  opus_stream_t** result) {
    // Each unit represents 2.5 ms (1/400 second). Both ESP duration enums share this order.
    static const uint8_t units[] = {1, 2, 4, 8, 16, 24, 32, 40, 48};
    if ((rate != 8000 && rate != 12000 && rate != 16000 && rate != 24000 && rate != 48000) ||
        (channels != 1 && channels != 2) || duration >= sizeof(units))
        return ESP_AUDIO_ERR_INVALID_PARAMETER;

    int bytes = encoder ? opus_encoder_get_size(channels) : opus_decoder_get_size(channels);
    if (bytes <= 0)
        return ESP_AUDIO_ERR_FAIL;
#ifdef CONFIG_PSRAM
    opus_stream_t* stream = heap_caps_malloc(sizeof(*stream) + bytes, MALLOC_CAP_SPIRAM);
#else
    opus_stream_t* stream = malloc(sizeof(*stream) + bytes);
#endif
    if (!stream)
        return ESP_AUDIO_ERR_MEM_LACK;
    *stream = (opus_stream_t){.rate = rate,
                              .samples = (int)(rate / 400 * units[duration]),
                              .channels = channels,
                              .encoder = encoder,
                              .state = stream + 1};
    *result = stream;
    return ESP_AUDIO_ERR_OK;
}

static void free_stream(opus_stream_t* stream) {
#ifdef CONFIG_PSRAM
    heap_caps_free(stream);
#else
    free(stream);
#endif
}

static int configure_encoder(opus_stream_t* stream, const esp_opus_enc_config_t* cfg) {
    static const int modes[] = {OPUS_APPLICATION_VOIP, OPUS_APPLICATION_AUDIO,
                                OPUS_APPLICATION_RESTRICTED_LOWDELAY};
    if ((unsigned)cfg->application_mode >= sizeof(modes) / sizeof(modes[0]) ||
        cfg->complexity < 0 || cfg->complexity > 10)
        return OPUS_BAD_ARG;

    // Budget twice the nominal bytes for VBR peaks. For automatic bitrate the
    // SDK uses 60 bits/packet plus one bit per interleaved sample. Pass AUTO to
    // Opus itself; the estimate is only for sizing the caller's packet buffer.
    int bitrate = cfg->bitrate;
    if (bitrate == ESP_OPUS_BITRATE_AUTO)
        bitrate = 60 * stream->rate / stream->samples + stream->rate * stream->channels;
    if (bitrate < 2400 || bitrate > 300000 * stream->channels ||
        (uint32_t)bitrate * stream->samples < 24 * stream->rate)
        return OPUS_BAD_ARG;
    uint32_t bytes =
        ((uint32_t)bitrate * stream->samples + 8 * stream->rate - 1) / (8 * stream->rate);
    if (bytes > MAX_PACKET_BYTES || (!cfg->enable_vbr && bytes > 1276))
        return OPUS_UNIMPLEMENTED;
    stream->packet_bytes = bytes * 2 > MAX_PACKET_BYTES ? MAX_PACKET_BYTES : bytes * 2;

    OpusEncoder* enc = stream->state;
    int rc = opus_encoder_init(enc, stream->rate, stream->channels, modes[cfg->application_mode]);
    if (rc == OPUS_OK)
        rc = opus_encoder_ctl(enc, OPUS_SET_BITRATE(cfg->bitrate));
    if (rc == OPUS_OK)
        rc = opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(cfg->complexity));
    if (rc == OPUS_OK)
        rc = opus_encoder_ctl(enc, OPUS_SET_INBAND_FEC(cfg->enable_fec));
    if (rc == OPUS_OK)
        rc = opus_encoder_ctl(enc, OPUS_SET_DTX(cfg->enable_dtx));
    if (rc == OPUS_OK)
        rc = opus_encoder_ctl(enc, OPUS_SET_VBR(cfg->enable_vbr));
    return rc;
}

esp_audio_err_t esp_opus_enc_open(void* config, uint32_t cfg_size, void** handle) {
    const esp_opus_enc_config_t* cfg = config;
    if (!handle)
        return ESP_AUDIO_ERR_INVALID_PARAMETER;
    *handle = NULL;
    if (!cfg || cfg_size != sizeof(*cfg) || cfg->bits_per_sample != ESP_AUDIO_BIT16)
        return ESP_AUDIO_ERR_INVALID_PARAMETER;
    opus_stream_t* stream;
    esp_audio_err_t err =
        new_stream(cfg->sample_rate, cfg->channel, cfg->frame_duration, true, &stream);
    if (err != ESP_AUDIO_ERR_OK)
        return err;
    int rc = configure_encoder(stream, cfg);
    if (rc != OPUS_OK) {
        free_stream(stream);
        return opus_status(rc);
    }
    *handle = stream;
    return ESP_AUDIO_ERR_OK;
}

static uint32_t pcm_bytes(const opus_stream_t* stream, int samples) {
    return samples * stream->channels * sizeof(opus_int16);
}

esp_audio_err_t esp_opus_enc_get_frame_size(void* handle, int* in_size, int* out_size) {
    const opus_stream_t* stream = handle;
    if (!stream || !stream->encoder || !in_size || !out_size)
        return ESP_AUDIO_ERR_INVALID_PARAMETER;
    *in_size = pcm_bytes(stream, stream->samples);
    *out_size = stream->packet_bytes;
    return ESP_AUDIO_ERR_OK;
}

esp_audio_err_t esp_opus_enc_process(void* handle, esp_audio_enc_in_frame_t* in,
                                     esp_audio_enc_out_frame_t* out) {
    opus_stream_t* stream = handle;
    if (out)
        out->encoded_bytes = 0;
    if (!stream || !stream->encoder || !in || !in->buffer || !out || !out->buffer ||
        (uintptr_t)in->buffer % _Alignof(opus_int16) ||
        in->len != pcm_bytes(stream, stream->samples))
        return ESP_AUDIO_ERR_INVALID_PARAMETER;
    // A tiny max_data_bytes can make Opus emit a concealment packet rather
    // than an error. Reject short buffers before advancing encoder state.
    if (out->len < stream->packet_bytes)
        return ESP_AUDIO_ERR_BUFF_NOT_ENOUGH;
    int bytes = opus_encode(stream->state, (const opus_int16*)in->buffer, stream->samples,
                            out->buffer, stream->packet_bytes);
    if (bytes < 0)
        return opus_status(bytes);
    if (!bytes || bytes > stream->packet_bytes)
        return ESP_AUDIO_ERR_FAIL;
    out->encoded_bytes = bytes;
    return ESP_AUDIO_ERR_OK;
}

esp_audio_err_t esp_opus_enc_reset(void* handle) {
    opus_stream_t* stream = handle;
    if (!stream || !stream->encoder)
        return ESP_AUDIO_ERR_INVALID_PARAMETER;
    return opus_status(opus_encoder_ctl(stream->state, OPUS_RESET_STATE));
}

void esp_opus_enc_close(void* handle) {
    opus_stream_t* stream = handle;
    if (stream && stream->encoder)
        free_stream(stream);
}

esp_audio_err_t esp_opus_dec_open(void* config, uint32_t cfg_size, void** handle) {
    const esp_opus_dec_cfg_t* cfg = config;
    if (!handle)
        return ESP_AUDIO_ERR_INVALID_PARAMETER;
    *handle = NULL;
    if (!cfg || cfg_size != sizeof(*cfg))
        return ESP_AUDIO_ERR_INVALID_PARAMETER;
    if (cfg->self_delimited)
        return ESP_AUDIO_ERR_NOT_SUPPORT;
    opus_stream_t* stream;
    esp_audio_err_t err =
        new_stream(cfg->sample_rate, cfg->channel, cfg->frame_duration, false, &stream);
    if (err != ESP_AUDIO_ERR_OK)
        return err;
    int rc = opus_decoder_init(stream->state, stream->rate, stream->channels);
    if (rc != OPUS_OK) {
        free_stream(stream);
        return opus_status(rc);
    }
    *handle = stream;
    return ESP_AUDIO_ERR_OK;
}

esp_audio_err_t esp_opus_dec_decode(void* handle, esp_audio_dec_in_raw_t* in,
                                    esp_audio_dec_out_frame_t* out, esp_audio_dec_info_t* info) {
    opus_stream_t* stream = handle;
    if (in)
        in->consumed = 0;
    if (out)
        out->decoded_size = out->needed_size = 0;
    if (!stream || stream->encoder || !in || !in->buffer || !out || !out->buffer || !info ||
        (uintptr_t)out->buffer % _Alignof(opus_int16) || in->len > MAX_PACKET_BYTES)
        return ESP_AUDIO_ERR_INVALID_PARAMETER;
    if (in->frame_recover != ESP_AUDIO_DEC_RECOVERY_NONE)
        return ESP_AUDIO_ERR_NOT_SUPPORT;
    if (!in->len)
        return ESP_AUDIO_ERR_DATA_LACK;

    // A packet can be shorter than the configured frame (e.g. the final one).
    // Determine its actual size at the requested output rate before decoding.
    int samples = opus_packet_get_nb_samples(in->buffer, in->len, stream->rate);
    if (samples < 0)
        return opus_status(samples);
    if (!samples || samples > stream->samples)
        return ESP_AUDIO_ERR_INVALID_PARAMETER;
    uint32_t bytes = pcm_bytes(stream, samples);
    if (out->len < bytes) {
        out->needed_size = bytes;
        return ESP_AUDIO_ERR_BUFF_NOT_ENOUGH;
    }
    int rc = opus_decode(stream->state, in->buffer, in->len, (opus_int16*)out->buffer, samples, 0);
    if (rc < 0)
        return opus_status(rc);
    if (rc != samples)
        return ESP_AUDIO_ERR_FAIL;
    *info = (esp_audio_dec_info_t){.sample_rate = stream->rate,
                                   .bits_per_sample = ESP_AUDIO_BIT16,
                                   .channel = stream->channels,
                                   .bitrate = in->len * 8 * stream->rate / samples};
    out->decoded_size = bytes;
    in->consumed = in->len;
    return ESP_AUDIO_ERR_OK;
}

esp_audio_err_t esp_opus_dec_reset(void* handle) {
    opus_stream_t* stream = handle;
    if (!stream || stream->encoder)
        return ESP_AUDIO_ERR_INVALID_PARAMETER;
    return opus_status(opus_decoder_ctl(stream->state, OPUS_RESET_STATE));
}

void esp_opus_dec_close(void* handle) {
    opus_stream_t* stream = handle;
    if (stream && !stream->encoder)
        free_stream(stream);
}
