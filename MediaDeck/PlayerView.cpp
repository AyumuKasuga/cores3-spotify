#include "Ui.h"

#include <algorithm>
#include <cmath>

namespace ui {
namespace {
std::shared_ptr<const Artwork> paintedArt;
bool artDecoded = false;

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
  if (p.active()) return !p.source.isEmpty() ? p.source : "Media session";
  return "Volume controls";
}

void controlHit(const Player& p, int x, int y, int w, int h, Control action, int value = 0) {
  if ((p.controls & action) && controlOnline(p)) hits.push_back({x, y, w, h, &p, action, value, Local::None});
}

bool drawBackdrop(const Player& player) {
  if (!player.art || !backdropReady) return false;
  if (paintedArt != player.art) {
    paintedArt = player.art;
    const auto& image = *paintedArt;
    const float scale = std::max(float(W) / image.width, float(H) / image.height);
    const int cropX = std::max(0L, lroundf((image.width * scale - W) * .5f));
    const int cropY = std::max(0L, lroundf((image.height * scale - H) * .39f));
    backdrop.fillScreen(Base);
    artDecoded = image.png ?
        backdrop.drawPng(image.bytes, image.size, 0, 0, W, H, cropX, cropY, scale, scale) :
        backdrop.drawJpg(image.bytes, image.size, 0, 0, W, H, cropX, cropY, scale, scale);
    if (artDecoded) {
      static constexpr int rows[] = {0, 32, 54, 74, 96, 147, 176, 239};
      static constexpr float brightness[] = {.27f, .55f, .88f, .55f, .37f, .26f, .14f, .10f};
      RGBColor pixels[W];
      int segment = 0;
      for (int y = 0; y < H; ++y) {
        if (segment < 6 && y > rows[segment + 1]) ++segment;
        const float fraction = float(y - rows[segment]) / (rows[segment + 1] - rows[segment]);
        const float strength = brightness[segment] + (brightness[segment + 1] - brightness[segment]) * fraction;
        backdrop.readRectRGB(0, y, W, 1, pixels);
        for (int x = 0; x < W; ++x) {
          tint(pixels[x], lroundf(255 * (1 - strength * (.79f + .21f * x / (W - 1)))));
        }
        backdrop.pushImage(0, y, W, 1, pixels);
      }
    }
  }
  if (artDecoded) backdrop.pushSprite(&canvas, 0, 0);
  return artDecoded;
}

// Draws the receiver switcher ending at the right edge and returns its left edge.
int switcher(int right) {
  if (devices.size() < 2) return right;
  constexpr int width = 66;
  const int x = right - width;
  canvas.fillSmoothRoundRect(x, 9, width, 29, 11, Button);
  center(String(selected + 1) + "/" + String(devices.size()), x + width / 2, 16, label(), White);
  stroke(x + 13, 19, x + 9, 23, Ice);
  stroke(x + 9, 23, x + 13, 27, Ice);
  stroke(x + width - 13, 19, x + width - 9, 23, Ice);
  stroke(x + width - 9, 23, x + width - 13, 27, Ice);
  localHit(x - 1, 0, width / 2 + 1, 39, Local::PreviousDevice);
  localHit(x + width / 2, 0, width / 2 + 1, 39, Local::NextDevice);
  return x;
}

void spotifyLogo(int x, int y) {
  canvas.fillSmoothCircle(x, y, 13, SpotifyGreen);
  arc(x, y + 7.5f, 13, 52, 128, 2.7f, Base);
  arc(x, y + 9.5f, 10, 54, 126, 2.3f, Base);
  arc(x, y + 11.5f, 7.5f, 57, 123, 1.9f, Base);
}

// Phone-style signal bars. No filled bar means the display is offline.
void wifiBars(int x, int bottom) { signalBars(x, bottom, wifiRssi()); }

// Icon-only volume button. The level appears in the popover it opens.
void volumeButton(const Player& p, int x, bool open) {
  canvas.fillSmoothRoundRect(x, 9, 34, 29, 10, open ? Ice : Button);
  icon(p.muted ? Icon::Silent : Icon::Sound, x + 17, 23, open ? Base : White);
  localHit(x - 2, 0, 38, 39, Local::VolumeToggle);
}
}  // namespace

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

