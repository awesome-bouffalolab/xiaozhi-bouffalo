// BL616CLDK wiring and control fields from xiaozhi-bl616cl/audio/audio_output.cc
// and xiaozhi-bouffalo/ports/bouffalo/audio/audio_duplex_hw.c.
#include "es8388_port.h"

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "FreeRTOS.h"
#include "audio_codec.h"
#include "audio_codec_es8388.h"
#include "bflb_gpio.h"
#include "bflb_i2c.h"
#include "task.h"

static audio_codec_dev_t codec = {
    .name = "ES8388",
    .drv = &audio_codec_es8388_driver,
    .type = AUDIO_CODEC_TYPE_ES8388,
    .i2c_addr = 0x10,
};
typedef enum { CODEC_OFF, CODEC_IDLE, CODEC_PLAYBACK, CODEC_CAPTURE, CODEC_FAULT } codec_mode_t;
static codec_mode_t mode;

typedef struct {
    uint8_t reg;
    uint8_t value;
    uint8_t mask;
} setting_t;

#define SETTING_COUNT(table) (sizeof(table) / sizeof((table)[0]))

// Only compare documented controls. In particular CONTROL2 bit 6 is reserved,
// not a mode selector, and CONTROL1 bit 7 is the self-clearing chip reset.
static const setting_t standby[] = {
    {0x0f, 0x24, 0xec},  // ADC soft ramp + mute
    {0x03, 0xfc, 0xfc},  // ADC and analog inputs off
    {0x04, 0xc0, 0xfc},  // DAC and all outputs off
    {0x02, 0xf3, 0xff},  // Hold both converter state machines in reset
};

static const setting_t routing[] = {
    {0x19, 0x24, 0xec},  // DAC soft ramp + mute
    {0x00, 0x35, 0x7f},  // Same sample rate; DAC MCLK
    {0x17, 0x18, 0x7f},  // 16-bit Philips I2S
    {0x18, 0x06, 0x3f},  // MCLK/LRCK = 768
    {0x1a, 0x00, 0xff},  // Digital attenuation 0 dB; volume is applied to PCM.
    {0x1b, 0x00, 0xff},
    {0x26, 0x00, 0x3f},  // DACR mixer only, no analog bypass
    {0x27, 0x00, 0xf8},
    {0x2a, 0xb8, 0xf8},
    // ROUT1 and ROUT2 drive a differential amp. Equal gains cancel the signal.
    {0x2e, 0x00, 0x3f},
    {0x2f, 0x1e, 0x3f},  // ROUT1: 0 dB
    {0x30, 0x00, 0x3f},
    {0x31, 0x00, 0x3f},  // ROUT2: -45 dB
};

static const setting_t playback[] = {
    {0x04, 0x94, 0xfc},  // Power DACR, ROUT1 and ROUT2 only
    {0x02, 0xaa, 0xff},  // Start DAC, leave ADC off
};

static const setting_t capture[] = {
    {0x06, 0x00, 0xc3},  // Normal reference and mixer power
    {0x03, 0x08, 0xfc},  // Enable analog inputs only on explicit capture
    {0x09, 0x66, 0xff},  // +18 dB PGA
    {0x0a, 0x50, 0xfc},  // LIN2/RIN2, not the SDK's LIN1/RIN1 or differential inputs
    {0x0b, 0x00, 0x9c},  // No mono mix; microphone is on RIN2
    {0x0c, 0x0c, 0xff},  // 16-bit Philips I2S
    {0x0d, 0x06, 0x3f},  // MCLK/LRCK = 768
    {0x0e, 0x30, 0xf0},  // ADC high-pass settings
    {0x10, 0x00, 0xff},  // Left ADC: 0 dB
    {0x11, 0x00, 0xff},  // Right ADC: 0 dB
    {0x12, 0x00, 0xff},  // ALC off
    {0x16, 0x00, 0xff},  // Noise gate off
    {0x02, 0x00, 0xff},  // Shared clocks on; muted DAC outputs off
    {0x0f, 0x20, 0xec},  // ADC unmute last
};

static esp_err_t transfer(uint8_t reg, uint8_t* value, bool read) {
    const uint16_t flags = read ? I2C_M_READ : I2C_M_WRITE;
    struct bflb_i2c_msg_s msgs[] = {
        {.addr = codec.i2c_addr, .flags = I2C_M_NOSTOP, .buffer = &reg, .length = 1},
        {.addr = codec.i2c_addr, .flags = flags, .buffer = value, .length = 1},
    };
    int result = bflb_i2c_transfer(codec.i2c, msgs, 2);
    if (result == -ETIMEDOUT) {
        return ESP_ERR_TIMEOUT;
    }
    return result == 0 ? ESP_OK : ESP_FAIL;
}

