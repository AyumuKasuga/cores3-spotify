#include "Ui.h"
#include "Pictures.h"

#include <algorithm>
#include <cmath>

namespace ui {
namespace {
const char* stateLabel(const Player& p) {
  if (p.state == "paused") return "Paused";
  if (p.state == "playing") return "Playing";
  if (p.state == "live") return "Live";
  if (p.state == "buffering") return "Buffering";
  if (p.state == "open") return "App open";
  if (p.state == "offline") return "Offline";
  return "Ready";
}

String track(const Player& p) {
  if (!p.title.isEmpty()) return p.title;
  if (p.active()) return !p.source.isEmpty() ? p.source : "Now playing";
  return "Ready to play";
}

void controlHit(const Player& p, int x, int y, int w, int h, Control action, int value = 0, Look look = {}) {
  if ((p.controls & action) && controlOnline(p)) hits.push_back({x, y, w, h, &p, action, value, Local::None, look});
}

// Artwork that arrives while the screen is already showing fades in instead of popping up.
constexpr uint32_t FadeMs = 280;
bool artworkMissing = false;
uint32_t fadeStarted = 0;
const Picture* previewed = nullptr;  // Already seen during a swipe, so it doesn't fade in.

void drawPlain() {
  if (const Picture* plain = plainBackdrop()) plain->draw(0, 0, 0);
  else clear(Base);
}

void drawBackdrop(const Player& player, bool preview) {
  const auto image = pictureFor(player.art, PictureKind::Backdrop);
  int alpha = 255;
  if (preview) {
    previewed = image.get();
  } else {
    if (image && artworkMissing && image.get() != previewed) fadeStarted = millis() | 1;
    artworkMissing = !image;
    if (!image) fadeStarted = 0;
    if (fadeStarted) {
      const float left = 1 - float(millis() - fadeStarted) / FadeMs;
      if (left <= 0) fadeStarted = 0;
      else alpha = lroundf(255 * (1 - left * left));
    }
  }
  if (!image || alpha < 255) drawPlain();
  if (image) image->draw(0, 0, 0, alpha);
}

// One dot per receiver below its name, like the pages of a home screen.
void pageDots(int x, int y) {
  const size_t shown = std::min<size_t>(devices.size(), 12);
  for (size_t i = 0; i < shown; ++i) circle(x + 2.5f + i * 9, y, 2.5f, White, i == std::min(selected, shown - 1) ? 255 : 88);
}

// A control without a background of its own. The highlight under a finger shows its size.
void bareButton(const Player& p, int x, int y, Icon shape, Control action, bool showDisabled) {
  const bool supported = p.controls & action;
  if (!supported && !showDisabled) return;
  if (trackChangePending(p, action)) {
    for (int dot = -8; dot <= 8; dot += 8) circle(x + dot, y, 2.2f, White);
    return;
  }
  const bool usable = supported && controlOnline(p);
  icon(shape, x, y, White, usable ? 255 : 88);
  if (usable) controlHit(p, x - 30, y - 28, 60, 58, action, 0, round(x, y, 23));
}
}  // namespace

bool artworkFading() { return fadeStarted != 0; }

bool connected() {
  return connectionStatus() == Connection::Synced && model && millis() - model->sampled < 8000;
}

bool controlOnline(const Player& p) {
  if (p.kind == "spotify") {
    return connectionStatus() == Connection::Synced && spotify && spotify->status == SpotifyStatus::Ready &&
           millis() - spotify->sampled < 14000;
  }
  return connected();
}

void transport(const Player& p, bool showDisabled) {
  constexpr int y = 207;
  const bool separatePause = (p.controls & Play) && (p.controls & Pause);
  if (separatePause) bareButton(p, 98, y, Icon::Pause, Pause, false);
  else bareButton(p, 98, y, Icon::Previous, Previous, showDisabled);
  bareButton(p, 222, y, Icon::Next, Next, showDisabled);

  const bool fromSpotify = p.kind == "spotify";
  if (p.controls & Like) {
    const bool liked = fromSpotify && spotify->savedKnown && spotify->saved;
    icon(liked ? Icon::HeartFilled : Icon::Heart, 284, y, liked ? Green : White, controlOnline(p) ? 255 : 88);
    controlHit(p, 254, y - 28, 66, 60, Like, 0, round(284, y, 23));
  }

  const bool pausing = (p.controls & Pause) && !separatePause;
  const Control action = pausing ? Pause : Play;
  const bool usable = (p.controls & action) && controlOnline(p);
  if (!(p.controls & action)) return;
  // A pending command dims the button unless its result is already shown.
  const bool busy = (fromSpotify ? spotifyPending : pending) && !expecting(p);
  circle(160, y, 28, usable ? busy ? Muted : White : Button);
  icon(pausing ? Icon::Pause : Icon::Play, 160, y, usable ? Base : Dim);
  controlHit(p, 128, y - 31, 64, 64, action, 0, round(160, y, 28));
}

// Mute, less, the level, and more, spread over the width.
void volumeButtons(const Player& p, int x, int y, int width, int height, uint32_t color) {
  const int middleY = y + height / 2, side = std::min(54, width / 4);
  shape(x, y, width, height, height / 2, color);
  int left = x;
  const auto put = [&](Icon shape, int from, Control action, int value) {
    icon(shape, from + side / 2, middleY, White, controlOnline(p) ? 255 : 88);
    controlHit(p, from, y - 4, side, height + 8, action, value, round(from + side / 2, middleY, height / 2 - 2));
  };
  if (p.controls & Mute) {
    put(p.muted ? Icon::SpeakerOff : Icon::Speaker, left, Mute, !p.muted);
    left += side;
  }
  if (!(p.controls & Volume)) return;
  const int more = x + width - side;
  put(Icon::Minus, left, Volume, std::max(0, p.volume - 5));
  put(Icon::Plus, more, Volume, std::min(100, p.volume + 5));
  if (p.volume < 0) return;
  const int centerX = (left + side + more) / 2, bar = std::min(64, more - left - side - 4);
  center(String(p.volume) + "%", centerX, middle(Body, middleY - 4), Body, p.muted ? Dim : White);
  progressBar(centerX - bar / 2, middleY + 10.5f, bar, p.volume / 100.0f, 3, p.muted ? Dim : White);
}

void timeline(const Player& p) {
  constexpr int y = ProgressMiddle;
  const int baseline = middle(Caption, y);
  const uint32_t sampled = p.kind == "spotify" ? spotify->sampled : model->sampled;
  const float added = p.state == "playing" && controlOnline(p) ? (millis() - sampled) / 1000.0f : 0;
  const String about = p.positionEstimated ? "~" : "";
  if (p.duration <= 0) {
    if (p.position >= 0) text(about + timeText(p.position + int(added)), 14, baseline, 90, Caption, Muted);
    return;
  }
  if (p.position < 0) {
    progressBar(ProgressLeft, y, ProgressWidth, 0, 4, White);
    text("--:--", 14, baseline, 48, Caption, Muted);
    right(timeText(p.duration), 306, baseline, Caption, Muted);
    return;
  }
  const bool scrubbing = scrubPosition >= 0 && (p.controls & Seek);
  const float exact = scrubbing ? scrubPosition : std::clamp(p.position + added, 0.0f, float(p.duration));
  const int position = exact;
  const float fraction = exact / p.duration;
  const uint32_t color = p.positionEstimated && !scrubbing ? Muted : White;
  progressBar(ProgressLeft, y, ProgressWidth, fraction, scrubbing ? 6 : 4, color);
  // The handle marks a bar that can be dragged.
  if ((p.controls & Seek) && controlOnline(p)) {
    circle(ProgressLeft + ProgressWidth * fraction, y, scrubbing ? 9 : 5, color);
    controlHit(p, ProgressLeft - 14, y - 15, ProgressWidth + 28, 27, Seek);
  }
  text((scrubbing ? "" : about) + timeText(position), 14, baseline, 48, Caption, scrubbing ? White : Muted);
  right("-" + timeText(p.duration - position), 306, baseline, Caption, Muted);
}

bool spotifySource(const Player& p) {
  return p.source.equalsIgnoreCase("Spotify Connect") || p.source.equalsIgnoreCase("Spotify");
}

bool friendlyName(const String& name, const String& id) {
  if (name.isEmpty() || name.equalsIgnoreCase(id)) return false;
  if (name.length() < 32) return true;
  return std::any_of(name.begin(), name.end(), [](unsigned char ch) { return !isxdigit(ch); });
}

String spotifyDeviceName(const Player& player) {
  if (friendlyName(player.name, player.id)) return player.name;
  for (const auto& device : spotify->devices) {
    if (device.id == player.id && friendlyName(device.name, device.id)) return device.name;
  }
  return "";
}

bool sameSpotifyTrack(const Player& local, const Player& remote) {
  if (local.title.isEmpty() || !local.title.equalsIgnoreCase(remote.title)) return false;
  if (local.duration > 0 && remote.duration > 0 && abs(local.duration - remote.duration) > 2) return false;
  return true;
}

const Player* spotifyRenderer() {
  if (!spotify || !controlOnline(spotify->player)) return nullptr;
  const Player& remote = spotify->player;
  const String name = spotifyDeviceName(remote);
  const Player* match = nullptr;
  for (const Player* local : devices) {
    const bool matchingArtist = !local->detail.isEmpty() && local->detail.equalsIgnoreCase(remote.detail);
    const bool matchingArtwork = !local->artKey.isEmpty() && local->artKey == remote.artKey;
    const bool samePlayback = spotifySource(*local) && local->active() &&
                              sameSpotifyTrack(*local, remote) && (matchingArtist || matchingArtwork);
    if (name.isEmpty() ? !samePlayback : !name.equalsIgnoreCase(local->name)) continue;
    if (match) return nullptr;
    match = local;
  }
  return match;
}

void full(const Player& p, const Player& playback, bool preview) {
  drawBackdrop(p, preview);

  const bool idle = p.state == "idle" && playback.title.isEmpty();
  const String title = idle ? "Nothing playing" : playback.title.isEmpty() && spotifySource(p) ? "Now playing" : track(playback);
  String source = p.source == title || spotifySource(p) ? "" : p.source;
  if (p.state == "buffering" || p.state == "live") {
    if (!source.isEmpty()) source += " · ";
    source += stateLabel(p);
  }
  if (!source.isEmpty()) statusPill(source, White);
  const String detail = idle ? "Play something on this speaker" : playback.detail;
  titleLines(title, detail.isEmpty() ? 146 : 126, 292);
  text(detail, 14, 148, 292, Body, Muted);
  transport(playback, spotifySource(p));
  timeline(playback);
}

void empty() {
  drawPlain();
  switch (connectionStatus()) {
    case Connection::Setup:
      notice(Icon::Wifi, "Set up Wi-Fi", "Connect to find your speakers");
      button(80, 184, 160, 40, "Choose network", White, Base, Local::SettingsPage, int(SettingsScreen::WifiScan), 8);
      break;
    case Connection::Wifi: notice(Icon::Wifi, "Joining Wi-Fi", "Trying your saved networks"); break;
    case Connection::Error: notice(Icon::Wifi, "Network unavailable", "Restart the display"); break;
    case Connection::Synced: notice(Icon::SpeakerBox, "No speakers found", "Turn on a Cast or DLNA speaker"); break;
  }
}

// Wi-Fi and the receiver's name on the left; Spotify, volume, and settings on the right. Open volume
// controls take the place of the name, so they never cover the track.
void topBar(const Player* local, const Player* volumePlayer, bool volumeOpen) {
  constexpr int y = HeaderMiddle;
  icon(Icon::Gear, 298, y, White);
  localHit(279, 0, 41, HeaderBottom, Local::OpenSettings, 0, round(298, y, 18));
  int right = 279;
  if (volumePlayer) {
    if (volumeOpen) circle(260, y, 18, White);
    icon(volumePlayer->muted ? Icon::SpeakerOff : Icon::Speaker, 260, y, volumeOpen ? Base : White);
    localHit(241, 0, 38, HeaderBottom, Local::VolumeToggle, 0, round(260, y, 18));
    right = 241;
  }
  if (volumeOpen) {
    volumeButtons(*volumePlayer, 6, 2, 230, 40, Button);
    return;
  }
  icon(Icon::Spotify, right - 19, y, SpotifyGreen);
  localHit(right - 38, 0, 38, HeaderBottom, Local::Spotify, 0, round(right - 19, y, 18));
  right -= 42;

  const bool several = devices.size() > 1;
  signalBars(14, several ? 25 : 29, wifiRssi());
  if (!local) return;
  text(local->name, 37, middle(Body, several ? 18 : y), right - 37, Body, White);
  if (several) {
    pageDots(37, 34);
    localHit(0, 0, right, HeaderBottom, Local::NextDevice, 0, {4, 3, right - 6, 38, 12});
  }
}

void searchShortcut() {
  icon(Icon::Search, 36, 207, White);
  localHit(0, 179, 66, 61, Local::SearchOpen, 0, round(36, 207, 23));
}
}  // namespace ui
