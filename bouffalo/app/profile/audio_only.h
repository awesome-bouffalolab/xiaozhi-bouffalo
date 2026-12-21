#pragma once
// The upstream service unconditionally includes the UDP debugger even in an
// offline build. Only its unique_ptr member is needed; no network or debugger.
#if CONFIG_USE_AUDIO_DEBUGGER || CONFIG_USE_AUDIO_PROCESSOR || CONFIG_USE_ESP_WAKE_WORD
#error "Audio-only profile requires lite audio without UDP, WakeNet or AFE"
#endif
#ifndef AUDIO_DEBUGGER_H
#define AUDIO_DEBUGGER_H
class AudioDebugger final {
public:
    AudioDebugger() = delete;
};
#endif
