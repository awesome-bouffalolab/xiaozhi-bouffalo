#include "port.h"

#include "bl616cl_codec.h"
#include "cloud.h"

#include <esp_log.h>
#include <algorithm>
#include <mutex>

namespace {
// Hardware half-duplex adapter. Conversation behavior and audio queues remain
// in the original AudioService; this layer only enforces access to the codec.
class ChatCodec final : public Bl616clCodec {
public:
    void EnableInput(bool on) override {
        std::lock_guard lock(direction_);
        if (on && (!allowed_ || session.failed))
            return;
        if (on && output_enabled())
            Bl616clCodec::EnableOutput(false);
        Bl616clCodec::EnableInput(on);
    }
    void EnableOutput(bool on) override {
        std::lock_guard lock(direction_);
        // Start RX lazily in Write() only when actual decoded PCM exists.
        if (!on)
            Bl616clCodec::EnableOutput(false);
    }
    void Permit(bool on) {
        std::lock_guard lock(direction_);
        allowed_ = on;
        if (!on && input_enabled())
            Bl616clCodec::EnableInput(false);
    }
    void Start() override {
        Bl616clCodec::Start();
        output_volume_ = 25;
    }
    int Volume() {
        std::lock_guard lock(direction_);
        return output_volume_;
    }
    void SetOutputVolume(int value) override {
        std::lock_guard lock(direction_);
        output_volume_ = std::clamp(value, 0, 100);
        ESP_LOGI("audio", "MCP volume=%d", output_volume_);
    }

protected:
    int Write(const int16_t* samples, int count) override {
        std::lock_guard lock(direction_);
        if (session.failed)
            return 0;
        // Keep the board-tested 20% full-scale ceiling at logical volume 100.
        if (input_enabled())
            Bl616clCodec::EnableInput(false);
        if (!output_enabled())
            Bl616clCodec::EnableOutput(true);
        const int logical = output_volume_;
        output_volume_ = logical / 5;
        int written = Bl616clCodec::Write(samples, count);
        output_volume_ = logical;
        if (written > 0)
            ++session.played;
        return written;
    }

private:
    std::mutex direction_;
    bool allowed_ = false;
};

ChatCodec& codec() {
    static ChatCodec audio;
    return audio;
}
}  // namespace

AudioCodec* BoardAudioCodec() { return &codec(); }
bool prepare_audio() { return codec().Prepare(); }
bool audio_ok() { return codec().Healthy(); }
void allow_capture(bool enabled) { codec().Permit(enabled); }
bool stop_audio() { return codec().Finish(false); }
