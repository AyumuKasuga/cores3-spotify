#include "Updater.h"
#include "Release.h"
#include "Spotify.h"
#include "UpdateKey.h"
#include "Version.h"

#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <Update.h>
#include <WiFi.h>
#include <atomic>
#include <esp_ota_ops.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <memory>
#include <vector>

extern const uint8_t rootca_crt_bundle_start[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t rootca_crt_bundle_end[] asm("_binary_x509_crt_bundle_end");

// Keep each new build on probation until it proves itself (see updateKeepHealthy). If it restarts
// before then, the bootloader returns to the previous build.
extern "C" bool verifyRollbackLater() { return true; }

namespace {
constexpr uint32_t HealthyAfterMs = 30000;
constexpr uint32_t FirstCheckMs = 120000, CheckEveryMs = 24UL * 60 * 60 * 1000;
constexpr size_t MaxSignature = 160;
enum class Job { Check, QuietCheck, Install };

SemaphoreHandle_t lock = nullptr;
UpdateStatus status;
ReleaseInfo release;
bool localRelease = false;
std::atomic<bool> busy{false};
bool healthy = false;
uint32_t nextCheck = FirstCheckMs;

bool configured() { return strlen(MEDIADECK_UPDATE_REPO) > 0 && strlen(UpdatePublicKey) > 0; }

template <typename Change>
void update(Change change) {
  xSemaphoreTake(lock, portMAX_DELAY);
  change(status);
  xSemaphoreGive(lock);
}

void fail(const char* message) {
  update([&](UpdateStatus& state) {
    state.phase = UpdatePhase::Failed;
    state.error = message;
  });
}

// One HTTP GET. The TLS client gets the certificate bundle again for every connection, because
// stopping it clears the bundle.
struct Request {
  NetworkClientSecure tls;
  NetworkClient tcp;
  HTTPClient http;
};

// Opens `url`, following up to 5 redirects with a fresh connection each time. Returns the final
// HTTP status, or a negative HTTPClient error.
int get(std::unique_ptr<Request>& request, String url, const char* accept = nullptr) {
  for (int hop = 0; hop < 6; ++hop) {
    request.reset(new Request);
    NetworkClient* client = &request->tcp;
    if (url.startsWith("https://")) {
      request->tls.setCACertBundle(rootca_crt_bundle_start, rootca_crt_bundle_end - rootca_crt_bundle_start);
      request->tls.setHandshakeTimeout(10);
      client = &request->tls;
    } else if (!localRelease || !url.startsWith("http://")) {
      // Only diagnostics builds accept plain HTTP, and only for a build offered over USB.
      return HTTPC_ERROR_CONNECTION_REFUSED;
    }
    HTTPClient& http = request->http;
    http.setConnectTimeout(8000);
    http.setTimeout(15000);
    http.setReuse(false);
    http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    http.setUserAgent("MediaDeck/" MEDIADECK_VERSION);
    const char* headers[] = {"Location"};
    http.collectHeaders(headers, 1);
    if (!http.begin(*client, url)) return HTTPC_ERROR_CONNECTION_REFUSED;
    if (accept) http.addHeader("Accept", accept);
    const int code = http.GET();
    if (code != 301 && code != 302 && code != 303 && code != 307 && code != 308) return code;
    url = http.header("Location");
    if (!url.startsWith("https://") && !(localRelease && url.startsWith("http://"))) return HTTPC_ERROR_CONNECTION_REFUSED;
  }
  return HTTPC_ERROR_CONNECTION_REFUSED;
}

void check(bool quiet) {
  std::unique_ptr<Request> request;
  const int code = get(request, "https://api.github.com/repos/" MEDIADECK_UPDATE_REPO "/releases/latest",
                       "application/vnd.github+json");
  if (code != 200) {
    if (quiet) {
      update([](UpdateStatus& state) { state.phase = UpdatePhase::Idle; });
    } else {
      fail(code == 404 ? "No release published yet" :
           code == 403 || code == 429 ? "GitHub limit reached. Try later." : "Couldn't reach GitHub");
    }
    return;
  }
  const String body = request->http.getString();
  request.reset();
  JsonDocument filter;
  filter["tag_name"] = filter["draft"] = filter["prerelease"] = true;
  auto asset = filter["assets"][0].to<JsonObject>();
  asset["name"] = asset["size"] = asset["browser_download_url"] = true;
  JsonDocument data;
  ReleaseInfo latest;
  if (deserializeJson(data, body, DeserializationOption::Filter(filter)) ||
      !parseRelease(data.as<JsonVariantConst>(), latest)) {
    if (quiet) update([](UpdateStatus& state) { state.phase = UpdatePhase::Idle; });
    else fail("The latest release has no firmware");
    return;
  }
  const bool newer = versionNewer(latest.tag, MEDIADECK_VERSION);
  release = latest;
  localRelease = false;
  update([&](UpdateStatus& state) {
    state.phase = newer ? UpdatePhase::Available : UpdatePhase::UpToDate;
    state.latest = latest.tag;
  });
}

bool signatureValid(const uint8_t* hash, const std::vector<uint8_t>& signature) {
  mbedtls_pk_context key;
  mbedtls_pk_init(&key);
  const bool valid =
      mbedtls_pk_parse_public_key(&key, reinterpret_cast<const unsigned char*>(UpdatePublicKey),
                                  strlen(UpdatePublicKey) + 1) == 0 &&
      mbedtls_pk_can_do(&key, MBEDTLS_PK_ECKEY) &&
      mbedtls_pk_verify(&key, MBEDTLS_MD_SHA256, hash, 32, signature.data(), signature.size()) == 0;
  mbedtls_pk_free(&key);
  return valid;
}

bool readSignature(std::vector<uint8_t>& signature) {
  std::unique_ptr<Request> request;
  if (get(request, release.signatureUrl) != 200) return false;
  const String body = request->http.getString();
  if (body.isEmpty() || body.length() > MaxSignature) return false;
  signature.assign(body.begin(), body.end());
  return true;
}

void install() {
  update([](UpdateStatus& state) {
    state.phase = UpdatePhase::Downloading;
    state.progress = 0;
  });
  std::vector<uint8_t> signature;
  if (!readSignature(signature)) return fail("Couldn't download the update");
  std::unique_ptr<Request> request;
  if (get(request, release.binaryUrl) != 200) return fail("Couldn't download the update");
  const int size = request->http.getSize();
  if (size <= 0 || size_t(size) > MaxFirmwareSize || (release.binarySize && size_t(size) != release.binarySize)) {
    return fail("The update has an unexpected size");
  }
  if (!Update.begin(size)) return fail("Not enough space for the update");
  std::unique_ptr<uint8_t[]> buffer(new (std::nothrow) uint8_t[4096]);
  if (!buffer) {
    Update.abort();
    return fail("Not enough memory for the update");
  }
  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts(&sha, 0);
  NetworkClient* stream = request->http.getStreamPtr();
  int received = 0;
  uint32_t lastData = millis();
  while (received < size && millis() - lastData < 20000) {
    const int available = stream->available();
    if (available <= 0) {
      if (!stream->connected()) break;
      delay(5);
      continue;
    }
    const int count = stream->readBytes(buffer.get(), std::min(available, std::min(4096, size - received)));
    if (count <= 0) continue;
    lastData = millis();
    mbedtls_sha256_update(&sha, buffer.get(), count);
    if (Update.write(buffer.get(), count) != size_t(count)) break;
    received += count;
    const int percent = int64_t(received) * 100 / size;
    update([&](UpdateStatus& state) { state.progress = percent; });
  }
  uint8_t hash[32];
  mbedtls_sha256_finish(&sha, hash);
  mbedtls_sha256_free(&sha);
  request.reset();
  if (received != size) {
    Update.abort();
    return fail("The download was interrupted");
  }
  // The signature covers the exact image. Nothing becomes bootable until it checks out.
  if (!signatureValid(hash, signature)) {
    Update.abort();
    return fail("Update rejected: bad signature");
  }
  if (!Update.end()) return fail("Couldn't install the update");
  update([](UpdateStatus& state) { state.phase = UpdatePhase::Restarting; });
  delay(1500);
  ESP.restart();
}

void worker(void* argument) {
  const Job job = Job(reinterpret_cast<uintptr_t>(argument));
  if (job == Job::Install) {
    // Spotify's polling pauses so its TLS connection's memory is free for the download.
    spotifyPause(true);
    install();
    spotifyPause(false);
  } else {
    check(job == Job::QuietCheck);
  }
  busy = false;
  vTaskDelete(nullptr);
}

bool run(Job job) {
  const bool allowed = configured() || (job == Job::Install && localRelease && strlen(UpdatePublicKey) > 0);
  if (!lock || !allowed || WiFi.status() != WL_CONNECTED || busy.exchange(true)) return false;
  if (job != Job::QuietCheck) {
    update([&](UpdateStatus& state) {
      state.phase = job == Job::Install ? UpdatePhase::Downloading : UpdatePhase::Checking;
      state.progress = 0;
      state.error = "";
    });
  }
  if (xTaskCreate(worker, "update", 12288, reinterpret_cast<void*>(uintptr_t(job)), 1, nullptr) == pdPASS) return true;
  busy = false;
  fail("Not enough memory to check");
  return false;
}
}  // namespace

void startUpdater() {
  lock = xSemaphoreCreateMutex();
  status.phase = configured() ? UpdatePhase::Idle : UpdatePhase::Unavailable;
}

UpdateStatus updateStatus() {
  if (!lock) return {};
  xSemaphoreTake(lock, portMAX_DELAY);
  UpdateStatus copy = status;
  xSemaphoreGive(lock);
  return copy;
}

bool updateCheck() { return run(Job::Check); }

bool updateInstall() {
  const auto phase = updateStatus().phase;
  return (phase == UpdatePhase::Available || (phase == UpdatePhase::Failed && !release.binaryUrl.isEmpty())) &&
         run(Job::Install);
}

void updateKeepHealthy() {
  const uint32_t now = millis();
  // A new build is kept once it has joined Wi-Fi and run for 30 seconds.
  if (!healthy && now > HealthyAfterMs && WiFi.status() == WL_CONNECTED) {
    healthy = true;
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
      esp_ota_mark_app_valid_cancel_rollback();
    }
  }
  // Look for a new release in the background once soon after startup, then daily.
  if (configured() && int32_t(now - nextCheck) >= 0 && WiFi.status() == WL_CONNECTED) {
    nextCheck = now + CheckEveryMs;
    const auto phase = updateStatus().phase;
    if (phase == UpdatePhase::Idle || phase == UpdatePhase::UpToDate) run(Job::QuietCheck);
  }
}

#ifdef MEDIADECK_DIAGNOSTICS
void updateOfferLocal(const String& baseUrl) {
  if (!lock || busy.load() || strlen(UpdatePublicKey) == 0) return;
  release = {"local build", baseUrl + "/" + ReleaseBinary, baseUrl + "/" + ReleaseSignature, 0};
  localRelease = true;
  update([](UpdateStatus& state) {
    state.phase = UpdatePhase::Available;
    state.latest = "local build";
    state.error = "";
  });
}
#endif
