#pragma once

#include <atomic>
#include <mutex>
#include "audio_codec.h"

// Board wiring and PCM policy stay on the application side of the IDF APIs.
// Never enable both directions, and drain the hardware before switching TX off.
class Bl616clCodec : public AudioCodec {
public:
    Bl616clCodec();
    bool Prepare();
    void Start() override;
    void EnableInput(bool enable) override;
    void EnableOutput(bool enable) override;
    bool Finish(bool drain);
    bool Healthy() const { return error_.load() == ESP_OK; }
    void SetTestVolume(unsigned percent);

protected:
    int Read(int16_t* dest, int samples) override;
    int Write(const int16_t* data, int samples) override;
    void Fail(const char* operation, esp_err_t error);

private:
    void StopLocked(bool drain);
    std::mutex io_;
    std::atomic<esp_err_t> error_{ESP_OK};
    bool ready_ = false;
    bool finished_ = false;
    unsigned volume_ = 5;
    i2s_chan_handle_t active_ = nullptr;
    uint32_t stereo_[160];
};
