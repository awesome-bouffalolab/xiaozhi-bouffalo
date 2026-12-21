#pragma once
#include <esp_system.h>
#include <model_path.h>
#include <functional>
#include <string>
#include <vector>

// Unavailable optional component. LiteAudioEngine never constructs one with
// a null model list and CONFIG_USE_ESP_WAKE_WORD=0. It cannot start capture.
class AudioCodec;
class EspWakeWord final {
public:
    bool Initialize(AudioCodec*, srmodel_list_t*) { return false; }
    void OnWakeWordDetected(std::function<void(const std::string&)>) {}
    void Start() { esp_system_abort("WakeNet not built"); }
    void Feed(const std::vector<int16_t>&) { esp_system_abort("WakeNet not built"); }
    void Stop() {}
    void EncodeWakeWordData() { esp_system_abort("WakeNet not built"); }
    bool GetWakeWordOpus(std::vector<uint8_t>&) { return false; }
    const std::string& GetLastDetectedWakeWord() const { return empty_; }
    std::vector<std::string> GetWakeWords() const { return {}; }
    size_t GetFeedSize() const { return 0; }

private:
    std::string empty_;
};
