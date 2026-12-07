#include "Deck.h"
#include "DeckFonts.h"
#include "LocalArt.h"
#include "PlaybackStandby.h"
#include "Spotify.h"

#include <M5Unified.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <algorithm>
#include <cmath>

namespace {
constexpr int W = 320, H = 240;
constexpr int ProgressLeft = 67, ProgressWidth = 186;
constexpr int MinimumBrightness = 5, DefaultBrightness = 57, MaximumBrightness = 100;
constexpr int BrightnessLeft = 36, BrightnessRight = 284, BrightnessY = 130;
constexpr int BrightnessHitTop = 100, BrightnessHitBottom = 156;
constexpr uint32_t Base = 0x101320, Panel = 0x1C2134, Button = 0x2B344C;
constexpr uint32_t White = 0xF5F5FF, Muted = 0xB0BBD1, Dim = 0x717E97;
constexpr uint32_t Ice = 0xB6C7FF, Gold = 0xFFD194, Green = 0x44DC84;

enum class Icon { Play, Pause, Back, Forward, Sound, Silent, Heart, Note };
enum class Local {
  None, PreviousDevice, NextDevice, Spotify, LocalDevices, SpotifyTab,
  SpotifyItem, SpotifyPage, SpotifyLink, SpotifyDevice,
  OpenSettings, CloseSettings, BrightnessSlider, BrightnessPreset
};
struct Hit {
  int x, y, w, h;
  const Player* player;
  Control control;
  int value;
  Local local;
};

M5Canvas canvas(&M5.Display);
M5Canvas backdrop(&M5.Display);
std::shared_ptr<const Artwork> paintedArt;
bool backdropReady = false, artDecoded = false;
lgfx::PointerWrapper titleData(DeckTitle, sizeof(DeckTitle)), labelData(DeckLabel, sizeof(DeckLabel));
lgfx::PointerWrapper compactTitleData(DeckCompactTitle, sizeof(DeckCompactTitle));
lgfx::VLWfont titleFont, compactTitleFont, labelFont;
bool smooth = false;
std::unique_ptr<Frame> model;
std::unique_ptr<SpotifyFrame> spotify;
bool showingSpotify = false, spotifyPending = false, spotifyStarting = false;
String openSpotifyLink;
Preferences displayPreferences;
bool showingSettings = false, adjustingBrightness = false, brightnessSaveFailed = false;
PlaybackStandby standby;
bool displayAsleep = false, wakingTouch = false;
SpotifyOutputs lastOutputs = SpotifyOutputs::Unknown;
int brightness = DefaultBrightness, savedBrightness = DefaultBrightness;
SpotifyPage spotifyTab = SpotifyPage::NowPlaying;
uint32_t spotifyFeedbackUntil = 0;
SpotifyResult spotifyFeedback = SpotifyResult::None;
std::vector<Hit> hits;
String focus;
std::vector<const Player*> devices;
size_t selected = 0;
bool pending = false;
uint32_t drawn = 0, feedbackUntil = 0;
Connection lastConnection = Connection::Setup;

bool connected() {
  return connectionStatus() == Connection::Synced && model && millis() - model->sampled < 8000;
}

const lgfx::IFont* label() { return smooth ? static_cast<const lgfx::IFont*>(&labelFont) : &fonts::DejaVu12; }
const lgfx::IFont* headline() { return smooth ? static_cast<const lgfx::IFont*>(&titleFont) : &fonts::DejaVu24; }

void clipLast(String& text) {
  unsigned last = text.length();
  if (!last) return;
  do { --last; } while (last && (uint8_t(text[last]) & 0xC0) == 0x80);
  text.remove(last);
}

void text(String value, int x, int y, int width, const lgfx::IFont* font, uint32_t color) {
  canvas.setFont(font);
  canvas.setTextColor(color);
  if (canvas.textWidth(value) > width) {
    while (value.length() && canvas.textWidth(value + "...") > width) clipLast(value);
    value += "...";
  }
  canvas.drawString(value, x, y);
}

String firstLine(const String& title, int width) {
  String line = title;
  while (line.length() && canvas.textWidth(line) > width) clipLast(line);
  if (line.length() < title.length() && title[line.length()] != ' ') {
    const int space = line.lastIndexOf(' ');
    if (space > 0) line.remove(space);
  }
  return line;
}

int titleLines(const String& title) {
  constexpr int width = 289;
  const lgfx::IFont* font = headline();
  canvas.setFont(font);
  if (canvas.textWidth(title) <= width) {
    text(title, 15, 92, width, font, White);
    return 125;
  }

  String first = firstLine(title, width);
  String rest = title.substring(first.length());
  rest.trim();
  if (smooth && canvas.textWidth(rest) > width) {
    font = &compactTitleFont;
    canvas.setFont(font);
    first = firstLine(title, width);
    rest = title.substring(first.length());
    rest.trim();
  }
  text(first, 15, 75, width, font, White);
  text(rest, 15, 105, width, font, White);
  return 135;
}

void center(const String& value, int x, int y, const lgfx::IFont* font, uint32_t color) {
  canvas.setFont(font);
  text(value, x - canvas.textWidth(value) / 2, y, 300, font, color);
}

void right(const String& value, int x, int y, const lgfx::IFont* font, uint32_t color) {
  canvas.setFont(font);
  text(value, x - canvas.textWidth(value), y, 300, font, color);
}

void stroke(int x1, int y1, int x2, int y2, uint32_t color, float r = 0.9f) {
  canvas.drawWideLine(x1, y1, x2, y2, r, color);
}

void icon(Icon shape, int x, int y, uint32_t color, bool large = false) {
  switch (shape) {
    case Icon::Play:
    case Icon::Forward:
    case Icon::Back: {
      const int direction = shape == Icon::Back ? -1 : 1;
      const int height = large ? 11 : 7;
      const int back = large ? 7 : 5;
      const int front = large ? 11 : 7;
      for (int row = -height; row <= height; ++row) {
        stroke(x - direction * back, y + row, x + direction * (front - abs(row) * (back + front) / height),
               y + row, color, 0.55f);
      }
      if (shape != Icon::Play) stroke(x + direction * 9, y - 6, x + direction * 9, y + 6, color);
      break;
    }
    case Icon::Pause:
      if (large) {
        stroke(x - 5, y - 8, x - 5, y + 8, color, 2.4f);
        stroke(x + 5, y - 8, x + 5, y + 8, color, 2.4f);
      } else {
        stroke(x - 3, y - 5, x - 3, y + 5, color, 1.65f);
        stroke(x + 3, y - 5, x + 3, y + 5, color, 1.65f);
      }
      break;
    case Icon::Sound:
    case Icon::Silent:
      canvas.fillTriangle(x - 5, y - 3, x, y - 6, x, y + 6, color);
      canvas.fillTriangle(x - 5, y + 3, x - 5, y - 3, x, y + 6, color);
      canvas.fillRect(x - 8, y - 3, 4, 7, color);
      if (shape == Icon::Silent) {
        stroke(x + 3, y - 3, x + 8, y + 2, color);
        stroke(x + 8, y - 3, x + 3, y + 2, color);
      } else {
        stroke(x + 4, y - 3, x + 5, y, color);
        stroke(x + 5, y, x + 4, y + 3, color);
        stroke(x + 7, y - 5, x + 9, y, color);
        stroke(x + 9, y, x + 7, y + 5, color);
      }
      break;
    case Icon::Heart:
      stroke(x, y + 8, x - 8, y, color);
      stroke(x, y + 8, x + 8, y, color);
      stroke(x - 8, y, x - 8, y - 4, color);
      stroke(x + 8, y, x + 8, y - 4, color);
      stroke(x - 8, y - 4, x - 4, y - 7, color);
      stroke(x + 8, y - 4, x + 4, y - 7, color);
      stroke(x - 4, y - 7, x, y - 3, color);
      stroke(x + 4, y - 7, x, y - 3, color);
      break;
    case Icon::Note:
      canvas.fillSmoothCircle(x - 3, y + 5, 3, color);
      stroke(x, y + 4, x, y - 8, color);
      stroke(x, y - 8, x + 6, y - 5, color);
      break;

  }
}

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

String timeText(int seconds) {
  char buffer[20];
  if (seconds >= 3600) snprintf(buffer, sizeof(buffer), "%d:%02d:%02d", seconds / 3600,
                                seconds / 60 % 60, seconds % 60);
  else snprintf(buffer, sizeof(buffer), "%d:%02d", seconds / 60, seconds % 60);
  return buffer;
}

void localHit(int x, int y, int w, int h, Local local, int value = 0) {
  hits.push_back({x, y, w, h, nullptr, Play, value, local});
}

bool controlOnline(const Player& p) {
  if (p.kind == "spotify") {
    return connectionStatus() == Connection::Synced && spotify && spotify->status == SpotifyStatus::Ready &&
           millis() - spotify->sampled < 14000;
  }
  return connected();
}

void controlHit(const Player& p, int x, int y, int w, int h, Control action, int value = 0) {
  if ((p.controls & action) && controlOnline(p)) hits.push_back({x, y, w, h, &p, action, value, Local::None});
}

void roundButton(const Player& p, int x, int y, int r, Icon shape, Control action,
                 int value = 0, bool primary = false, bool showDisabled = false) {
  const bool supported = p.controls & action;
  if (!supported && !showDisabled) return;
  const bool enabled = supported && controlOnline(p);
  const bool fromSpotify = p.kind == "spotify";
  const bool busy = fromSpotify ? spotifyPending : pending;
  const bool liked = fromSpotify && action == Like && spotify->savedKnown && spotify->saved;
  const uint32_t color = primary ? (busy ? Muted : fromSpotify ? Green : Ice) : liked ? Green : Button;
  canvas.fillSmoothCircle(x, y, r, enabled ? color : Panel);
  icon(shape, x, y, enabled ? (primary || liked ? Base : White) : Dim, primary);
  const int hitRadius = std::max(r, 18);
  controlHit(p, x - hitRadius, y - hitRadius, hitRadius * 2 + 1, hitRadius * 2 + 1, action, value);
}

void playButton(const Player& p, int x, int y, int radius) {
  const bool pausing = (p.controls & Pause) && !(p.controls & Play);
  roundButton(p, x, y, radius, pausing ? Icon::Pause : Icon::Play, pausing ? Pause : Play, 0, true);
}

void tint(RGBColor& pixel, int alpha) {
  const auto mix = [alpha](int art, int tint) { return (art * (255 - alpha) + tint * alpha) / 255; };
  pixel.R8(mix(pixel.R8(), (Base >> 16) & 255));
  pixel.G8(mix(pixel.G8(), (Base >> 8) & 255));
  pixel.B8(mix(pixel.B8(), Base & 255));
}

void glass(int x, int y, int width, int height, int radius) {
  RGBColor pixels[W];
  const float corner = radius - 0.5f;
  for (int row = 0; row < height; ++row) {
    const float dy = std::max(0.0f, corner - std::min(row, height - 1 - row));
    const float edge = corner - sqrtf(std::max(0.0f, corner * corner - dy * dy));
    const int inset = int(edge);
    const int count = width - 2 * inset;
    canvas.readRectRGB(x + inset, y + row, count, 1, pixels);
    for (int col = 0; col < count; ++col) {
      const float coverage = col == 0 || col == count - 1 ? 1 - (edge - inset) : 1;
      tint(pixels[col], lroundf(152 * coverage));
    }
    canvas.pushImage(x + inset, y + row, count, 1, pixels);
  }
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

void switcher() {
  if (devices.size() < 2) return;
  canvas.fillSmoothRoundRect(188, 9, 74, 29, 11, Button);
  center(String(selected + 1) + "/" + String(devices.size()), 225, 16, label(), White);
  stroke(204, 19, 200, 23, Ice);
  stroke(200, 23, 204, 27, Ice);
  stroke(245, 19, 249, 23, Ice);
  stroke(249, 23, 245, 27, Ice);
  localHit(187, 0, 38, 39, Local::PreviousDevice);
  localHit(225, 0, 39, 39, Local::NextDevice);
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

void full(const Player& p, const Player& playback) {
  const bool art = drawBackdrop(p);
  text(p.name, 17, 15, devices.size() > 1 ? 92 : 171, label(), Ice);
  switcher();

  const String title = spotifySource(p) && playback.title.isEmpty() ? "Now playing" : track(playback);
  String source = p.source == title || spotifySource(p) ? "" : p.source;
  if (p.state == "buffering" || p.state == "live") {
    if (!source.isEmpty()) source += " / ";
    source += stateLabel(p);
  }
  const Player& volumePlayer = (p.controls & (Volume | Mute)) ? p : playback;
  const bool volume = volumePlayer.controls & (Volume | Mute);
  if (!source.isEmpty()) {
    const int width = volume ? 96 : 279;
    canvas.setFont(&fonts::DejaVu12);
    if (art) glass(11, 39, std::min(width, int(canvas.textWidth(source))) + 14, 26, 8);
    text(source, 18, 44, width, &fonts::DejaVu12, White);
  }
  if (volume) volumeButtons(volumePlayer, 39, art);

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
}

void empty() {
  const char* title = "No devices found";
  const char* detail = "Turn on a Cast or DLNA device.";
  switch (connectionStatus()) {
    case Connection::Setup:
      title = "Set up Media Deck"; detail = "Provision Wi-Fi over USB."; break;
    case Connection::Wifi:
      title = "Joining Wi-Fi"; detail = "Waiting for the local network."; break;
    case Connection::Error:
      title = "Network unavailable"; detail = "Restart the display."; break;
    case Connection::Synced: break;
  }
  canvas.fillSmoothCircle(160, 82, 22, Panel);
  icon(Icon::Note, 160, 82, Ice);
  center(title, 160, 117, headline(), White);
  center(detail, 160, 151, label(), Muted);
}

void spotifyShortcut() {
  const int x = devices.size() > 1 ? 114 : 192;
  canvas.fillSmoothRoundRect(x, 9, 70, 29, 10, Button);
  center("Spotify", x + 35, 16, &fonts::DejaVu12, Green);
  localHit(x - 2, 0, 73, 39, Local::Spotify);
}

void settingsShortcut() {
  constexpr int x = 288, y = 23;
  canvas.fillSmoothRoundRect(268, 9, 40, 29, 10, Button);
  for (int tooth = 0; tooth < 8; ++tooth) {
    const float angle = tooth * PI / 4;
    const float dx = cosf(angle), dy = sinf(angle);
    stroke(x + lroundf(dx * 7), y + lroundf(dy * 7),
           x + lroundf(dx * 10), y + lroundf(dy * 10), Ice, 1.5f);
  }
  canvas.fillSmoothCircle(x, y, 8, Ice);
  canvas.fillSmoothCircle(x, y, 4, Button);
  localHit(264, 0, 56, 39, Local::OpenSettings);
}

void applyBrightness() {
  M5.Display.setBrightness((brightness * 255 + 50) / 100);
}

bool setBrightness(int value) {
  if (value == brightness) return false;
  brightness = value;
  applyBrightness();
  return true;
}

bool slideBrightness(int x) {
  const int width = BrightnessRight - BrightnessLeft;
  const int offset = std::clamp(x - BrightnessLeft, 0, width);
  return setBrightness(MinimumBrightness +
                       (offset * (MaximumBrightness - MinimumBrightness) + width / 2) / width);
}

void saveBrightness() {
  brightnessSaveFailed = brightness != savedBrightness &&
                         displayPreferences.putUChar("brightness", brightness) != sizeof(uint8_t);
  if (!brightnessSaveFailed) savedBrightness = brightness;
}

bool brightnessHit(int x, int y) {
  return x >= 12 && x < 308 && y >= BrightnessHitTop && y < BrightnessHitBottom;
}

void settingsView() {
  canvas.fillSmoothRoundRect(12, 8, 41, 32, 10, Button);
  stroke(35, 18, 30, 24, Ice, 1.1f);
  stroke(30, 24, 35, 30, Ice, 1.1f);
  localHit(0, 0, 60, 48, Local::CloseSettings);
  text("Settings", 66, 12, 228, headline(), White);

  canvas.fillSmoothRoundRect(12, 59, 296, 147, 15, Panel);
  text("Brightness", 27, 73, 180, label(), White);
  right(String(brightness) + "%", 291, 73, label(), Ice);
  const int thumb = BrightnessLeft + (BrightnessRight - BrightnessLeft) *
                    (brightness - MinimumBrightness) / (MaximumBrightness - MinimumBrightness);
  stroke(BrightnessLeft, BrightnessY, BrightnessRight, BrightnessY, Button, 4);
  if (thumb > BrightnessLeft) stroke(BrightnessLeft, BrightnessY, thumb, BrightnessY, Ice, 4);
  canvas.fillSmoothCircle(thumb, BrightnessY, 10, White);
  localHit(12, BrightnessHitTop, 296, BrightnessHitBottom - BrightnessHitTop, Local::BrightnessSlider);

  constexpr const char* names[] = {"Dim", "Default", "Max"};
  constexpr int presets[] = {20, DefaultBrightness, MaximumBrightness};
  for (int i = 0; i < 3; ++i) {
    const int x = 24 + i * 92;
    const bool active = brightness == presets[i];
    canvas.fillSmoothRoundRect(x, 159, 88, 34, 9, active ? Ice : Button);
    center(names[i], x + 44, 168, &fonts::DejaVu12, active ? Base : White);
    localHit(x, 156, 88, 47, Local::BrightnessPreset, presets[i]);
  }
  if (brightnessSaveFailed) center("Brightness could not be saved", 160, 219, &fonts::DejaVu12, Gold);
}

const char* spotifyNote(SpotifyStatus status) {
  switch (status) {
    case SpotifyStatus::Unlinked: return "Link Spotify over USB";
    case SpotifyStatus::Loading: return "Connecting to Spotify";
    case SpotifyStatus::ChooseDevice: return "Choose a playback device";
    case SpotifyStatus::Limited: return "Spotify access unavailable";
    case SpotifyStatus::Offline: return "Spotify is offline";
    case SpotifyStatus::SignIn: return "Link your account again";
    case SpotifyStatus::Ready: return "";
  }
  return "";
}

void spotifyArt(const Player& player) {
  if (!player.art) return;
  const auto& image = *player.art;
  const float scale = std::min(86.0f / image.width, 86.0f / image.height);
  const int x = 16 + (86 - lroundf(image.width * scale)) / 2;
  const int y = 55 + (86 - lroundf(image.height * scale)) / 2;
  if (image.png) canvas.drawPng(image.bytes, image.size, x, y, 0, 0, 0, 0, scale, scale);
  else canvas.drawJpg(image.bytes, image.size, x, y, 0, 0, 0, 0, scale, scale);
}

void spotifyPagination(const SpotifyFrame& view) {
  if (view.offset > 0) {
    text("<  Back", 14, 218, 90, &fonts::DejaVu12, Ice);
    localHit(0, 208, 100, 32, Local::SpotifyPage, -4);
  }
  if (view.more) {
    right("More  >", 305, 218, &fonts::DejaVu12, Ice);
    localHit(222, 208, 98, 32, Local::SpotifyPage, 4);
  }
}

void spotifyDevices(const SpotifyFrame& view) {
  if (view.devices.empty()) {
    center("No Spotify devices available", 160, 98, label(), White);
    center("Open Spotify on a playback device", 160, 130, &fonts::DejaVu12, Muted);
    return;
  }
  for (int row = 0; row < 4 && size_t(view.offset + row) < view.devices.size(); ++row) {
    const int index = view.offset + row;
    const auto& device = view.devices[index];
    const int y = 47 + row * 40;
    const bool selected = device.id == view.selectedDevice;
    const String state = device.active ? "Active" : selected ? "Selected" : device.type;
    canvas.fillSmoothRoundRect(12, y, 296, 36, 9, selected ? Button : Panel);
    const String name = friendlyName(device.name, device.id) ? device.name : "Spotify device";
    text(name, 22, y + (state.isEmpty() ? 8 : 3), 249, label(), White);
    text(state, 22, y + 20, 244, &fonts::DejaVu9, device.active || selected ? Green : Muted);
    icon(Icon::Sound, 284, y + 18, device.active || selected ? Green : Ice);
    localHit(12, y, 296, 36, Local::SpotifyDevice, index);
  }
  spotifyPagination(view);
}

void spotifyView(const Player* renderer) {
  if (!openSpotifyLink.isEmpty()) {
    text("< Back", 12, 12, 65, &fonts::DejaVu12, Ice);
    localHit(0, 0, 80, 46, Local::SpotifyLink);
    center("Open in Spotify", 160, 12, label(), White);
    canvas.qrcode(openSpotifyLink.c_str(), 83, 53, 154, 1, true);
    return;
  }
  text("<", 14, 11, 20, label(), Ice);
  localHit(0, 0, 38, 45, Local::LocalDevices);
  constexpr const char* tabs[] = {"Playing", "Playlists", "Liked", "Devices"};
  constexpr int tabWidths[] = {71, 72, 60, 67};
  int x = 39;
  for (int i = 0; i < 4; ++i) {
    const int width = tabWidths[i];
    const bool selected = i == int(spotifyTab);
    canvas.fillSmoothRoundRect(x, 6, width, 32, 10, selected ? Button : Panel);
    center(tabs[i], x + width / 2, 14, &fonts::DejaVu12, selected ? Green : White);
    localHit(x, 0, width + 2, 45, Local::SpotifyTab, i);
    x += width + 2;
  }
  if (!spotify || spotify->page != spotifyTab) {
    center("Connecting to Spotify", 160, 111, label(), Muted);
    return;
  }
  const auto& view = *spotify;
  const bool ready = view.status == SpotifyStatus::Ready;
  if (!ready && view.status != SpotifyStatus::ChooseDevice) {
    center(spotifyNote(view.status), 160, 109, label(), White);
    if (view.status == SpotifyStatus::Unlinked || view.status == SpotifyStatus::SignIn) {
      center("Use the one-time setup script", 160, 140, &fonts::DejaVu12, Muted);
    }
    return;
  }
  if (spotifyTab == SpotifyPage::Devices) {
    spotifyDevices(view);
    return;
  }
  if (spotifyTab != SpotifyPage::NowPlaying) {
    if (view.items.empty()) center("Nothing here yet", 160, 105, label(), Muted);
    for (size_t i = 0; i < view.items.size() && i < 4; ++i) {
      const auto& item = view.items[i];
      const int y = 47 + i * 40;
      canvas.fillSmoothRoundRect(12, y, 296, 36, 9, Panel);
      const bool sub = !item.subtitle.isEmpty();
      text(item.name, 22, y + (sub ? 3 : 8), 242, label(), White);
      if (sub) text(item.subtitle, 22, y + 20, 244, &fonts::DejaVu9, Muted);
      icon(Icon::Play, 286, y + 18, Green);
      localHit(12, y, 296, 36, Local::SpotifyItem, i);
    }
    spotifyPagination(view);
    if (view.status == SpotifyStatus::ChooseDevice) {
      center(spotifyNote(view.status), 160, 218, &fonts::DejaVu9, Gold);
      localHit(101, 209, 119, 31, Local::SpotifyTab, int(SpotifyPage::Devices));
    }
    return;
  }
  const auto& player = view.player;
  if (player.title.isEmpty()) {
    center("Nothing playing", 160, 108, label(), White);
    center("Play from a playlist or Liked Songs", 160, 141, &fonts::DejaVu12, Muted);
    return;
  }
  spotifyArt(player);
  text(player.title, 116, 48, 189, label(), White);
  text(player.detail, 116, 72, 189, &fonts::DejaVu12, Muted);
  text(renderer ? renderer->name : spotifyDeviceName(player), 116, 91, 189, &fonts::DejaVu9, Ice);
  if (view.spotifyLink.startsWith("https://open.spotify.com/")) {
    if (player.art) glass(16, 117, 86, 24, 8);
    else canvas.fillSmoothRoundRect(16, 117, 86, 24, 8, Button);
    center("QR code", 59, 122, &fonts::DejaVu12, White);
    localHit(8, 48, 101, 105, Local::SpotifyLink);
  }
  const auto& volume = renderer && connected() && (renderer->controls & (Volume | Mute)) ? *renderer : player;
  if (volume.controls & (Volume | Mute)) volumeButtons(volume, 108, false);
  timeline(player);
  roundButton(player, 98, 207, 22, Icon::Back, Previous, 0, false, true);
  playButton(player, 160, 207, 29);
  roundButton(player, 222, 207, 22, Icon::Forward, Next, 0, false, true);
  roundButton(player, 284, 207, 22, Icon::Heart, Like);
}

int priority(const Player& p) {
  if (p.state == "playing" || p.state == "live") return 0;
  if (p.state == "buffering") return 1;
  if (p.active()) return 2;
  if (p.controls & (Volume | Mute)) return 3;
  return 4;
}

bool spotifyToast() {
  if (int32_t(spotifyFeedbackUntil - millis()) <= 0 ||
      (spotify && spotify->status == SpotifyStatus::ChooseDevice)) return false;
  const char* message = "Command unavailable";
  if (spotifyFeedback == SpotifyResult::Saved) message = "Added to Liked Songs";
  if (spotifyFeedback == SpotifyResult::Removed) message = "Removed from Liked Songs";
  canvas.fillSmoothRoundRect(58, 145, 204, 25, 8, Button);
  center(message, 160, 151, &fonts::DejaVu12, spotifyFeedback == SpotifyResult::Failed ? Gold : Green);
  return true;
}

void render() {
  hits.clear();
  devices.clear();
  if (model) for (const Player& p : model->players) {
    if (p.state != "offline" && (p.active() || p.controls)) {
      devices.push_back(&p);
    }
  }
  std::sort(devices.begin(), devices.end(), [](const Player* a, const Player* b) {
    const int comparison = a->name.compareTo(b->name);
    return comparison ? comparison < 0 : a->id.compareTo(b->id) < 0;
  });
  const auto manual = std::find_if(devices.begin(), devices.end(),
                                  [](const Player* p) { return p->id == focus; });
  if (manual != devices.end()) {
    selected = manual - devices.begin();
  } else {
    focus = "";
    selected = std::min_element(devices.begin(), devices.end(), [](const Player* a, const Player* b) {
      return priority(*a) < priority(*b);
    }) - devices.begin();
  }

  const Player* local = devices.empty() ? nullptr : devices[selected];
  const bool localSpotify = local && spotifySource(*local) && local->active();
  lastOutputs = spotifyOutputs();
  const bool online = connected();
  spotifyWatchOutputs(online && !local);
  spotifyWatchLocal(!showingSpotify && localSpotify);
  const bool sleep = standby.shouldSleep(millis(), online && !local && lastOutputs == SpotifyOutputs::Empty);
  if (sleep != displayAsleep) {
    displayAsleep = sleep;
    if (sleep) {
      M5.Display.sleep();
    } else {
      M5.Display.wakeup();
      if (online && !local && lastOutputs == SpotifyOutputs::Available && !showingSpotify && !showingSettings &&
          spotifyOpen(SpotifyPage::Devices)) {
        showingSpotify = true;
        spotifyTab = SpotifyPage::Devices;
        spotify.reset();
      }
    }
  }
  if (displayAsleep) {
    drawn = millis();
    return;
  }
  canvas.fillScreen(Base);
  if (showingSettings) {
    settingsView();
    canvas.pushSprite(0, 0);
    drawn = millis();
    return;
  }
  const Player* renderer = spotifyRenderer();
  if (showingSpotify) {
    spotifyView(renderer);
    if (!spotifyToast() && int32_t(feedbackUntil - millis()) > 0) {
      canvas.fillSmoothRoundRect(77, 146, 166, 25, 8, Button);
      center("Command unavailable", 160, 151, &fonts::DejaVu12, Gold);
    }
    canvas.pushSprite(0, 0);
    drawn = millis();
    return;
  }

  if (!local) empty();
  else {
    const bool match = localSpotify && local == renderer &&
                       !spotify->player.title.isEmpty() &&
                       (local->title.isEmpty() || sameSpotifyTrack(*local, spotify->player));
    full(*local, match ? spotify->player : *local);
  }
  spotifyShortcut();
  settingsShortcut();

  const bool failed = int32_t(feedbackUntil - millis()) > 0;
  if (!spotifyToast() && !devices.empty() && (failed || !connected())) {
    const char* message = "Network unavailable";
    if (connectionStatus() == Connection::Wifi) message = "Wi-Fi disconnected";
    if (failed) message = "Control unavailable";
    canvas.fillSmoothRoundRect(72, 143, 176, 26, 9, Button);
    center(message, 160, 149, label(), Gold);
  }
  canvas.pushSprite(0, 0);
  drawn = millis();
}

void changeDevice(int direction) {
  if (devices.size() < 2 || !connected()) return;
  const size_t count = devices.size();
  focus = devices[(selected + count + direction) % count]->id;
  render();
}

void tap(int x, int y) {
  standby.reset();
  if (displayAsleep) {
    render();
    return;
  }
  for (const Hit& hit : hits) {
    if (x < hit.x || y < hit.y || x >= hit.x + hit.w || y >= hit.y + hit.h) continue;
    if (hit.local == Local::PreviousDevice || hit.local == Local::NextDevice) {
      changeDevice(hit.local == Local::NextDevice ? 1 : -1);
    } else if (hit.local != Local::None) {
      const auto action = hit.local;
      const int index = hit.value;
      if (action == Local::OpenSettings) {
        showingSettings = true;
      } else if (action == Local::CloseSettings) {
        saveBrightness();
        showingSettings = false;
      } else if (action == Local::BrightnessPreset || action == Local::BrightnessSlider) {
        if (action == Local::BrightnessPreset) setBrightness(index);
        else slideBrightness(x);
        saveBrightness();
      } else if (action == Local::Spotify || (action == Local::SpotifyTab && !spotifyPending)) {
        showingSpotify = true;
        openSpotifyLink = "";
        spotifyTab = action == Local::Spotify ? SpotifyPage::NowPlaying : SpotifyPage(index);
        spotify.reset();
        spotifyOpen(spotifyTab);
      } else if (action == Local::LocalDevices) {
        showingSpotify = false;
        openSpotifyLink = "";
        spotifyClose();
      } else if (action == Local::SpotifyLink) {
        if (!openSpotifyLink.isEmpty()) openSpotifyLink = "";
        else if (spotify && spotify->spotifyLink.startsWith("https://open.spotify.com/")) {
          openSpotifyLink = spotify->spotifyLink;
        }
      } else if (action == Local::SpotifyItem && spotify && !spotifyPending &&
                 index >= 0 && size_t(index) < spotify->items.size()) {
        spotifyStarting = spotifyPending = spotifyPlayItem(spotify->items[index].uri);
      } else if (action == Local::SpotifyDevice && spotify && !spotifyPending &&
                 index >= 0 && size_t(index) < spotify->devices.size()) {
        spotifyPending = spotifySelectDevice(spotify->devices[index].id);
      } else if (action == Local::SpotifyPage && spotify && !spotifyPending) {
        const int offset = spotify->offset + index;
        spotify.reset();
        spotifyOpen(spotifyTab, offset);
      }
      render();
    } else if (hit.player->kind == "spotify" ? !spotifyPending && controlOnline(*hit.player) :
                                              !pending && connected()) {
      int value = hit.value;
      if (hit.control == Seek) {
        value = lroundf(hit.player->duration * std::clamp(float(x - ProgressLeft) / ProgressWidth, 0.0f, 1.0f));
      }
      if (hit.player->kind == "spotify") {
        spotifyPending = hit.control == Like ? spotifyToggleTrack(spotify->trackUri) :
                         spotifyControl(hit.player->id, hit.control, value);
        spotifyFeedbackUntil = 0;
      } else {
        pending = queueControl(hit.player->id, hit.control, value);
        feedbackUntil = 0;
      }
      render();
    }
    return;
  }
}

void gesture(int startX, int startY, int endX, int endY) {
  const int dx = endX - startX;
  const int dy = endY - startY;
  if (showingSettings && brightnessHit(startX, startY)) {
    slideBrightness(endX);
    saveBrightness();
    render();
  } else if (!showingSettings && !showingSpotify && abs(dx) >= 44 && abs(dx) > abs(dy) * 2) {
    changeDevice(dx < 0 ? 1 : -1);
  }
  else if (abs(dx) <= 16 && abs(dy) <= 16) tap(endX, endY);
}
}

void startDeck() {
  Serial.begin(115200);
  auto config = M5.config();
  config.internal_imu = config.internal_spk = config.internal_mic = false;
  M5.begin(config);
  M5.Display.setRotation(1);
  if (displayPreferences.begin("mediadeck-ui", false)) {
    savedBrightness = displayPreferences.getUChar("brightness", DefaultBrightness);
    brightness = std::clamp(savedBrightness, MinimumBrightness, MaximumBrightness);
  }
  applyBrightness();
  canvas.setColorDepth(16);
  canvas.setPsram(true);
  canvas.createSprite(W, H);
  backdrop.setColorDepth(16);
  backdrop.setPsram(true);
  backdropReady = backdrop.createSprite(W, H) != nullptr;
  smooth = titleFont.loadFont(&titleData) && compactTitleFont.loadFont(&compactTitleData) &&
           labelFont.loadFont(&labelData);
  hits.reserve(24);
  startArtwork();
  startNetwork();
  startSpotify();
  render();
  Serial.println("MEDIADECK 320x240");
}

void updateDeck() {
  M5.update();
  pollSerial();
  const auto touch = M5.Touch.getDetail();
  if (touch.isPressed()) standby.reset();
  if (touch.wasPressed()) {
    wakingTouch = displayAsleep;
    if (wakingTouch) render();
    else adjustingBrightness = showingSettings && brightnessHit(touch.x, touch.y);
  }
  if (wakingTouch) {
    if (touch.wasReleased()) wakingTouch = false;
  } else if (adjustingBrightness) {
    if (touch.wasReleased()) {
      adjustingBrightness = false;
      slideBrightness(touch.x);
      saveBrightness();
      render();
    } else if (touch.isPressed() && slideBrightness(touch.x)) {
      render();
    }
  } else if (touch.wasReleased()) gesture(touch.base_x, touch.base_y, touch.x, touch.y);
  bool changed = false;
  if (Frame* next = nextFrame()) {
    model.reset(next);
    changed = true;
  }
  if (SpotifyFrame* next = nextSpotifyFrame()) {
    spotify.reset(next);
    changed = true;
  }
  if (const auto result = spotifyResult(); result != SpotifyResult::None) {
    if (spotifyStarting && result == SpotifyResult::Success) spotifyTab = SpotifyPage::NowPlaying;
    spotifyStarting = spotifyPending = false;
    spotifyFeedback = result;
    spotifyFeedbackUntil = result != SpotifyResult::Success ? millis() + 2300 : 0;
    changed = true;
  }
  if (const int result = commandResult()) {
    pending = false;
    feedbackUntil = result < 0 ? millis() + 2500 : 0;
    changed = true;
  }
  if (changed || connectionStatus() != lastConnection || spotifyOutputs() != lastOutputs || millis() - drawn >= 1000) {
    lastConnection = connectionStatus();
    render();
  }
  delay(displayAsleep ? 40 : 8);
}

void sendDisplayStatus() {
  Serial.printf("OK STATUS %u %u %u %u %s\n", unsigned(connectionStatus()),
                model ? unsigned(model->players.size()) : 0, unsigned(selected), unsigned(smooth),
                devices.empty() ? "" : devices[selected]->id.c_str());
}

void sendDisplayState() {
  JsonDocument data;
  data["connected"] = connected();
  data["brightness"] = brightness;
  data["standby"] = displayAsleep;
#ifdef MEDIADECK_DIAGNOSTICS
  if (spotify) {
    auto playback = data["spotify"].to<JsonObject>();
    playback["track"] = spotify->trackUri;
    playback["device"] = spotify->player.name;
    playback["state"] = spotify->player.state;
    playback["position"] = spotify->player.position;
    playback["duration"] = spotify->player.duration;
    playback["controls"] = spotify->player.controls;
    playback["http"] = spotify->controlStatus;
    if (spotify->savedKnown) playback["saved"] = spotify->saved;
    playback["result"] = static_cast<unsigned>(spotifyFeedback);
  }
#endif
  auto players = data["players"].to<JsonArray>();
  for (const Player* player : devices) {
    auto entry = players.add<JsonObject>();
    entry["name"] = player->name;
    entry["kind"] = player->kind;
    entry["state"] = player->state;
    entry["source"] = player->source;
    entry["title"] = player->title;
    entry["volume"] = player->volume;
    entry["position"] = player->position;
    entry["duration"] = player->duration;
    entry["art"] = bool(player->art);
    entry["controls"] = player->controls;
    auto protocols = entry["protocols"].to<JsonArray>();
    if (player->protocols & 1) protocols.add("upnp");
    if (player->protocols & 2) protocols.add("cast");
  }
  Serial.print("OK STATE ");
  serializeJson(data, Serial);
  Serial.println();
}

#ifdef MEDIADECK_DIAGNOSTICS
void simulateDisplayTap(int x, int y) { tap(x, y); }
void simulateDisplaySwipe(int startX, int endX) { gesture(startX, 100, endX, 100); }

void sendDisplayFrame() {
  Serial.println("OK FRAME RGB565LE 320 240");
  uint16_t row[W];
  for (int y = 0; y < H; ++y) {
    for (int x = 0; x < W; ++x) row[x] = canvas.readPixel(x, y);
    const auto* bytes = reinterpret_cast<const uint8_t*>(row);
    size_t sent = 0;
    const uint32_t started = millis();
    while (sent < sizeof(row) && millis() - started < 250) {
      sent += Serial.write(bytes + sent, sizeof(row) - sent);
      if (sent < sizeof(row)) delay(1);
    }
    Serial.flush();
    delay(1);
  }
  Serial.println("OK END");
}
#endif