void roundButton(const Player& p, int x, int y, int r, Icon shape, Control action,
                 int value, bool primary, bool showDisabled) {
  const bool supported = p.controls & action;
  if (!supported && !showDisabled) return;
  const bool enabled = supported && controlOnline(p);
  const bool fromSpotify = p.kind == "spotify";
  const bool busy = fromSpotify ? spotifyPending : pending;
  const bool liked = fromSpotify && action == Like && spotify->savedKnown && spotify->saved;
  if (action == Previous || action == Next) {
    if (trackChangePending(p, action)) {
      canvas.fillSmoothCircle(x, y, r, Ice);
      for (int dx = -6; dx <= 6; dx += 6) canvas.fillSmoothCircle(x + dx, y, 1.5f, Base);
      return;
    }
    if (busy) {
      canvas.fillSmoothCircle(x, y, r, Panel);
      icon(shape, x, y, Dim);
      return;
    }
  }
  // A pending command dims the primary button unless its result is already shown.
  const uint32_t color = primary ? (busy && !expecting(p) ? Muted : fromSpotify ? Green : Ice) : liked ? Green : Button;
  canvas.fillSmoothCircle(x, y, r, enabled ? color : Panel);
  icon(shape, x, y, enabled ? (primary || liked ? Base : White) : Dim, primary);
  const int hitRadius = std::max(r, 18);
  controlHit(p, x - hitRadius, y - hitRadius, hitRadius * 2 + 1, hitRadius * 2 + 1, action, value);
}

void playButton(const Player& p, int x, int y, int radius) {
  const bool pausing = (p.controls & Pause) && !(p.controls & Play);
  roundButton(p, x, y, radius, pausing ? Icon::Pause : Icon::Play, pausing ? Pause : Play, 0, true);
}

void volumeButtons(const Player& p, int top, bool translucent) {
  constexpr int left = 120, width = 188, height = 44, buttonWidth = 48;
  const int y = top + height / 2;
  if (translucent) glass(left, top, width, height, 12);
  else canvas.fillSmoothRoundRect(left, top, width, height, 12, Panel);
  if (p.controls & Mute) {
    icon(p.muted ? Icon::Silent : Icon::Sound, left + buttonWidth / 2, y, White);
    controlHit(p, left, top, buttonWidth, height, Mute, !p.muted);
  }
  if (p.controls & Volume) {
    const int minus = left + ((p.controls & Mute) ? buttonWidth : 0);
    const int plus = left + width - buttonWidth;
    stroke(minus + 16, y, minus + 32, y, White, 1.4f);
    stroke(plus + 16, y, plus + 32, y, White, 1.4f);
    stroke(plus + 24, y - 8, plus + 24, y + 8, White, 1.4f);
    controlHit(p, minus, top, buttonWidth, height, Volume, std::max(0, p.volume - 5));
    controlHit(p, plus, top, buttonWidth, height, Volume, std::min(100, p.volume + 5));
    if (p.volume >= 0) center(String(p.volume) + "%", (minus + buttonWidth + plus) / 2, y - 9, label(), White);
  }
}

