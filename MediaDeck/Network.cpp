#include "CastLan.h"
#include "Discovery.h"
#include "LocalArt.h"
#include "Pulse.h"
#include "Upnp.h"
#include "WifiLink.h"

#include <WiFi.h>
#include <algorithm>
#include <atomic>
#include <map>

namespace {
constexpr size_t MaxDevices = 12;
// Each Cast connection holds a TLS session of about 40 KB in internal RAM.
constexpr size_t MaxCastConnections = 2;

struct Command {
  char player[32];
  Control control;
  int value;
};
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

QueueHandle_t frames = nullptr, commands = nullptr;
std::atomic<Connection> status{Connection::Setup};
std::atomic<CommandResult> result{CommandResult::None};
std::atomic<bool> displaySleeping{false};
std::map<String, std::unique_ptr<Target>> targets;

void registerSightings() {
  while (const auto service = nextService()) {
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
      const uint32_t start =
          media == &target.cast.media && target.cast.positionAt ? target.cast.positionAt : media->updated;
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
  beginWifi();
  bool online = false;
  bool preferUpnp = false;
  uint32_t lastFrame = 0;
  for (;;) {
    pulse(Worker::Network);
    handleWifiRequest();
    Command command;
    const bool ready = xQueueReceive(commands, &command, pdMS_TO_TICKS(40)) == pdPASS;
    if (WiFi.status() != WL_CONNECTED) {
      status = hasSavedWifi() ? Connection::Wifi : Connection::Setup;
      if (ready) result = CommandResult::Offline;
      if (online) {
        for (auto& entry : targets) entry.second->cast.close();
        targets.clear();
        publish();
        wifiLost();
      }
      while (nextService()) {}  // Forget what answered on the lost connection.
      online = false;
      reconnectWifi();
      continue;
    }
    if (!online) {
      online = true;
      wifiConnected();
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
    if (millis() - lastFrame >= 580) {
      publish();
      lastFrame = millis();
    }
  }
}
}  // namespace

void startNetwork() {
  const bool wifiReady = startWifi();
  status = hasSavedWifi() ? Connection::Wifi : Connection::Setup;
  frames = xQueueCreate(1, sizeof(Frame*));
  commands = xQueueCreate(1, sizeof(Command));
  if (wifiReady && frames && commands && startDiscovery() &&
      xTaskCreate(networkTask, "media-net", 16500, nullptr, 1, nullptr) == pdPASS)
    return;
  stopDiscovery();
  if (commands) vQueueDelete(commands);
  if (frames) vQueueDelete(frames);
  frames = commands = nullptr;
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
