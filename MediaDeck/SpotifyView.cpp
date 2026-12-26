#include "Ui.h"
#include "Pictures.h"

#include <algorithm>

namespace ui {
namespace {
constexpr int ListPitch = 40, ListHeight = 37;

Icon deviceIcon(String type) {
  type.toLowerCase();
  if (type == "computer") return Icon::Computer;
  if (type == "smartphone" || type == "tablet") return Icon::Phone;
  if (type == "tv" || type == "castvideo" || type == "stb" || type == "gameconsole") return Icon::Television;
  return Icon::SpeakerBox;
}

void spotifyDevices(const SpotifyFrame& view) {
  if (view.devices.empty()) {
    notice(Icon::SpeakerBox, "No Spotify devices", "Open Spotify on the device you want to use");
    return;
  }
  for (int row = 0; row < SpotifyPageSize && size_t(view.offset + row) < view.devices.size(); ++row) {
    const int index = view.offset + row;
    const auto& device = view.devices[index];
    const int y = ListTop + row * ListPitch;
    const bool selected = device.id == view.selectedDevice;
    const bool marked = device.active || selected;
    card(Margin, y, ContentWidth, ListHeight, marked ? Button : Panel);
    icon(deviceIcon(device.type), 31, y + 18, marked ? Green : Muted);
    text(friendlyName(device.name, device.id) ? device.name : "Spotify device", 52, y + 17, 220, Body, White);
    text(device.active ? "Active" :
         selected      ? "Default output" :
                         device.type,
         52, y + 32, 220, Caption, marked ? Green : Muted);
    if (marked) icon(Icon::Check, 288, y + 18, Green);
    localHit(Margin, y, ContentWidth, ListPitch, Local::SpotifyDevice, index,
             {Margin, y, ContentWidth, ListHeight, 10});
  }
  pager(view.offset > 0, view.more, Local::SpotifyPage, SpotifyPageSize);
}

const char* nextStep(SpotifyStatus status) {
  switch (status) {
    case SpotifyStatus::Unlinked:
    case SpotifyStatus::SignIn: return "Run the setup script on a computer";
    case SpotifyStatus::Forbidden: return "Check the app in Spotify's dashboard";
    case SpotifyStatus::Offline: return "Check the internet connection";
    default: return "";
  }
}

// The pages as one segmented control, with a light segment on the current page.
void tabs() {
  constexpr const char* names[] = {"Playing", "Playlists", "Liked", "Devices"};
  constexpr int left = 44, top = 5, height = 34, width = 66;
  shape(left, top, width * 4 + 4, height, 11, Panel);
  for (int i = 0; i < 4; ++i) {
    const int x = left + 2 + i * width;
    const bool selected = i == int(spotifyTab);
    if (selected) shape(x, top + 2, width, height - 4, 9, Line);
    center(names[i], x + width / 2, middle(Caption, HeaderMiddle), Caption, selected ? White : Muted);
    localHit(x, 0, width, HeaderBottom, Local::SpotifyTab, i, {x, top + 2, width, height - 4, 9});
  }
}
}  // namespace

const char* spotifyNote(SpotifyStatus status) {
  switch (status) {
    case SpotifyStatus::Unlinked: return "Link Spotify";
    case SpotifyStatus::Loading: return "Connecting to Spotify";
    case SpotifyStatus::ChooseDevice: return "Choose a device";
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
    // Five pixels per module, so that a phone reads the code from arm's length.
    constexpr int size = 185, x = (W - size) / 2, y = 49;
    pageHeader("Open in Spotify", Local::SpotifyLink);
    shape(x - 2, y - 2, size + 4, size + 4, 12, 0xFFFFFF);
    canvas.qrcode(openSpotifyLink.c_str(), x + 6, y + 6, size - 12, 1);
    localHit(0, HeaderBottom, W, H - HeaderBottom, Local::SpotifyLink);
    return;
  }
  backButton(Local::LocalDevices);
  tabs();
  if (!spotify || spotify->page != spotifyTab) {
    center("Loading", 160, middle(Body, 124), Body, Muted);
    return;
  }
  const auto& view = *spotify;
  if (view.status != SpotifyStatus::Ready && view.status != SpotifyStatus::ChooseDevice) {
    const uint32_t wait = view.retry.left(millis());
    notice(Icon::Spotify, spotifyNote(view.status), wait ? "Trying again in " + waitText(wait) : nextStep(view.status));
    return;
  }
  if (spotifyTab == SpotifyPage::Devices) {
    spotifyDevices(view);
    return;
  }
  if (spotifyTab != SpotifyPage::NowPlaying) {
    if (view.items.empty()) center("Nothing here yet", 160, middle(Body, 124), Body, Muted);
    for (int i = 0; i < SpotifyPageSize && size_t(i) < view.items.size(); ++i) {
      itemRow(view.items[i], i, ListTop + i * ListPitch, ListHeight);
    }
    pager(view.offset > 0, view.more, Local::SpotifyPage, SpotifyPageSize);
    if (view.status == SpotifyStatus::ChooseDevice) {
      button(98, 209, 124, 28, "Choose a device", Panel, Gold, Local::SpotifyTab, int(SpotifyPage::Devices));
    }
    return;
  }
  searchShortcut();
  const auto& player = view.player;
  if (player.title.isEmpty()) {
    notice(Icon::Note, "Nothing playing", "Pick a playlist or a liked song");
    return;
  }
  constexpr int coverY = 50, coverSize = 96, textX = Margin + coverSize + 14, textWidth = W - Margin - textX;
  if (const auto cover = pictureFor(player, PictureKind::Cover)) {
    cover->draw(Margin, coverY, 8);
  } else {
    shape(Margin, coverY, coverSize, coverSize, 8, Panel);
    icon(Icon::Note, Margin + coverSize / 2, coverY + coverSize / 2, Line);
  }
  if (!view.spotifyLink.isEmpty()) {
    circle(Margin + coverSize - 17, coverY + coverSize - 17, 13, Base, 208);
    icon(Icon::Code, Margin + coverSize - 17, coverY + coverSize - 17, White);
    localHit(0, HeaderBottom, Margin + coverSize + 6, 108, Local::SpotifyLink, 0,
             {Margin, coverY, coverSize, coverSize, 8});
  }
  text(player.title, textX, 64, textWidth, Body, White);
  text(player.detail, textX, 81, textWidth, Caption, Muted);
  text(renderer ? renderer->name : spotifyDeviceName(player), textX, 98, textWidth, Caption, Green);
  const auto& volume = renderer && connected() && (renderer->controls & (Volume | Mute)) ? *renderer : player;
  if (volume.controls & (Volume | Mute)) volumeButtons(volume, textX - 2, 107, textWidth + 2, 40, Panel);
  timeline(player);
  transport(player, true);
}
}  // namespace ui