void timeline(const Player& p) {
  constexpr int y = 166;
  const uint32_t sampled = p.kind == "spotify" ? spotify->sampled : model->sampled;
  const int added = (p.state == "playing" && controlOnline(p)) ? (millis() - sampled) / 1000 : 0;
  if (p.duration <= 0) {
    if (p.position >= 0) text((p.positionEstimated ? "~" : "") + timeText(p.position + added),
                              15, 158, 70, &fonts::DejaVu12, Muted);
    return;
  }
  stroke(ProgressLeft, y, ProgressLeft + ProgressWidth, y, Button, 2);
  if (p.position < 0) {
    text("--:--", 15, 158, 49, &fonts::DejaVu12, Muted);
    right(timeText(p.duration), 307, 158, &fonts::DejaVu12, Muted);
  } else {
    const int position = std::clamp(p.position + added, 0, p.duration);
    const int length = lroundf(ProgressWidth * (float(position) / p.duration));
    const uint32_t color = p.positionEstimated ? Muted : Ice;
    if (length) stroke(ProgressLeft, y, ProgressLeft + length, y, color, 2);
    canvas.fillSmoothCircle(ProgressLeft + length, y, 4, color);
    text((p.positionEstimated ? "~" : "") + timeText(position), 15, 158, 49, &fonts::DejaVu12, color);
    right("-" + timeText(p.duration - position), 307, 158, &fonts::DejaVu12, White);
    controlHit(p, ProgressLeft - 7, y - 11, ProgressWidth + 15, 19, Seek);
  }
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

void full(const Player& p, const Player& playback, const Player* volumePanel) {
  const bool art = drawBackdrop(p);

  const String title = spotifySource(p) && playback.title.isEmpty() ? "Now playing" : track(playback);
  String source = p.source == title || spotifySource(p) ? "" : p.source;
  if (p.state == "buffering" || p.state == "live") {
    if (!source.isEmpty()) source += " / ";
    source += stateLabel(p);
  }
  if (!source.isEmpty()) {
    const int width = volumePanel ? 96 : 279;
    canvas.setFont(&fonts::DejaVu12);
    if (art) glass(11, 39, std::min(width, int(canvas.textWidth(source))) + 14, 26, 8);
    text(source, 18, 44, width, &fonts::DejaVu12, White);
  }
  const int detailY = titleLines(title);
  if (!playback.detail.isEmpty()) text(playback.detail, 17, detailY, 288, label(), Muted);
  if (p.state == "idle") text("Waiting for playback", 17, 130, 285, label(), Muted);

  if ((playback.controls & Play) && (playback.controls & Pause)) {
    roundButton(playback, 98, 207, 22, Icon::Pause, Pause);
  } else {
    roundButton(playback, 98, 207, 22, Icon::Back, Previous, 0, false, spotifySource(p));
  }
  playButton(playback, 160, 207, 29);
  roundButton(playback, 222, 207, 22, Icon::Forward, Next, 0, false, spotifySource(p));
  roundButton(playback, 284, 207, 22, Icon::Heart, Like);
  timeline(playback);
  if (volumePanel) {
    // An opaque popover with an outline, drawn last so it sits above the title.
    canvas.fillSmoothRoundRect(119, 41, 190, 46, 13, Button);
    volumeButtons(*volumePanel, 42, false);
  }
}

void empty() {
  const char* title = "No devices found";
  const char* detail = "Turn on a Cast or DLNA device.";
  switch (connectionStatus()) {
    case Connection::Setup:
      // The whole screen opens Wi-Fi setup.
      title = "Set up Wi-Fi"; detail = "Tap to choose a network.";
      localHit(0, 45, W, 135, Local::SettingsPage, int(SettingsScreen::WifiScan));
      break;
    case Connection::Wifi:
      title = "Joining Wi-Fi"; detail = "Trying saved networks."; break;
    case Connection::Error:
      title = "Network unavailable"; detail = "Restart the display."; break;
    case Connection::Synced: break;
  }
  canvas.fillSmoothCircle(160, 82, 22, Panel);
  icon(Icon::Note, 160, 82, Ice);
  center(title, 160, 117, headline(), White);
  center(detail, 160, 151, label(), Muted);
}

// Wi-Fi and receiver name on the left; switcher, Spotify, volume and settings on the right.
void topBar(const Player* local, const Player* volumePlayer, bool volumeOpen) {
  wifiBars(14, 30);
  int right = TopBarRight;
  if (volumePlayer) {
    volumeButton(*volumePlayer, right - 34, volumeOpen);
    right -= 38;
  }
  spotifyLogo(right - 14, 23);
  localHit(right - 31, 0, 33, 39, Local::Spotify);
  right = switcher(right - 32);
  if (local) text(local->name, 35, 15, right - 37, label(), Ice);
}

void settingsShortcut() {
  constexpr int x = 290, y = 23;
  canvas.fillSmoothRoundRect(272, 9, 36, 29, 10, Button);
  for (int tooth = 0; tooth < 8; ++tooth) {
    const float angle = tooth * PI / 4;
    const float dx = cosf(angle), dy = sinf(angle);
    stroke(x + lroundf(dx * 7), y + lroundf(dy * 7),
           x + lroundf(dx * 10), y + lroundf(dy * 10), Ice, 1.5f);
  }
  canvas.fillSmoothCircle(x, y, 8, Ice);
  canvas.fillSmoothCircle(x, y, 4, Button);
  localHit(270, 0, 50, 39, Local::OpenSettings);
}

void searchShortcut() {
  canvas.fillSmoothCircle(36, 207, 22, Button);
  searchGlyph(36, 207, Ice);
  localHit(11, 182, 50, 50, Local::SearchOpen);
}
}  // namespace ui
