#include "Ui.h"

#include <algorithm>
#include <cmath>

namespace ui {
namespace {
std::shared_ptr<const Artwork> paintedThumbnail;

void spotifyArt(const Player& player) {
  if (!player.art) return;
  const auto& image = *player.art;
  const float scale = std::min(86.0f / image.width, 86.0f / image.height);
  const int x = (86 - lroundf(image.width * scale)) / 2;
  const int y = (86 - lroundf(image.height * scale)) / 2;
  if (!thumbnailReady) {
    if (image.png) canvas.drawPng(image.bytes, image.size, 16 + x, 55 + y, 0, 0, 0, 0, scale, scale);
    else canvas.drawJpg(image.bytes, image.size, 16 + x, 55 + y, 0, 0, 0, 0, scale, scale);
    return;
  }
  // Decode each cover once instead of on every redraw.
  if (paintedThumbnail != player.art) {
    paintedThumbnail = player.art;
    thumbnail.fillScreen(Base);
    if (image.png) thumbnail.drawPng(image.bytes, image.size, x, y, 0, 0, 0, 0, scale, scale);
    else thumbnail.drawJpg(image.bytes, image.size, x, y, 0, 0, 0, 0, scale, scale);
  }
  thumbnail.pushSprite(&canvas, 16, 55);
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
}  // namespace

const char* spotifyNote(SpotifyStatus status) {
  switch (status) {
    case SpotifyStatus::Unlinked: return "Link Spotify over USB";
    case SpotifyStatus::Loading: return "Connecting to Spotify";
    case SpotifyStatus::ChooseDevice: return "Choose a playback device";
    case SpotifyStatus::Forbidden: return "Spotify denied access";
    case SpotifyStatus::RateLimited: return "Spotify rate limit";
    case SpotifyStatus::QuotaExceeded: return "Spotify quota reached";
    case SpotifyStatus::Offline: return "Spotify is offline";
    case SpotifyStatus::SignIn: return "Link your account again";
    case SpotifyStatus::Ready: return "";
  }
  return "";
}

void spotifyView(const Player* renderer) {
  if (searchShowing()) {
    searchView();
    return;
  }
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
  if (spotifyTab == SpotifyPage::NowPlaying) searchShortcut();
  if (!ready && view.status != SpotifyStatus::ChooseDevice) {
    center(spotifyNote(view.status), 160, 109, label(), White);
    const int32_t retry = view.retryAt ? int32_t(view.retryAt - millis()) : 0;
    if (retry > 0) {
      center("Retry in " + timeText((retry + 999) / 1000), 160, 140, &fonts::DejaVu12, Muted);
    } else if (view.status == SpotifyStatus::Unlinked || view.status == SpotifyStatus::SignIn) {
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
}  // namespace ui
