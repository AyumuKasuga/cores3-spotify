#include "Voice.h"
#include "Countdown.h"
#include "Lan.h"
#include "Spotify.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <M5Unified.h>
#include <Preferences.h>
#include <WiFi.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <esp_heap_caps.h>

namespace {
constexpr uint32_t SampleRate = 16000;
constexpr size_t Chunk = SampleRate / 20;
constexpr size_t MaxSamples = SampleRate * VoiceDurationMs / 1000;
constexpr size_t WavHeader = 44;
constexpr char Prefix[] =
    "--MediaDeckUpload\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\nwhisper-large-v3-turbo\r\n"
    "--MediaDeckUpload\r\nContent-Disposition: form-data; name=\"response_format\"\r\n\r\nverbose_json\r\n"
    "--MediaDeckUpload\r\nContent-Disposition: form-data; name=\"temperature\"\r\n\r\n0\r\n"
    "--MediaDeckUpload\r\nContent-Disposition: form-data; name=\"file\"; filename=\"search.wav\"\r\n"
    "Content-Type: audio/wav\r\n\r\n";
constexpr char Suffix[] = "\r\n--MediaDeckUpload--\r\n";
constexpr size_t PrefixSize = sizeof(Prefix) - 1;
constexpr size_t AudioOffset = (PrefixSize + WavHeader + 1) & ~size_t(1);
enum class Capture { Record, Send, Cancel };
std::atomic<Capture> action{Capture::Record};
std::atomic<VoiceStatus> status{VoiceStatus::Idle};
std::atomic<uint32_t> started{0};
// Set by the task before it reports Limited, and read by the display only while the task rests.
Countdown limited;
// A 50 ms window counts as speech above this RMS level. Whisper invents text for silence.
constexpr int SpeechRms = 180;
constexpr int SpeechWindows = 2;
constexpr float NoSpeechProbability = 0.6f;
#ifdef MEDIADECK_DIAGNOSTICS
std::atomic<int> lastLoudWindows{0}, lastPeakRms{0};
#endif
TaskHandle_t worker;
QueueHandle_t transcripts;

String loadKey() {
  Preferences settings;
  if (!settings.begin("mediadeck-voice", true)) return "";
  return settings.getString("groq");
}

void littleEndian(uint8_t* out, uint32_t value, int bytes) {
  for (int i = 0; i < bytes; ++i) out[i] = uint8_t(value >> (i * 8));
}

void writeWav(uint8_t* header, size_t audioBytes) {
  memcpy(header, "RIFF", 4);
  littleEndian(header + 4, audioBytes + 36, 4);
  memcpy(header + 8, "WAVEfmt ", 8);
  littleEndian(header + 16, 16, 4);
  littleEndian(header + 20, 1, 2);
  littleEndian(header + 22, 1, 2);
  littleEndian(header + 24, SampleRate, 4);
  littleEndian(header + 28, SampleRate * sizeof(int16_t), 4);
  littleEndian(header + 32, sizeof(int16_t), 2);
  littleEndian(header + 34, 16, 2);
  memcpy(header + 36, "data", 4);
  littleEndian(header + 40, audioBytes, 4);
}

VoiceStatus runVoice() {
  const String key = loadKey();
  if (key.isEmpty()) return VoiceStatus::Setup;
  if (WiFi.status() != WL_CONNECTED) return VoiceStatus::Offline;
  std::unique_ptr<uint8_t, decltype(&free)> buffer(
      static_cast<uint8_t*>(
          heap_caps_malloc(AudioOffset + MaxSamples * sizeof(int16_t) + sizeof(Suffix), MALLOC_CAP_SPIRAM)),
      free);
  if (!buffer) return VoiceStatus::Error;
  auto* samples = reinterpret_cast<int16_t*>(buffer.get() + AudioOffset);
  size_t count = 0;
  bool recorded = true;
  const auto waitForSlots = [](size_t busy, uint32_t timeout) {
    const uint32_t deadline = millis() + timeout;
    while (M5.Mic.isRecording() > busy && int32_t(millis() - deadline) < 0) delay(2);
    return M5.Mic.isRecording() <= busy;
  };
  while (action.load() == Capture::Record && millis() - started.load() < VoiceDurationMs && count < MaxSamples) {
    // Keep two chunks queued so the mic task never idles between them.
    if (!waitForSlots(1, 250) || !M5.Mic.record(samples + count, Chunk, SampleRate)) {
      recorded = false;
      break;
    }
    count += Chunk;
  }
  if (!waitForSlots(0, 300)) recorded = false;
  M5.Mic.end();
  if (action.load() == Capture::Cancel) return VoiceStatus::Idle;
  if (!recorded) return VoiceStatus::Error;
  int loudWindows = 0;
  int64_t peakEnergy = 0;
  for (size_t window = 0; window + Chunk <= count; window += Chunk) {
    int64_t sum = 0, energy = 0;
    for (size_t i = window; i < window + Chunk; ++i) sum += samples[i];
    const int64_t mean = sum / int64_t(Chunk);
    for (size_t i = window; i < window + Chunk; ++i) energy += (samples[i] - mean) * (samples[i] - mean);
    if (energy >= int64_t(SpeechRms) * SpeechRms * int64_t(Chunk)) ++loudWindows;
    peakEnergy = std::max(peakEnergy, energy);
  }
#ifdef MEDIADECK_DIAGNOSTICS
  lastLoudWindows.store(loudWindows);
  lastPeakRms.store(int(sqrtf(float(peakEnergy) / Chunk)));
#else
  (void)peakEnergy;
#endif
  if (count < SampleRate / 4 || loudWindows < SpeechWindows) return VoiceStatus::NoSpeech;
  status.store(VoiceStatus::Sending);
  const size_t bytes = count * sizeof(int16_t);
  const size_t suffixAt = PrefixSize + WavHeader + bytes;
  memmove(buffer.get() + PrefixSize + WavHeader, samples, bytes);
  memcpy(buffer.get(), Prefix, PrefixSize);
  writeWav(buffer.get() + PrefixSize, bytes);
  memcpy(buffer.get() + suffixAt, Suffix, sizeof(Suffix) - 1);
  String response;
  int retryAfter = 0, code = 0;
  for (int attempt = 0; attempt < 2; ++attempt) {
    code = httpsTranscribe(buffer.get(), suffixAt + sizeof(Suffix) - 1, "multipart/form-data; boundary=MediaDeckUpload",
                           key, response, retryAfter);
    // Retry once when the connection or TLS handshake failed before the clip was sent.
    if (code != HTTPC_ERROR_CONNECTION_REFUSED) break;
    delay(400);
  }
  if (code == 401 || code == 403) return VoiceStatus::Rejected;
  if (code == 429) {
    limited.start(millis(), std::clamp(retryAfter > 0 ? retryAfter : 30, 1, 3600) * 1000);
    return VoiceStatus::Limited;
  }
  if (code <= 0) return VoiceStatus::Offline;
  JsonDocument data;
  if (code != 200 || deserializeJson(data, response)) return VoiceStatus::Error;
  const auto segments = data["segments"].as<JsonArrayConst>();
  bool speech = !segments.size();
  for (JsonVariantConst segment : segments) speech |= (segment["no_speech_prob"] | 0.0f) <= NoSpeechProbability;
  if (!speech) return VoiceStatus::NoSpeech;
  auto text = std::make_unique<String>(data["text"] | "");
  text->trim();
  if (text->isEmpty()) return VoiceStatus::NoSpeech;
  if (text->length() > MaxSearchQuery) return VoiceStatus::Error;
  String* ptr = text.get();
  if (xQueueSend(transcripts, &ptr, 0) == pdPASS) text.release();
  return VoiceStatus::Idle;
}

void voiceTask(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    status.store(runVoice());
  }
}
}  // namespace

