#pragma once
#include "protocol.h"
// This board only negotiates WSS. Fail closed if the OTA response has no usable route.
class MqttProtocol final : public Protocol {
public:
    bool Start() override {
        SetError("MQTT unavailable");
        return false;
    }
    bool OpenAudioChannel() override { return false; }
    void CloseAudioChannel(bool) override {}
    bool IsAudioChannelOpened() const override { return false; }
    bool SendAudio(std::unique_ptr<AudioStreamPacket>) override { return false; }
    bool SendText(const std::string&) override { return false; }
};
