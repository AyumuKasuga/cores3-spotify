#include "CastLan.h"
#include "LocalArt.h"
#include "Pulse.h"
#include "Upnp.h"
#include "Spotify.h"
#include "Voice.h"
#include "Updater.h"

#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <atomic>
#include <algorithm>
#include <map>
#include <mdns.h>

namespace {
constexpr size_t MaxDevices = 12;
// Each Cast connection holds a TLS session of about 40 KB in internal RAM.
constexpr size_t MaxCastConnections = 2;
constexpr char Renderer[] = "urn:schemas-upnp-org:device:MediaRenderer:";

struct Command { char player[32]; Control control; int value; };
struct Target {
  uint32_t seen = 0, nextUpnp = 0;
  Upnp upnp;
  CastLan cast;

  const Media* selected() const {
    if (cast.media.available() && cast.media.player.active()) return &cast.media;
    if (upnp.media.available() && upnp.media.player.active()) return &upnp.media;
    if (upnp.media.available()) return &upnp.media;
    if (cast.media.available()) return &cast.media;
    return nullptr;
  }
  const Media* control(Control control) const {
    if (control == Volume || control == Mute) {
      if (cast.media.available() && (cast.media.player.controls & control)) return &cast.media;
      if (upnp.media.available() && (upnp.media.player.controls & control)) return &upnp.media;
    }
    const Media* selectedMedia = selected();
    return selectedMedia && (selectedMedia->player.controls & control) ? selectedMedia : nullptr;
  }
};

Preferences preferences;
String serialLine;
bool overflowed = false;
QueueHandle_t frames = nullptr, commands = nullptr, sightings = nullptr;
std::atomic<Connection> status{Connection::Setup};
std::atomic<CommandResult> result{CommandResult::None};
std::atomic<bool> displaySleeping{false};
std::map<String, std::unique_ptr<Target>> targets;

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

bool configure(const String& input) {
  JsonDocument data;
  if (deserializeJson(data, input)) return false;
  auto list = loadNetworks();
  return rememberWifi(list, data["ssid"] | "", data["password"] | "") && saveNetworks(list);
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
    case WIFI_REASON_MIC_FAILURE:
      return WifiJoin::WrongPassword;
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
      return WifiJoin::NotFound;
    default:
      return WifiJoin::Failed;
  }
}

void startJoin(const WifiNetwork& network) {
  disconnectReason = 0;
  WiFi.disconnect(false, false);
  WiFi.begin(network.ssid.c_str(), network.password.c_str());
}

