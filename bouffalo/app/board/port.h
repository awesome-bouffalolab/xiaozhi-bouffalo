#pragma once

class AudioCodec;

bool prepare_audio();
bool audio_ok();
void allow_capture(bool enabled);
bool stop_audio();
AudioCodec* BoardAudioCodec();