void startVoice() {
  transcripts = xQueueCreate(1, sizeof(String*));
  if (transcripts && xTaskCreate(voiceTask, "voice-search", 10000, nullptr, 1, &worker) == pdPASS) return;
  if (transcripts) vQueueDelete(transcripts);
  transcripts = nullptr;
  worker = nullptr;
  status.store(VoiceStatus::Error);
}

VoiceStatus voiceStatus() { return status.load(); }
uint32_t voiceStarted() { return started.load(); }
bool voiceRecord() {
  if (!worker || status.load() == VoiceStatus::Recording || status.load() == VoiceStatus::Sending) return false;
  if (limited.left(millis())) {
    status.store(VoiceStatus::Limited);
    return false;
  }
  voiceTakeText();
  action.store(Capture::Record);
  started.store(millis());
  status.store(VoiceStatus::Recording);
  xTaskNotifyGive(worker);
  return true;
}
void voiceSend() {
  if (status.load() == VoiceStatus::Recording) action.store(Capture::Send);
}
void voiceCancel() {
  if (status.load() == VoiceStatus::Recording) action.store(Capture::Cancel);
}
String voiceTakeText() {
  String* ptr;
  if (!transcripts || xQueueReceive(transcripts, &ptr, 0) != pdPASS) return "";
  std::unique_ptr<String> text(ptr);
  return std::move(*text);
}

#ifdef MEDIADECK_DIAGNOSTICS
VoiceLevels voiceLevels() { return {lastLoudWindows.load(), lastPeakRms.load()}; }
#endif

bool voiceKeySaved() { return !loadKey().isEmpty(); }

bool saveVoiceKey(const String& key) {
  const bool forget = key == "FORGET";
  if (!forget && (key.length() < 20 || key.length() > 200 || !std::all_of(key.begin(), key.end(), [](unsigned char ch) {
                    return isalnum(ch) || ch == '-' || ch == '_';
                  }))) {
    return false;
  }
  Preferences settings;
  if (!settings.begin("mediadeck-voice", false)) return false;
  if (forget) return !settings.isKey("groq") || settings.remove("groq");
  return settings.putString("groq", key) == key.length();
}