// Tries a network the user picked on the display, and saves it once it connects.
bool joinRequested(const WifiRequest& request) {
  updateShared([&](WifiState& state) {
    state.join = WifiJoin::Joining;
    state.joining = request.ssid;
  });
  startJoin({request.ssid, request.password});
  const uint32_t started = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - started < 15000) {
    // A definite refusal ends the wait early.
    if (WiFi.status() == WL_CONNECT_FAILED || (disconnectReason.load() && joinFailure() != WifiJoin::Failed &&
                                                millis() - started > 4000)) break;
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

void found(Service service) {
  auto item = std::make_unique<Service>(std::move(service));
  Service* raw = item.get();
  if (xQueueSend(sightings, &raw, 0) == pdPASS) item.release();
}

String header(const String& packet, const char* field) {
  int start = 0;
  while ((start = packet.indexOf('\n', start)) >= 0) {
    ++start;
    int end = packet.indexOf('\n', start);
    if (end < 0) end = packet.length();
    const int colon = packet.indexOf(':', start);
    if (colon >= start && colon < end && packet.substring(start, colon).equalsIgnoreCase(field)) {
      String value = packet.substring(colon + 1, end);
      value.trim();
      return value;
    }
  }
  return "";
}

void search(WiFiUDP& udp, const String& service) {
  if (!udp.beginPacket(IPAddress(239, 255, 255, 250), 1900)) return;
  udp.print("M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\nST: ");
  udp.print(service + "1\r\n\r\n");
  udp.endPacket();
}

void upnpFound(WiFiUDP& udp) {
  char bytes[1600];
  const int count = udp.read(bytes, sizeof(bytes) - 1);
  if (count <= 0) return;
  bytes[count] = 0;
  const String packet = bytes;
  const String service = header(packet, "ST");
  const String url = header(packet, "LOCATION");
  const auto address = udp.remoteIP();
  if (localUrl(url, address) && service.startsWith(Renderer)) found({Protocol::Upnp, address, 0, "", url});
}

String castText(const mdns_result_t& result, const char* key) {
  for (size_t i = 0; i < result.txt_count; ++i) {
    if (!strcmp(result.txt[i].key, key)) return String(result.txt[i].value);
  }
  return "";
}

void castFound(const mdns_result_t& result) {
  const mdns_ip_addr_t* entry = result.addr;
  while (entry && entry->addr.type != ESP_IPADDR_TYPE_V4) entry = entry->next;
  if (!entry || !entry->addr.u_addr.ip4.addr || !result.port) return;
  const IPAddress address(entry->addr.u_addr.ip4.addr);
  String name = castText(result, "fn");
  if (name.isEmpty()) name = result.instance_name;
  String model = castText(result, "md");
  model.toLowerCase();
  String deviceName = name;
  deviceName.toLowerCase();
  found({Protocol::Cast, address, result.port, name, ""});
  if (model.indexOf("authentics") >= 0 || deviceName.indexOf("authentics") >= 0) {
    found({Protocol::Upnp, address, 0, name, "http://" + address.toString() + ":49152/description.xml"});
  }
}

// Looks for UPnP and Cast receivers at the same time. UPnP receivers count as soon as they answer; the
// Cast answers arrive together when the query ends.
void discover(bool cast, uint32_t duration) {
  mdns_search_once_t* query = !cast ? nullptr :
      mdns_query_async_new(nullptr, "_googlecast", "_tcp", MDNS_TYPE_PTR, duration, 20, nullptr);
  WiFiUDP udp;
  const bool listening = udp.begin(0);
  if (listening) search(udp, Renderer);
  const uint32_t started = millis();
  // An mDNS query can only be freed once it has ended, even if Wi-Fi is gone by then.
  while (query || (millis() - started < duration && WiFi.status() == WL_CONNECTED)) {
    mdns_result_t* results = nullptr;
    if (query && mdns_query_async_get_results(query, 0, &results, nullptr)) {
      for (const mdns_result_t* result = results; result; result = result->next) castFound(*result);
      mdns_query_results_free(results);
      mdns_query_async_delete(query);
      query = nullptr;
    }
    if (listening && udp.parsePacket() > 0) upnpFound(udp);
    else delay(25);
  }
  udp.stop();
}

void discoveryTask(void*) {
  IPAddress mdnsAddress;
  // The first look after joining Wi-Fi is short, so that Cast receivers show up sooner. The full one
  // follows at once and finds slower receivers.
  bool quick = true;
  for (;;) {
    pulse(Worker::Discovery);
    if (WiFi.status() == WL_CONNECTED) {
      const auto address = WiFi.localIP();
      if (address != mdnsAddress) {
        if (mdnsAddress) MDNS.end();
        mdnsAddress = MDNS.begin("cores3-mediadeck") ? address : IPAddress();
      }
      discover(bool(mdnsAddress), quick ? 1000 : 3000);
      for (int i = 0; !quick && i < 20 && WiFi.status() == WL_CONNECTED; ++i) delay(500);
      quick = false;
    } else {
      if (mdnsAddress) {
        MDNS.end();
        mdnsAddress = IPAddress();
      }
      quick = true;
      delay(100);
    }
  }
}

void registerSightings() {
  Service* item;
  while (xQueueReceive(sightings, &item, 0) == pdPASS) {
    std::unique_ptr<Service> service(item);
    const String id = service->address.toString();
    auto found = targets.find(id);
    if (found == targets.end()) {
      if (targets.size() >= MaxDevices) continue;
      auto target = std::make_unique<Target>();
      found = targets.emplace(id, std::move(target)).first;
    }
    auto& target = *found->second;
    target.seen = millis();
    if (service->protocol == Protocol::Upnp) target.upnp.discover(*service);
    if (service->protocol == Protocol::Cast) target.cast.discover(*service);
  }
}

void publish() {
  auto frame = std::make_unique<Frame>();
  frame->sampled = millis();
  for (const auto& entry : targets) {
    const Target& target = *entry.second;
    const Media* media = target.selected();
    if (!media) continue;
    Player snapshot = media->player;
    snapshot.id = entry.first;
    if (target.upnp.media.available()) snapshot.protocols |= 1;
    if (target.cast.media.available()) snapshot.protocols |= 2;
    const auto* volume = target.control(Volume);
    if (volume) {
      snapshot.controls |= Volume;
      snapshot.volume = volume->player.volume;
    }
    const auto* mute = target.control(Mute);
    if (mute) {
      snapshot.controls |= Mute;
      snapshot.muted = mute->player.muted;
    }
    if (target.cast.media.available() && !target.cast.media.player.name.isEmpty()) {
      snapshot.name = target.cast.media.player.name;
    }
    if (snapshot.state == "playing" && snapshot.position >= 0) {
      const uint32_t start = media == &target.cast.media && target.cast.positionAt ?
                             target.cast.positionAt : media->updated;
      snapshot.position += (frame->sampled - start) / 1000;
      if (snapshot.duration > 0) snapshot.position = std::min(snapshot.position, snapshot.duration);
    }
    // Artwork waits until the display wakes, so standby doesn't download images.
    if (!displaySleeping.load()) snapshot.art = artworkFor(snapshot.artKey);
    frame->players.push_back(std::move(snapshot));
  }
  Frame* stale;
  if (xQueueReceive(frames, &stale, 0) == pdPASS) delete stale;
  Frame* ready = frame.get();
  if (xQueueSend(frames, &ready, 0) == pdPASS) frame.release();
}

CommandResult run(const Command& command) {
  auto found = targets.find(String(command.player));
  if (found == targets.end()) return CommandResult::Gone;
  auto& target = *found->second;
  const Media* media = target.control(command.control);
  if (!media) return CommandResult::Unsupported;
  if (media == &target.cast.media) {
    return target.cast.command(command.control, command.value) ? CommandResult::Done : CommandResult::NoResponse;
  }
  const bool ok = target.upnp.command(command.control, command.value);
  if (ok) {
    auto& player = target.upnp.media.player;
    if (command.control == Volume) player.volume = command.value;
    if (command.control == Mute) player.muted = command.value != 0;
    if (command.control == Play || command.control == Pause) {
      if (player.state == "playing" && player.position >= 0) {
        player.position += (millis() - target.upnp.media.updated) / 1000;
      }
      target.upnp.media.updated = millis();
      player.state = command.control == Play ? "playing" : "paused";
      player.controls &= ~(Play | Pause);
      player.controls |= command.control == Play ? Pause : Play;
    }
  }
  target.nextUpnp = millis();
  return ok ? CommandResult::Done : CommandResult::NoResponse;
}

void networkTask(void*) {
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) { disconnectReason = info.wifi_sta_disconnected.reason; },
               ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  publishSaved();
  bool online = false;
  bool preferUpnp = false;
  uint32_t attemptAt = 0, lastFrame = 0, nextScan = 0;
  std::vector<size_t> candidates;
  size_t candidate = 0;
  bool attempting = false, rejoinNow = false;
  // Scanning before the first join would take about 3 seconds.
  const String last = preferences.getString("last");
  bool resuming = !last.isEmpty();
  for (;;) {
    pulse(Worker::Network);
    WifiRequest* raw;
    if (xQueueReceive(wifiRequests, &raw, 0) == pdPASS) {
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
    Command command;
    const bool ready = xQueueReceive(commands, &command, pdMS_TO_TICKS(40)) == pdPASS;
    if (WiFi.status() != WL_CONNECTED) {
      status = networks.empty() ? Connection::Setup : Connection::Wifi;
      if (ready) result = CommandResult::Offline;
      if (online) {
        for (auto& entry : targets) entry.second->cast.close();
        targets.clear();
        publish();
        updateShared([](WifiState& state) { state.ssid = state.ip = ""; });
        // Give the driver's own reconnect to the same network a chance first.
        attempting = !rejoinNow;
        attemptAt = millis();
        candidates.clear();
      }
      Service* stale;
      while (xQueueReceive(sightings, &stale, 0) == pdPASS) delete stale;
      online = rejoinNow = false;
      const uint32_t now = millis();
      // A network that isn't around needn't take the whole attempt.
      const bool missing = !candidates.empty() && joinFailure() == WifiJoin::NotFound;
      if (networks.empty() || (attempting && !missing && now - attemptAt < 15000) ||
          (!attempting && nextScan && int32_t(now - nextScan) < 0)) continue;
      if (!attempting && resuming) {
        const auto known = std::find_if(networks.begin(), networks.end(),
                                        [&](const WifiNetwork& network) { return network.ssid == last; });
        if (known != networks.end()) {
          candidates = {size_t(known - networks.begin())};
          candidate = 0;
          startJoin(*known);
          attempting = true;
          attemptAt = millis();
          continue;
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
          continue;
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
      continue;
    }
    if (!online) {
      online = true;
      attempting = resuming = false;
      nextScan = 0;
      saveLastNetwork(WiFi.SSID());
      configTime(0, 0, "time.cloudflare.com", "pool.ntp.org");
      updateShared([](WifiState& state) {
        state.ssid = WiFi.SSID();
        state.ip = WiFi.localIP().toString();
      });
    }
    status = Connection::Synced;
    registerSightings();
    if (ready) {
      const CommandResult outcome = run(command);
      publish();
      result = outcome;
      lastFrame = millis();
      continue;
    }
    const uint32_t now = millis();
    size_t connections = 0;
    Target* due = nullptr;
    for (auto it = targets.begin(); it != targets.end();) {
      auto& target = *it->second;
      if (now - target.seen > 120000 && !target.selected()) {
        it = targets.erase(it);
        continue;
      }
      ++it;
      if (target.cast.connected()) ++connections;
      if (!target.upnp.known() || (target.nextUpnp && int32_t(now - target.nextUpnp) < 0)) continue;
      if (!due || (due->nextUpnp && (!target.nextUpnp || int32_t(target.nextUpnp - due->nextUpnp) < 0))) due = &target;
    }
    bool attemptedCast = false;
    for (auto& entry : targets) {
      const bool allow = !attemptedCast && (!due || !preferUpnp) && connections < MaxCastConnections;
      if (entry.second->cast.poll(allow)) attemptedCast = true;
    }
    if (due && !attemptedCast) {
      due->upnp.poll();
      due->nextUpnp = millis() + (displaySleeping.load() ? 5000 : due->upnp.media.player.active() ? 1100 : 2800);
      preferUpnp = false;
    } else if (attemptedCast) {
      preferUpnp = true;
    }
    if (millis() - lastFrame >= 580) { publish(); lastFrame = millis(); }
  }
}
}

void startNetwork() {
  preferences.begin("mediadeck", false);
  networks = loadNetworks();
  status = networks.empty() ? Connection::Setup : Connection::Wifi;
  frames = xQueueCreate(1, sizeof(Frame*));
  commands = xQueueCreate(1, sizeof(Command));
  sightings = xQueueCreate(20, sizeof(Service*));
  wifiRequests = xQueueCreate(2, sizeof(WifiRequest*));
  wifiLock = xSemaphoreCreateMutex();
  TaskHandle_t discovery = nullptr;
  if (frames && commands && sightings && wifiRequests && wifiLock &&
      xTaskCreate(discoveryTask, "media-discovery", 6144, nullptr, 1, &discovery) == pdPASS &&
      xTaskCreate(networkTask, "media-net", 16500, nullptr, 1, nullptr) == pdPASS) return;
  if (discovery) vTaskDelete(discovery);
  if (sightings) vQueueDelete(sightings);
  if (commands) vQueueDelete(commands);
  if (frames) vQueueDelete(frames);
  frames = commands = sightings = nullptr;
  status = Connection::Error;
}

Connection connectionStatus() { return status.load(); }

Frame* nextFrame() {
  Frame* frame = nullptr;
  if (frames) xQueueReceive(frames, &frame, 0);
  return frame;
}

bool queueControl(const String& player, Control control, int value) {
  if (!commands || player.length() >= sizeof(Command::player)) return false;
  Command command{{}, control, value};
  player.toCharArray(command.player, sizeof(command.player));
  return xQueueSend(commands, &command, 0) == pdPASS;
}

CommandResult commandResult() { return result.exchange(CommandResult::None); }
void networkDisplaySleep(bool sleep) { displaySleeping.store(sleep); }
int wifiRssi() { return WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0; }

WifiState wifiState() {
  if (!wifiLock) return {};
  xSemaphoreTake(wifiLock, portMAX_DELAY);
  WifiState copy = shared;
  xSemaphoreGive(wifiLock);
  return copy;
}

namespace {
bool sendWifi(WifiRequest request) {
  if (!wifiRequests) return false;
  auto item = std::make_unique<WifiRequest>(std::move(request));
  WifiRequest* raw = item.get();
  if (xQueueSend(wifiRequests, &raw, 0) != pdPASS) return false;
  item.release();
  return true;
}
}  // namespace

bool wifiScan() { return sendWifi({WifiRequestKind::Scan, "", ""}); }
bool wifiJoin(const String& ssid, const String& password) {
  if (!validWifi(ssid, password)) return false;
  // Show the join as started right away so the display never reads an older result.
  if (wifiLock) updateShared([&](WifiState& state) {
    state.join = WifiJoin::Joining;
    state.joining = ssid;
  });
  return sendWifi({WifiRequestKind::Join, ssid, password});
}
bool wifiForget(const String& ssid) { return sendWifi({WifiRequestKind::Forget, ssid, ""}); }

extern void sendDisplayStatus();
extern void sendDisplayState();
#ifdef MEDIADECK_DIAGNOSTICS
extern void sendDisplayFrame();
extern void simulateDisplayTap(int x, int y);
extern void simulateDisplayTouch(bool down, int x, int y);
extern void simulateDisplayDemo(int count);
extern void simulateDisplayChime(int chime);
#endif

void pollSerial() {
  for (int count = 0; count < 256 && Serial.available(); ++count) {
    const char c = Serial.read();
    if (c == '\r') continue;
    if (c != '\n') {
      if (serialLine.length() < 1300) serialLine += c;
      else overflowed = true;
      continue;
    }
    if (!overflowed) {
      if (serialLine == "HELLO") Serial.println("OK MEDIADECK");
      else if (serialLine == "STATUS") sendDisplayStatus();
      else if (serialLine == "STATE") sendDisplayState();
#ifdef MEDIADECK_DIAGNOSTICS
      else if (serialLine == "FRAME") sendDisplayFrame();
      else if (serialLine.startsWith("TAP ")) {
        int x, y;
        if (sscanf(serialLine.c_str(), "TAP %d %d", &x, &y) == 2) simulateDisplayTap(x, y);
      } else if (serialLine == "TOUCH UP") {
        simulateDisplayTouch(false, 0, 0);
      } else if (serialLine.startsWith("TOUCH ")) {
        int x, y;
        if (sscanf(serialLine.c_str(), "TOUCH %d %d", &x, &y) == 2) simulateDisplayTouch(true, x, y);
      } else if (serialLine.startsWith("UPDATEFROM ")) {
        updateOfferLocal(serialLine.substring(11));
        Serial.println("OK UPDATEFROM");
      } else if (serialLine.startsWith("DEMO ")) {
        simulateDisplayDemo(serialLine.substring(5).toInt());
      } else if (serialLine.startsWith("CHIME ")) {
        simulateDisplayChime(serialLine.substring(6).toInt());
      }
#endif
      else if (serialLine.startsWith("VOICE ")) {
        const bool ok = saveVoiceKey(serialLine.substring(6));
        Serial.println(ok ? "OK VOICE" : "ERR VOICE");
      } else if (serialLine.startsWith("SPOTIFY ")) {
        const bool ok = serialLine == "SPOTIFY FORGET" ? forgetSpotifyLogin() :
                        saveSpotifyLogin(serialLine.substring(8));
        serialLine = "";
        Serial.println(ok ? "OK SPOTIFY" : "ERR SPOTIFY");
        if (ok) {
          Serial.flush();
          delay(200);
          ESP.restart();
        }
      } else if (serialLine.startsWith("CONFIG ")) {
        if (configure(serialLine.substring(7))) {
          Serial.println("OK CONFIG");
          Serial.flush();
          delay(200);
          ESP.restart();
        } else Serial.println("ERR CONFIG");
      }
    }
    serialLine = "";
    overflowed = false;
  }
}
