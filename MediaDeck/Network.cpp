#include "CastLan.h"
#include "LocalArt.h"
#include "Upnp.h"
#include "Spotify.h"
#include "Voice.h"

#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <atomic>
#include <map>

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
String ssid, password, serialLine;
bool overflowed = false;
QueueHandle_t frames = nullptr, commands = nullptr, sightings = nullptr;
std::atomic<Connection> status{Connection::Setup};
std::atomic<CommandResult> result{CommandResult::None};
std::atomic<bool> displaySleeping{false};
std::map<String, std::unique_ptr<Target>> targets;

bool configure(const String& input, bool persist) {
  JsonDocument data;
  if (deserializeJson(data, input)) return false;
  const String network = data["ssid"] | "";
  const String key = data["password"] | "";
  if (network.isEmpty() || network.length() > 32 || key.length() > 64) return false;
  if (persist) {
    JsonDocument wifi;
    wifi["ssid"] = network;
    wifi["password"] = key;
    String payload;
    serializeJson(wifi, payload);
    return preferences.putString("config", payload) == payload.length();
  }
  ssid = network;
  password = key;
  return true;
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

void discoverUpnp() {
  WiFiUDP udp;
  if (udp.begin(0)) {
    search(udp, Renderer);
    const uint32_t start = millis();
    while (millis() - start < 2300 && WiFi.status() == WL_CONNECTED) {
      const int total = udp.parsePacket();
      if (total <= 0) { delay(25); continue; }
      char bytes[1600];
      const int count = udp.read(bytes, sizeof(bytes) - 1);
      if (count <= 0) continue;
      bytes[count] = 0;
      const String packet = bytes;
      const String service = header(packet, "ST");
      const String url = header(packet, "LOCATION");
      const auto address = udp.remoteIP();
      if (!localUrl(url, address)) continue;
      if (service.startsWith(Renderer)) found({Protocol::Upnp, address, 0, "", url});
    }
    udp.stop();
  }
}

void discoverCast() {
  const int count = MDNS.queryService("googlecast", "tcp");
  for (int i = 0; i < count; ++i) {
    const IPAddress address = MDNS.address(i);
    const uint16_t port = MDNS.port(i);
    if (!address || !port) continue;
    String name = MDNS.txt(i, "fn");
    if (name.isEmpty()) name = MDNS.instanceName(i);
    String model = MDNS.txt(i, "md");
    model.toLowerCase();
    String deviceName = name;
    deviceName.toLowerCase();
    found({Protocol::Cast, address, port, name, ""});
    if (model.indexOf("authentics") >= 0 || deviceName.indexOf("authentics") >= 0) {
      found({Protocol::Upnp, address, 0, name, "http://" + address.toString() + ":49152/description.xml"});
    }
  }
}

void discoveryTask(void*) {
  IPAddress mdnsAddress;
  for (;;) {
    if (WiFi.status() == WL_CONNECTED) {
      const auto address = WiFi.localIP();
      if (address != mdnsAddress) {
        if (mdnsAddress) MDNS.end();
        mdnsAddress = MDNS.begin("cores3-mediadeck") ? address : IPAddress();
      }
      discoverUpnp();
      if (mdnsAddress && WiFi.status() == WL_CONNECTED) discoverCast();
      for (int i = 0; i < 15 && WiFi.status() == WL_CONNECTED; ++i) delay(500);
    } else {
      if (mdnsAddress) {
        MDNS.end();
        mdnsAddress = IPAddress();
      }
      delay(500);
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
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(ssid.c_str(), password.c_str());
  bool online = false;
  bool preferUpnp = false;
  uint32_t lastWifi = millis(), lastFrame = 0;
  for (;;) {
    Command command;
    const bool ready = xQueueReceive(commands, &command, pdMS_TO_TICKS(40)) == pdPASS;
    if (WiFi.status() != WL_CONNECTED) {
      status = Connection::Wifi;
      if (ready) result = CommandResult::Offline;
      if (online) {
        for (auto& entry : targets) entry.second->cast.close();
        targets.clear();
        publish();
      }
      Service* stale;
      while (xQueueReceive(sightings, &stale, 0) == pdPASS) delete stale;
      online = false;
      if (millis() - lastWifi > 15000) { WiFi.reconnect(); lastWifi = millis(); }
      continue;
    }
    if (!online) {
      online = true;
      configTime(0, 0, "time.cloudflare.com", "pool.ntp.org");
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
  if (!configure(preferences.getString("config"), false)) return;
  status = Connection::Wifi;
  frames = xQueueCreate(1, sizeof(Frame*));
  commands = xQueueCreate(1, sizeof(Command));
  sightings = xQueueCreate(20, sizeof(Service*));
  TaskHandle_t discovery = nullptr;
  if (frames && commands && sightings &&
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

extern void sendDisplayStatus();
extern void sendDisplayState();
#ifdef MEDIADECK_DIAGNOSTICS
extern void sendDisplayFrame();
extern void simulateDisplayTap(int x, int y);
extern void simulateDisplaySwipe(int startX, int endX);
extern void simulateDisplayHold(int offset);
extern void simulateDisplayDemo(int count);
extern void simulateDisplayDrag(int startY, int endY);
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
      } else if (serialLine.startsWith("SWIPE ")) {
        int start, end;
        if (sscanf(serialLine.c_str(), "SWIPE %d %d", &start, &end) == 2) simulateDisplaySwipe(start, end);
      } else if (serialLine.startsWith("DEMO ")) {
        simulateDisplayDemo(serialLine.substring(5).toInt());
      } else if (serialLine.startsWith("HOLD ")) {
        int offset;
        if (sscanf(serialLine.c_str(), "HOLD %d", &offset) == 1) simulateDisplayHold(offset);
      } else if (serialLine.startsWith("DRAG ")) {
        int start, end;
        if (sscanf(serialLine.c_str(), "DRAG %d %d", &start, &end) == 2) simulateDisplayDrag(start, end);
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
        if (configure(serialLine.substring(7), true)) {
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
