// Toast messages and optimistic control feedback. A tapped control changes the display at once;
// the change is reapplied to newer frames until the receiver or Spotify confirms it, and undone if
// the command fails.
#include "Ui.h"

#include <algorithm>

namespace ui {
namespace {
struct Toast {
  String text;
  uint32_t color = Gold, until = 0;
} toast;

struct Expectation {
  bool active = false, spotify = false, settled = false;
  String id, title;
  Control control = Play;
  int value = 0;
  uint32_t at = 0, until = 0;
  // What the player showed before the tap, to undo a failed command.
  String state;
  unsigned controls = 0;
  int volume = -1, position = -1;
  bool muted = false, saved = false, savedKnown = false;
} expected;

// A volume or mute tap that arrived while the previous command was still running.
struct Deferred {
  bool active = false, spotify = false;
  String id;
  Control control = Volume;
  int value = 0;
} deferred;

// Receiver and Spotify commands can run independently (for example a skip and local volume).
struct TrackChange {
  String id;
  Control control = Play;
} trackChanges[2];

Player* findPlayer(bool fromSpotify, const String& id) {
  if (fromSpotify) return spotify && spotify->player.id == id ? &spotify->player : nullptr;
  if (!model) return nullptr;
  for (Player& player : model->players) if (player.id == id) return &player;
  return nullptr;
}

void apply(Player& player, uint32_t sampled) {
  switch (expected.control) {
    case Play:
      player.state = "playing";
      if (player.controls & Play) player.controls = (player.controls & ~Play) | Pause;
      break;
    case Pause:
      player.state = "paused";
      if (player.controls & Pause) player.controls = (player.controls & ~Pause) | Play;
      break;
    case Volume: player.volume = expected.value; break;
    case Mute: player.muted = expected.value != 0; break;
    case Seek: {
      // Positions are sampled snapshots, so offset the target by the time since the tap.
      const int drift = player.state == "playing" ? int32_t(sampled - expected.at) / 1000 : 0;
      player.position = std::max(0, expected.value + drift);
      player.positionEstimated = false;
      break;
    }
    default: break;
  }
}

void applySaved() {
  if (expected.control == Like && spotify && spotify->trackUri == expected.title) {
    spotify->saved = expected.value != 0;
    spotify->savedKnown = true;
  }
}

void undo() {
  if (expected.control == Like) {
    if (spotify && spotify->trackUri == expected.title) {
      spotify->saved = expected.saved;
      spotify->savedKnown = expected.savedKnown;
    }
    return;
  }
  Player* player = findPlayer(expected.spotify, expected.id);
  if (!player) return;
  player->state = expected.state;
  player->controls = expected.controls;
  player->volume = expected.volume;
  player->muted = expected.muted;
  player->position = expected.position;
}

bool send(bool fromSpotify, const String& id, Control control, int value) {
  if (fromSpotify) {
    return spotifyPending = control == Like ? spotifyToggleTrack(spotify ? spotify->trackUri : "") :
                                             spotifyControl(id, control, value);
  }
  return pending = queueControl(id, control, value);
}

void expect(const Player& player, Control control, int value) {
  const bool fromSpotify = player.kind == "spotify";
  expected = {};
  expected.spotify = fromSpotify;
  expected.id = player.id;
  expected.control = control;
  expected.value = value;
  expected.at = millis();
  expected.until = expected.at + 10000;
  expected.state = player.state;
  expected.controls = player.controls;
  expected.volume = player.volume;
  expected.position = player.position;
  expected.muted = player.muted;
  if (control == Like) {
    // The heart acts on the displayed track; Like only predicts when the saved state is known.
    if (!spotify || !spotify->savedKnown) return;
    expected.title = spotify->trackUri;
    expected.saved = spotify->saved;
    expected.savedKnown = true;
    expected.value = !spotify->saved;
    expected.active = true;
    applySaved();
    return;
  }
  expected.active = control != Seek || player.duration > 0;
  if (Player* target = findPlayer(fromSpotify, player.id)) {
    apply(*target, fromSpotify && spotify ? spotify->sampled : model ? model->sampled : millis());
  }
}
}  // namespace

void showToast(const String& message, uint32_t color, uint32_t duration) {
  toast.text = message;
  toast.color = color;
  toast.until = millis() + duration;
}

bool drawToast(int y) {
  if (toast.text.isEmpty() || int32_t(toast.until - millis()) <= 0) return false;
  canvas.setFont(&fonts::DejaVu12);
  const int width = std::min(300, int(canvas.textWidth(toast.text)) + 28);
  canvas.fillSmoothRoundRect(160 - width / 2, y, width, 25, 8, Button);
  center(toast.text, 160, y + 6, &fonts::DejaVu12, toast.color);
  return true;
}

String spotifyProblemText(const SpotifyProblem& problem) {
  const int32_t wait = problem.retryAt ? int32_t(problem.retryAt - millis()) : 0;
  const String later = wait > 0 ? ". Try in " + timeText((wait + 999) / 1000) : "";
  switch (problem.reason) {
    case SpotifyFailure::Offline: return "Can't reach Spotify" + later;
    case SpotifyFailure::RateLimited: return wait > 0 ? "Spotify is busy" + later : "Spotify is busy. Try again soon";
    case SpotifyFailure::Quota: return "Spotify quota reached" + later;
    case SpotifyFailure::SignIn: return "Link Spotify again";
    case SpotifyFailure::Forbidden: return "Spotify denied the request";
    case SpotifyFailure::PremiumRequired: return "Needs Spotify Premium";
    case SpotifyFailure::NoDevice: return "No active Spotify device";
    case SpotifyFailure::Restricted: return "This device doesn't allow that";
    default: return "Spotify command failed";
  }
}

const char* commandProblemText(CommandResult result) {
  switch (result) {
    case CommandResult::Gone: return "Receiver is no longer available";
    case CommandResult::Unsupported: return "Receiver doesn't support that";
    case CommandResult::Offline: return "Wi-Fi is disconnected";
    default: return "Receiver didn't respond";
  }
}

bool sendControl(const Player& player, Control control, int value) {
  const bool fromSpotify = player.kind == "spotify";
  const bool busy = fromSpotify ? spotifyPending : pending;
  auto& trackChange = trackChanges[fromSpotify];
  if (control == Next || control == Previous) {
    if (busy || !send(fromSpotify, player.id, control, value)) return false;
    trackChange = {player.id, control};
    if (expected.spotify == fromSpotify) expected.active = false;
    return true;
  }
  if (busy) {
    // Coalesce rapid volume taps into one follow-up command instead of dropping them.
    if ((control != Volume && control != Mute) || !trackChange.id.isEmpty() ||
        !expected.active || expected.spotify != fromSpotify || expected.id != player.id) return false;
    deferred = {true, fromSpotify, player.id, control, value};
    expected.control = control;
    expected.value = value;
    if (Player* target = findPlayer(fromSpotify, player.id)) apply(*target, millis());
    return true;
  }
  expect(player, control, value);
  if (send(fromSpotify, player.id, control, value)) return true;
  if (expected.active) undo();
  expected.active = false;
  return false;
}

void controlFinished(bool fromSpotify, bool ok) {
  auto& trackChange = trackChanges[fromSpotify];
  if (!trackChange.id.isEmpty()) {
    trackChange = {};
    return;
  }
  if (!expected.active || expected.spotify != fromSpotify) {
    deferred.active = false;
    return;
  }
  if (!ok) {
    undo();
    expected.active = deferred.active = false;
    return;
  }
  if (deferred.active && deferred.spotify == fromSpotify) {
    deferred.active = false;
    const int value = deferred.value;
    const Control control = deferred.control;
    const String id = deferred.id;
    expected.control = control;
    expected.value = value;
    expected.until = millis() + 10000;
    if (!send(fromSpotify, id, control, value)) {
      undo();
      expected.active = false;
    }
    return;
  }
  // Spotify can report the old state for a moment after a command, so hold the change briefly.
  expected.settled = true;
  expected.until = millis() + (fromSpotify ? 2500 : 1500);
}

void applyExpected() {
  if (!expected.active) return;
  if (int32_t(expected.until - millis()) <= 0) {
    expected.active = false;
    return;
  }
  if (expected.control == Like) {
    applySaved();
    return;
  }
  if (Player* player = findPlayer(expected.spotify, expected.id)) {
    apply(*player, expected.spotify && spotify ? spotify->sampled : model ? model->sampled : millis());
  }
}

bool expecting(const Player& player) { return expected.active && expected.id == player.id; }

bool trackChangePending(const Player& player, Control control) {
  const auto& change = trackChanges[player.kind == "spotify"];
  return change.control == control && change.id == player.id;
}
}  // namespace ui
