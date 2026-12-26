#include "Chimes.h"
#include "Voice.h"

#include <M5Unified.h>
#include <esp_heap_caps.h>

int chimeVolume = 28;

namespace {
int16_t* samples = nullptr;
bool speaking = false;
uint32_t quietSince = 0;
}  // namespace

void playChime(Chime chime) {
  if (chimeVolume <= 0 || chime == Chime::None || speaking || voiceStatus() == VoiceStatus::Recording ||
      M5.Mic.isRunning())
    return;
  if (!samples) samples = static_cast<int16_t*>(heap_caps_malloc(MaxChimeSamples * sizeof(int16_t), MALLOC_CAP_SPIRAM));
  const size_t count = samples ? renderChime(chime, samples) : 0;
  if (!count) return;
  if (!M5.Speaker.begin()) {
    M5.Speaker.end();
    return;
  }
  M5.Speaker.setVolume((chimeVolume * 255 + 50) / 100);
  M5.Speaker.playRaw(samples, count, ChimeRate);
  speaking = true;
  quietSince = millis();
}

void updateChimes() {
  if (!speaking) return;
  if (M5.Speaker.isPlaying()) quietSince = millis();
  // The driver still holds up to 43 ms of sound after it reports the end.
  else if (millis() - quietSince > 120) stopChimes();
}

void stopChimes() {
  if (!speaking) return;
  M5.Speaker.end();
  speaking = false;
}
