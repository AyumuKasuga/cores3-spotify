#include "WifiLink.h"

#include <ArduinoJson.h>
#include <Preferences.h>
#include <WiFi.h>
#include <algorithm>
#include <atomic>

namespace {
Preferences preferences;

// Saved networks are owned by the network task after startup. USB CONFIG adds one and restarts.
std::vector<WifiNetwork> networks;
enum class WifiRequestKind { Scan, Join, Forget };
struct WifiRequest {
  WifiRequestKind kind;
  String ssid, password;
};
QueueHandle_t wifiRequests = nullptr;
SemaphoreHandle_t wifiLock = nullptr;
WifiState shared;
std::atomic<uint8_t> disconnectReason{0};

// Progress through the networks to try. `candidates` holds indexes into `networks`.
std::vector<size_t> candidates;
size_t candidate = 0;
uint32_t attemptAt = 0, nextScan = 0;
bool attempting = false, rejoinNow = false;
// Startup tries the last network first, because scanning before the first join would take about 3 seconds.
String last;
bool resuming = false;

std::vector<WifiNetwork> loadNetworks() {
  const String stored = preferences.getString("networks");
  return parseWifiNetworks(stored.isEmpty() ? preferences.getString("config") : stored);
}

bool saveNetworks(const std::vector<WifiNetwork>& list) {
  const String payload = serializeWifiNetworks(list);
  if (preferences.putString("networks", payload) != payload.length()) return false;
  if (preferences.isKey("config")) preferences.remove("config");
  return true;
}

// The network that worked last, which startup tries before looking around.
void saveLastNetwork(const String& ssid) {
  if (!ssid.isEmpty() && preferences.getString("last") != ssid) preferences.putString("last", ssid);
}

template <typename Change>
void updateShared(Change change) {
  xSemaphoreTake(wifiLock, portMAX_DELAY);
  change(shared);
  xSemaphoreGive(wifiLock);
}

void publishSaved() {
  std::vector<String> names;
  for (const auto& network : networks) names.push_back(network.ssid);
  updateShared([&](WifiState& state) { state.saved = std::move(names); });
}

std::vector<WifiSighting> scanNetworks() {
  updateShared([](WifiState& state) { state.scanning = true; });
  std::vector<WifiSighting> seen;
  const int count = WiFi.scanNetworks(false, false);
  for (int i = 0; i < count; ++i) {
    const String name = WiFi.SSID(i);
    if (name.isEmpty()) continue;
    const int rssi = WiFi.RSSI(i);
    auto known = std::find_if(seen.begin(), seen.end(), [&](const auto& entry) { return entry.ssid == name; });
    if (known == seen.end()) seen.push_back({name, rssi, WiFi.encryptionType(i) != WIFI_AUTH_OPEN});
    else known->rssi = std::max(known->rssi, rssi);
  }
  WiFi.scanDelete();
  std::sort(seen.begin(), seen.end(), [](const auto& a, const auto& b) { return a.rssi > b.rssi; });
  updateShared([&](WifiState& state) {
    state.scan = seen;
    state.scanning = false;
  });
  return seen;
}

WifiJoin joinFailure() {
  switch (disconnectReason.load()) {
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE: return WifiJoin::WrongPassword;
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD: return WifiJoin::NotFound;
    default: return WifiJoin::Failed;
  }
}

void startJoin(const WifiNetwork& network) {
  disconnectReason = 0;
  WiFi.disconnect(false, false);
  WiFi.begin(network.ssid.c_str(), network.password.c_str());
}

// Tries a network the user picked on the display, and saves it once it connects.
bool joinRequested(const WifiRequest& request) {
  updateShared([](WifiState& state) { state.join = WifiJoin::Joining; });
  startJoin({request.ssid, request.password});
  const uint32_t started = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - started < 15000) {
    // A definite refusal ends the wait early.
    if (WiFi.status() == WL_CONNECT_FAILED ||
        (disconnectReason.load() && joinFailure() != WifiJoin::Failed && millis() - started > 4000))
      break;
    delay(100);
  }
  WifiJoin outcome = WifiJoin::Joined;
  if (WiFi.status() == WL_CONNECTED) {
    rememberWifi(networks, request.ssid, request.password);
    if (!saveNetworks(networks)) outcome = WifiJoin::Failed;
    publishSaved();
  } else {
    outcome = joinFailure();
    WiFi.disconnect(false, false);
  }
  updateShared([&](WifiState& state) {
    state.join = outcome;
    state.ssid = WiFi.status() == WL_CONNECTED ? WiFi.SSID() : "";
    state.ip = WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : "";
  });
  return WiFi.status() == WL_CONNECTED;
}

