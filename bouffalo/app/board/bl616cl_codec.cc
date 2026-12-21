#include "bl616cl_codec.h"

#include <esp_log.h>
#include <algorithm>
#include <cstring>
#include "es8388_port.h"

namespace {
constexpr uint32_t kIoTimeoutMs = 300;
constexpr int kRate = 16000;
constexpr int kBlock = 160;
constexpr const char* tag = "BLCodec";
}  // namespace

Bl616clCodec::Bl616clCodec() {
    input_sample_rate_ = output_sample_rate_ = kRate;
    input_channels_ = output_channels_ = 1;
    output_volume_ = 5;
    duplex_ = false;
}

void Bl616clCodec::Fail(const char* operation, esp_err_t error) {
    if (error == ESP_OK)
        return;
    esp_err_t ok = ESP_OK;
    if (error_.compare_exchange_strong(ok, error))
        ESP_LOGE(tag, "%s: %s (0x%x)", operation, esp_err_to_name(error), (unsigned)error);
}

bool Bl616clCodec::Prepare() {
    std::lock_guard lock(io_);
    if (ready_ || finished_ || !Healthy())
        return false;
    const i2s_chan_config_t channels = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    const i2s_std_config_t bus = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(kRate),
        .slot_cfg =
            I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = 1, .bclk = 4, .ws = 5, .dout = 7, .din = 6},
    };
    Fail("I2S channel allocation", i2s_new_channel(&channels, &tx_handle_, &rx_handle_));
    if (Healthy())
        Fail("TX clock and pins", i2s_channel_init_std_mode(tx_handle_, &bus));
    if (Healthy())
        Fail("RX pins", i2s_channel_init_std_mode(rx_handle_, &bus));
    if (Healthy())
        Fail("ES8388 init (SDA=11 SCL=20 addr=0x10)", bl_es8388_init());
    ready_ = Healthy();
    return ready_;
}

void Bl616clCodec::Start() {
    AudioCodec::Start();
    // Never apply an old, possibly loud NVS value to a probe or save a test gain.
    output_volume_ = static_cast<int>(volume_);
}

void Bl616clCodec::SetTestVolume(unsigned percent) { volume_ = std::min(percent, 20U); }

void Bl616clCodec::StopLocked(bool drain) {
    if (active_ == tx_handle_ && active_ && drain && Healthy())
        Fail("TX drain", bl_i2s_wait_tx_done(tx_handle_, kIoTimeoutMs));
    if (active_) {
        if (active_ == tx_handle_)
            Fail("DAC mute", bl_es8388_mute(true));
        Fail("DMA disable", i2s_channel_disable(active_));
        active_ = nullptr;
    }
    if (ready_)
        Fail("ES8388 standby", bl_es8388_idle());
    input_enabled_ = output_enabled_ = false;
}

void Bl616clCodec::EnableInput(bool enable) {
    std::lock_guard lock(io_);
    if (finished_ || input_enabled_ == enable)
        return;
    if (!enable) {
        StopLocked(false);
        return;
    }
    if (!ready_ || !Healthy() || active_) {
        Fail("RX ownership", ESP_ERR_INVALID_STATE);
        return;
    }
    Fail("ES8388 ADC", bl_es8388_capture());
    if (Healthy())
        Fail("RX start", i2s_channel_enable(rx_handle_));
    if (Healthy()) {
        active_ = rx_handle_;
        input_enabled_ = true;
    } else {
        StopLocked(false);
    }
}

void Bl616clCodec::EnableOutput(bool enable) {
    std::lock_guard lock(io_);
    if (finished_ || output_enabled_ == enable)
        return;
    if (!enable) {
        StopLocked(true);
        return;
    }
    if (!ready_ || !Healthy() || active_) {
        Fail("TX ownership", ESP_ERR_INVALID_STATE);
        return;
    }
    Fail("ES8388 DAC", bl_es8388_playback());
    if (Healthy())
        Fail("TX start", i2s_channel_enable(tx_handle_));
    if (Healthy()) {
        active_ = tx_handle_;
        Fail("DAC unmute", bl_es8388_mute(false));
    }
    if (Healthy())
        output_enabled_ = true;
    else
        StopLocked(false);
}

int Bl616clCodec::Read(int16_t* dest, int samples) {
    std::lock_guard lock(io_);
    if (finished_ || !Healthy() || !input_enabled_ || !dest || samples <= 0)
        return 0;
    for (int pos = 0; pos < samples;) {
        const int n = std::min(kBlock, samples - pos);
        const size_t length = n * sizeof(uint32_t);
        size_t received = 0;
        Fail("RX transfer", i2s_channel_read(rx_handle_, stereo_, length, &received, kIoTimeoutMs));
        if (received != length)
            Fail("RX short read", ESP_ERR_INVALID_SIZE);
        if (!Healthy()) {
            StopLocked(false);
            return 0;
        }
        for (int i = 0; i < n; ++i)
            dest[pos++] = static_cast<int16_t>(stereo_[i] >> 16);
    }
    return samples;
}

int Bl616clCodec::Write(const int16_t* data, int samples) {
    std::lock_guard lock(io_);
    if (finished_ || !Healthy() || !output_enabled_ || !data || samples <= 0)
        return 0;
    const int gain = std::clamp(output_volume_, 0, 20);
    for (int pos = 0; pos < samples;) {
        const int n = std::min(kBlock, samples - pos);
        for (int i = 0; i < n; ++i) {
            const uint16_t sample = static_cast<uint16_t>(int32_t(data[pos++]) * gain / 100);
            stereo_[i] = uint32_t(sample) | (uint32_t(sample) << 16);
        }
        size_t sent = 0;
        const size_t length = n * sizeof(uint32_t);
        Fail("TX transfer", i2s_channel_write(tx_handle_, stereo_, length, &sent, kIoTimeoutMs));
        if (sent != length)
            Fail("TX short write", ESP_ERR_INVALID_SIZE);
        if (!Healthy()) {
            StopLocked(false);
            return 0;
        }
    }
    return samples;
}

bool Bl616clCodec::Finish(bool drain) {
    std::lock_guard lock(io_);
    if (finished_)
        return Healthy();
    finished_ = true;
    StopLocked(drain);
    if (rx_handle_)
        Fail("RX release", i2s_del_channel(rx_handle_));
    if (tx_handle_)
        Fail("TX release", i2s_del_channel(tx_handle_));
    tx_handle_ = rx_handle_ = nullptr;
    std::memset(stereo_, 0, sizeof(stereo_));
    ready_ = false;
    return Healthy();
}
