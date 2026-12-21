#pragma once

#include "esp_audio_types.h"

// All lengths are bytes. An input frame contains interleaved, signed 16-bit PCM.
typedef struct {
    uint8_t* buffer;
    uint32_t len;
} esp_audio_enc_in_frame_t;

typedef struct {
    uint8_t* buffer;
    uint32_t len;
    uint32_t encoded_bytes;
} esp_audio_enc_out_frame_t;
