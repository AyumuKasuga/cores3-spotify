#pragma once

#include <Arduino.h>
#include <memory>
#include <vector>

#include "WifiList.h"

struct Artwork {
  uint8_t* bytes = nullptr;
  size_t size = 0;
  unsigned width = 0, height = 0;
  bool png = false;
  Artwork() = default;
  Artwork(const Artwork&) = delete;
  Artwork& operator=(const Artwork&) = delete;
  ~Artwork() { free(bytes); }
};

enum class PlayerKind { None, Upnp, Cast, Spotify };
enum class PlayerState { Idle, Playing, Paused, Buffering, Live };

struct Player {
  String id, name, title, source, detail, artKey;
  PlayerKind kind = PlayerKind::None;
  PlayerState state = PlayerState::Idle;
  int duration = -1, position = -1, volume = -1;
  bool muted = false, positionEstimated = false;
  unsigned controls = 0, protocols = 0;
  std::shared_ptr<const Artwork> art;

  bool active() const { return state != PlayerState::Idle; }
};

enum Control : unsigned { Play = 1, Pause = 2, Previous = 4, Next = 8, Seek = 16, Volume = 32, Mute = 64, Like = 256 };

struct Frame {
  std::vector<Player> players;
  uint32_t sampled = 0;
};

enum class Connection { Setup, Wifi, Error, Synced };
// How the network task finished the last local receiver command.
enum class CommandResult { None, Done, NoResponse, Gone, Unsupported, Offline };

void startDeck();
void updateDeck();
void startNetwork();
void pollSerial();
Connection connectionStatus();
std::unique_ptr<Frame> nextFrame();
bool queueControl(const String& player, Control control, int value = 0);
CommandResult commandResult();
void networkDisplaySleep(bool sleep);
int wifiRssi();

enum class WifiJoin { Idle, Joining, Joined, WrongPassword, NotFound, Failed };
struct WifiState {
  String ssid, ip;                 // The connected network, if any.
  std::vector<String> saved;       // Saved networks, most recent first.
  std::vector<WifiSighting> scan;  // Last scan, strongest first, one entry per SSID.
  bool scanning = false;
  WifiJoin join = WifiJoin::Idle;
};
WifiState wifiState();
bool wifiScan();
bool wifiJoin(const String& ssid, const String& password);
bool wifiForget(const String& ssid);
