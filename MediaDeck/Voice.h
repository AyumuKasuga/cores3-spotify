#pragma once

#include <Arduino.h>

enum class VoiceStatus { Idle, Recording, Sending, Setup, NoSpeech, Offline, Rejected, Limited, Error };

constexpr uint32_t VoiceDurationMs = 10000;
void startVoice();
VoiceStatus voiceStatus();
uint32_t voiceStarted();
bool voiceRecord();
void voiceSend();
void voiceCancel();
String voiceTakeText();
#ifdef MEDIADECK_DIAGNOSTICS
struct VoiceLevels {
  int loudWindows = 0, peakRms = 0;
};
VoiceLevels voiceLevels();
#endif
bool saveVoiceKey(const String& key);
bool voiceKeySaved();