static esp_err_t update(setting_t field) {
    uint8_t old = 0;
    if (field.mask != 0xff && field.reg != 0x00) {
        esp_err_t err = transfer(field.reg, &old, true);
        if (err != ESP_OK) {
            return err;
        }
    }
    uint8_t value = (old & ~field.mask) | (field.value & field.mask);
    esp_err_t err = transfer(field.reg, &value, false);
    if (err == ESP_OK) {
        err = transfer(field.reg, &value, true);
    }
    if (err != ESP_OK) {
        return err;
    }
    return ((value ^ field.value) & field.mask) == 0 ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

static esp_err_t apply(const setting_t* settings, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        esp_err_t err = update(settings[i]);
        if (err != ESP_OK) {
            printf("[E][BLCodec] ES8388 reg=0x%02x failed (%s)\r\n", settings[i].reg,
                   esp_err_to_name(err));
            return err;
        }
    }
    return ESP_OK;
}

static esp_err_t dac_mute(bool muted) {
    // Both physical slots are linked, even though only DACR drives the speaker.
    if (audio_codec_set_speaker_channel_mute(&codec, 0x03, muted) != 0) {
        return ESP_FAIL;
    }
    uint8_t value = 0;
    esp_err_t err = transfer(0x19, &value, true);
    if (err != ESP_OK) {
        return err;
    }
    return ((value & 0x04) != 0) == muted ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

static esp_err_t fail_safe(esp_err_t error) {
    mode = CODEC_FAULT;
    // A write may have succeeded even if its readback failed. Attempt each
    // shutdown independently, then release I2C even after a controller timeout.
    (void)dac_mute(true);
    for (size_t i = 0; i < SETTING_COUNT(standby); ++i) {
        (void)update(standby[i]);
    }
    bflb_i2c_deinit(codec.i2c);
    codec.i2c = NULL;
    return error;
}

esp_err_t bl_es8388_idle(void) {
    if (!codec.i2c) {
        return mode == CODEC_OFF ? ESP_OK : ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = dac_mute(true);
    if (err == ESP_OK) {
        err = apply(standby, SETTING_COUNT(standby));
    }
    if (err != ESP_OK) {
        return fail_safe(err);
    }
    mode = CODEC_IDLE;
    return ESP_OK;
}

esp_err_t bl_es8388_init(void) {
    if (codec.i2c) {
        return bl_es8388_idle();
    }
    struct bflb_device_s* gpio = bflb_device_get_by_name("gpio");
    struct bflb_device_s* bus = bflb_device_get_by_name("i2c0");
    if (!gpio || !bus) {
        return ESP_ERR_NOT_FOUND;
    }
    const uint32_t pins = GPIO_FUNC_I2C0 | GPIO_ALTERNATE | GPIO_PULLUP | GPIO_SMT_EN | GPIO_DRV_1;
    bflb_gpio_init(gpio, GPIO_PIN_11, pins);  // SDA
    bflb_gpio_init(gpio, GPIO_PIN_20, pins);  // SCL (not the generic DK's GPIO14)
    bflb_i2c_init(bus, 100000);
    if (codec.drv->probe(bus, codec.i2c_addr) != 0) {  // Response only; no chip ID.
        bflb_i2c_deinit(bus);
        return ESP_ERR_NOT_FOUND;
    }
    codec.i2c = bus;
    // The BSP playback init powers the ADC (03=00, 02=00), leaves 17 unset
    // and sets equal ROUT gains. Keep its bias settling times, but reset only
    // the converter state machines: a chip reset would also clear DAC mute.
    esp_err_t err = bl_es8388_idle();
    if (err != ESP_OK) {
        return err;
    }
    err = update((setting_t){0x00, 0x06, 0x7f});
    if (err != ESP_OK) {
        return fail_safe(err);
    }
    vTaskDelay(pdMS_TO_TICKS(10) + 1);
    static const setting_t bias[] = {
        {0x08, 0x00, 0xff},  // Codec slave
        {0x2b, 0x80, 0xfc},  // Shared LRCK
        {0x00, 0x05, 0x7f},
        {0x01, 0x00, 0x3f},
    };
    err = apply(bias, SETTING_COUNT(bias));
    if (err != ESP_OK) {
        return fail_safe(err);
    }
    vTaskDelay(pdMS_TO_TICKS(30) + 1);
    err = apply(routing, SETTING_COUNT(routing));
    return err == ESP_OK ? ESP_OK : fail_safe(err);
}

static esp_err_t start(codec_mode_t target) {
    if (mode == CODEC_OFF) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = mode == CODEC_FAULT ? bl_es8388_init() : bl_es8388_idle();
    if (err != ESP_OK) {
        return err;
    }
    if (target == CODEC_PLAYBACK) {
        err = apply(playback, SETTING_COUNT(playback));
    } else {
        err = apply(capture, SETTING_COUNT(capture));
    }
    if (err != ESP_OK) {
        return fail_safe(err);
    }
    mode = target;
    return ESP_OK;
}

esp_err_t bl_es8388_playback(void) { return start(CODEC_PLAYBACK); }

esp_err_t bl_es8388_capture(void) { return start(CODEC_CAPTURE); }

esp_err_t bl_es8388_mute(bool muted) {
    if (!codec.i2c || (!muted && mode != CODEC_PLAYBACK)) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = dac_mute(muted);
    return err == ESP_OK ? ESP_OK : fail_safe(err);
}