bool sendWifi(WifiRequest request) {
  if (!wifiRequests) return false;
  auto item = std::make_unique<WifiRequest>(std::move(request));
  WifiRequest* raw = item.get();
  if (xQueueSend(wifiRequests, &raw, 0) != pdPASS) return false;
  item.release();
  return true;
}
}  // namespace

bool startWifi() {
  preferences.begin("mediadeck", false);
  networks = loadNetworks();
  wifiRequests = xQueueCreate(2, sizeof(WifiRequest*));
  wifiLock = xSemaphoreCreateMutex();
  return wifiRequests && wifiLock;
}

void beginWifi() {
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) { disconnectReason = info.wifi_sta_disconnected.reason; },
               ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  publishSaved();
  last = preferences.getString("last");
  resuming = !last.isEmpty();
}

bool hasSavedWifi() { return !networks.empty(); }

void handleWifiRequest() {
  WifiRequest* raw;
  if (xQueueReceive(wifiRequests, &raw, 0) != pdPASS) return;
  std::unique_ptr<WifiRequest> request(raw);
  if (request->kind == WifiRequestKind::Scan) {
    scanNetworks();
  } else if (request->kind == WifiRequestKind::Join) {
    // After a failed join, go straight back to the saved networks.
    rejoinNow = !joinRequested(*request);
    attempting = resuming = false;
    nextScan = 0;
  } else if (forgetWifi(networks, request->ssid)) {
    saveNetworks(networks);
    publishSaved();
    // The list that these point into has changed.
    candidates.clear();
    resuming = false;
    if (WiFi.SSID() == request->ssid) WiFi.disconnect(false, false);
  }
}

void wifiConnected() {
  attempting = resuming = false;
  nextScan = 0;
  saveLastNetwork(WiFi.SSID());
  updateShared([](WifiState& state) {
    state.ssid = WiFi.SSID();
    state.ip = WiFi.localIP().toString();
  });
}

void wifiLost() {
  updateShared([](WifiState& state) { state.ssid = state.ip = ""; });
  // Give the driver's own reconnect to the same network a chance first.
  attempting = !rejoinNow;
  attemptAt = millis();
  candidates.clear();
}

void reconnectWifi() {
  rejoinNow = false;
  const uint32_t now = millis();
  // A network that isn't around needn't take the whole attempt.
  const bool missing = !candidates.empty() && joinFailure() == WifiJoin::NotFound;
  if (networks.empty() || (attempting && !missing && now - attemptAt < 15000) ||
      (!attempting && nextScan && int32_t(now - nextScan) < 0))
    return;
  if (!attempting && resuming) {
    const auto known = std::find_if(networks.begin(), networks.end(),
                                    [&](const WifiNetwork& network) { return network.ssid == last; });
    if (known != networks.end()) {
      candidates = {size_t(known - networks.begin())};
      candidate = 0;
      startJoin(*known);
      attempting = true;
      attemptAt = millis();
      return;
    }
    resuming = false;
  }
  // Try saved networks in turn, strongest first, then rescan after a short pause.
  if (!attempting || candidate + 1 >= candidates.size()) {
    if (attempting) {
      attempting = false;
      candidates.clear();
      nextScan = resuming ? 0 : now + 10000;
      resuming = false;
      return;
    }
    // The driver refuses to scan while it is still trying to join.
    WiFi.disconnect(false, false);
    candidates = wifiCandidates(networks, scanNetworks());
    candidate = 0;
  } else {
    ++candidate;
  }
  startJoin(networks[candidates[candidate]]);
  attempting = true;
  attemptAt = millis();
}

bool configureWifi(const String& input) {
  JsonDocument data;
  if (deserializeJson(data, input)) return false;
  auto list = loadNetworks();
  return rememberWifi(list, data["ssid"] | "", data["password"] | "") && saveNetworks(list);
}

int wifiRssi() { return WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0; }

WifiState wifiState() {
  if (!wifiLock) return {};
  xSemaphoreTake(wifiLock, portMAX_DELAY);
  WifiState copy = shared;
  xSemaphoreGive(wifiLock);
  return copy;
}

bool wifiScan() { return sendWifi({WifiRequestKind::Scan, "", ""}); }
bool wifiJoin(const String& ssid, const String& password) {
  if (!validWifi(ssid, password)) return false;
  // Show the join as started right away so the display never reads an older result.
  if (wifiLock) updateShared([](WifiState& state) { state.join = WifiJoin::Joining; });
  return sendWifi({WifiRequestKind::Join, ssid, password});
}
bool wifiForget(const String& ssid) { return sendWifi({WifiRequestKind::Forget, ssid, ""}); }
