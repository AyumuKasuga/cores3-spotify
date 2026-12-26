#include "Ui.h"
#include "Chimes.h"
#include "Lan.h"
#include "LocalArt.h"
#include "Pictures.h"
#include "Pulse.h"
#include "Updater.h"
#include "Version.h"

#include <ArduinoJson.h>
#include <algorithm>
#include <cmath>
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <esp_timer.h>

namespace ui {
std::unique_ptr<Frame> model;
std::unique_ptr<SpotifyFrame> spotify;
std::vector<const Player*> devices;
size_t selected = 0;
bool pending = false, spotifyPending = false, spotifyStarting = false;
bool showingSpotify = false, showingSettings = false;
SpotifyPage spotifyTab = SpotifyPage::NowPlaying;
String openSpotifyLink;
Countdown volumeOpenFor;
int scrubPosition = -1;
M5Canvas canvas(&M5.Display);
String searchText, searchDraft;
bool searchEditing = false, searchBusy = false, searchVoice = false;
Keyboard searchKeys;
bool searchFromHome = false;
int searchScroll = 0;

namespace {
PlaybackStandby standby;
ChimeCues chimeCues;
bool displayAsleep = false;
SpotifyOutputs lastOutputs = SpotifyOutputs::Unknown;

// What the panel shows. Only the pixels that differ from it are sent, which takes a few milliseconds
// instead of 34 for the whole screen.
M5Canvas shown(&M5.Display);
bool shownStale = true;

// What the finger is doing. A touch starts as a press and can turn into a drag.
enum class Grip { None, Waking, Press, Scrub, Brightness, Scroll, Swipe };
struct Touch {
  bool down = false, began = false, ended = false;
  int x = 0, y = 0, startX = 0, startY = 0;
};
Grip grip = Grip::None;
Touch finger;
// The highlight stays on the pressed control until the finger lifts or wanders off.
bool pressing = false, repeated = false;
Countdown repeatWait;
int scrollOrigin = 0;
// The track that a seek started on. If another one begins under the finger, the seek is dropped.
String scrubTitle;
int scrubDuration = 0;
constexpr int DragStart = 12, TapReach = 18, SwipeCommit = 48;
constexpr uint32_t SettleMs = 190;

// Swiping between receivers: the current page and its neighbor follow the finger, then glide to rest.
uint16_t* neighborPixels = nullptr;
String neighborId;
int swipeOffset = 0, settleFrom = 0, settleTo = 0;
uint32_t settleStarted = 0;
VoiceStatus lastVoiceStatus = VoiceStatus::Idle;
String focus;
uint32_t drawn = 0, frames = 0;
#ifdef MEDIADECK_DIAGNOSTICS
uint32_t longestPass = 0, drawMicros = 0, showMicros = 0;
Touch simulated;
bool simulating = false;
#endif
SpotifyResult lastSpotifyResult = SpotifyResult::None;

// A short status when Spotify-backed controls on the main screen are waiting on Spotify.
void spotifyNotice(const SpotifyFrame& view) {
  if (view.status == SpotifyStatus::Ready || view.status == SpotifyStatus::Loading) return;
  String note = spotifyNote(view.status);
  if (const uint32_t wait = view.retry.left(millis())) note += " " + waitText(wait);
  statusPill(note, Gold);
}
Connection lastConnection = Connection::Setup;

// Names for the USB state report.
const char* nameOf(PlayerKind kind) {
  switch (kind) {
    case PlayerKind::Upnp: return "upnp";
    case PlayerKind::Cast: return "cast";
    case PlayerKind::Spotify: return "spotify";
    case PlayerKind::None: break;
  }
  return "";
}

const char* nameOf(PlayerState state) {
  switch (state) {
    case PlayerState::Playing: return "playing";
    case PlayerState::Paused: return "paused";
    case PlayerState::Buffering: return "buffering";
    case PlayerState::Live: return "live";
    case PlayerState::Idle: break;
  }
  return "idle";
}

int priority(const Player& p) {
  if (p.state == PlayerState::Playing || p.state == PlayerState::Live) return 0;
  if (p.state == PlayerState::Buffering) return 1;
  if (p.active()) return 2;
  if (p.controls & (Volume | Mute)) return 3;
  return 4;
}

bool playing(const Player& player) {
  return player.state == PlayerState::Playing || player.state == PlayerState::Live ||
         player.state == PlayerState::Buffering;
}

uint16_t* pixelsOf(M5Canvas& page) { return static_cast<uint16_t*>(page.getBuffer()); }

void push(int left, int top, int right, int bottom) {
  M5.Display.setClipRect(left, top, right - left, bottom - top);
  shown.pushSprite(0, 0);
  M5.Display.clearClipRect();
}

// Sends the rows that changed, each run of them no wider than its changes.
void presentChanges() {
  const uint16_t* page = pixelsOf(canvas);
  uint16_t* panel = pixelsOf(shown);
  int runTop = -1, left = W, right = 0;
  const auto flush = [&](int bottom) {
    if (runTop >= 0) push(left, runTop, right, bottom);
    runTop = -1;
    left = W;
    right = 0;
  };
  for (int y = 0; y < H; ++y, page += W, panel += W) {
    if (!shownStale && !memcmp(page, panel, W * 2)) {
      flush(y);
      continue;
    }
    int first = 0, last = W;
    if (!shownStale) {
      while (page[first] == panel[first]) ++first;
      while (page[last - 1] == panel[last - 1]) --last;
    }
    memcpy(panel + first, page + first, (last - first) * 2);
    if (runTop < 0) runTop = y;
    left = std::min(left, first);
    right = std::max(right, last);
  }
  flush(H);
  shownStale = false;
}

// Sends both pages of a swipe directly, each to its part of the panel.
void presentSwipe() {
  const auto send = [](const uint16_t* pixels, int x) {
    M5.Display.pushImage(x, 0, W, H, reinterpret_cast<const lgfx::swap565_t*>(pixels));
  };
  send(pixelsOf(canvas), swipeOffset);
  send(neighborPixels, swipeOffset + (swipeOffset < 0 ? W : -W));
  shownStale = true;
}

void present() {
#ifdef MEDIADECK_DIAGNOSTICS
  const uint32_t started = micros();
#endif
  if (swipeOffset) presentSwipe();
  else presentChanges();
#ifdef MEDIADECK_DIAGNOSTICS
  showMicros = micros() - started;
#endif
}

const Hit* hitAt(int x, int y) {
  const auto hit = std::find_if(hits.begin(), hits.end(), [&](const Hit& hit) { return hit.holds(x, y); });
  return hit == hits.end() ? nullptr : &*hit;
}

// Lights up the control under the finger. Light controls get darker instead.
void drawPress() {
  if (!pressing) return;
  const Hit* hit = hitAt(finger.startX, finger.startY);
  if (!hit || !hit->look.w) return;
  const Look& look = hit->look;
  const uint16_t sample = __builtin_bswap16(paintBuffer()[(look.y + 3) * W + look.x + look.w / 2]);
  const bool light = (sample >> 5 & 63) > 38;
  shape(look.x, look.y, look.w, look.h, look.radius, light ? Base : White, light ? 72 : 52);
}

bool swipeAllowed() {
  return !displayAsleep && !showingSettings && !showingSpotify && devices.size() >= 2 && connected() && neighborPixels;
}

#ifdef MEDIADECK_DIAGNOSTICS
// Placeholder receivers for testing the switcher without more hardware (USB DEMO command).
std::vector<Player> demoPlayers;
#endif

// Spotify's own playback data when the receiver is playing the same thing, since it has more controls.
const Player* playbackOf(const Player* local) {
  const bool same = local && spotifySource(*local) && local->active() && local == spotifyRenderer() &&
                    !spotify->player.title.isEmpty() &&
                    (local->title.isEmpty() || sameSpotifyTrack(*local, spotify->player));
  return same ? &spotify->player : local;
}

// The page of one receiver. A preview is the neighbor that a swipe reveals.
void drawHome(const Player* local, bool preview) {
  const Player* playback = playbackOf(local);
  const Player* volumePlayer = local && (local->controls & (Volume | Mute)) ? local : playback;
  if (volumePlayer && !(volumePlayer->controls & (Volume | Mute))) volumePlayer = nullptr;
  const bool volumeOpen = !preview && volumePlayer && volumeOpenFor.left(millis());
  if (local) full(*local, *playback, preview);
  else empty();
  topBar(local, volumePlayer, volumeOpen);
  if (connectionStatus() == Connection::Synced) searchShortcut();
  if (spotify && playback == &spotify->player) spotifyNotice(*spotify);
}

// Draws the neighbor that the drag reveals. Its touch areas are dropped.
void drawNeighbor() {
  if (!swipeOffset || devices.size() < 2) return;
  const size_t count = devices.size(), current = selected;
  selected = (current + count + (swipeOffset < 0 ? 1 : -1)) % count;
  neighborId = devices[selected]->id;
  std::vector<Hit> kept;
  kept.swap(hits);
  paintInto(neighborPixels);
  drawHome(devices[selected], true);
  paintInto(pixelsOf(canvas));
  hits.swap(kept);
  selected = current;
}

void render() {
#ifdef MEDIADECK_DIAGNOSTICS
  const uint32_t started = micros();
#endif
  hits.clear();
  devices.clear();
  if (model)
    for (const Player& p : model->players) {
      if (p.active() || p.controls) devices.push_back(&p);
    }
#ifdef MEDIADECK_DIAGNOSTICS
  for (const Player& p : demoPlayers) devices.push_back(&p);
#endif
  std::sort(devices.begin(), devices.end(), [](const Player* a, const Player* b) {
    const int comparison = a->name.compareTo(b->name);
    return comparison ? comparison < 0 : a->id.compareTo(b->id) < 0;
  });
  const auto manual = std::find_if(devices.begin(), devices.end(), [](const Player* p) { return p->id == focus; });
  if (manual != devices.end()) {
    selected = manual - devices.begin();
  } else {
    focus = "";
    selected = std::min_element(devices.begin(), devices.end(),
                                [](const Player* a, const Player* b) { return priority(*a) < priority(*b); }) -
               devices.begin();
  }

  const Player* local = devices.empty() ? nullptr : devices[selected];
  const bool localSpotify = local && spotifySource(*local) && local->active();
  lastOutputs = spotifyOutputs();
  const bool online = connected();
  spotifyWatchOutputs(online && !local);
  spotifyWatchLocal(!showingSpotify && localSpotify);
  const bool usingSearch = searchShowing() && (voiceBusy() || searchEditing || searchBusy);
  const uint32_t now = millis();
  const bool localPlaying = std::any_of(devices.begin(), devices.end(), [](const Player* p) { return playing(*p); });
  const bool spotifyPlaying = spotifyFresh() && playing(spotify->player);
  const bool busy = usingSearch || pending || spotifyPending;
  const bool noOutputs = online && !busy && !local && lastOutputs == SpotifyOutputs::Empty;
  // Idle standby needs no network or output: an hour without playback or touch is enough.
  const bool idle = !busy && !noOutputs && !localPlaying && !spotifyPlaying;
  standby.setIdleTimeout(idleTimeout);
  const bool sleep = standby.shouldSleep(now, noOutputs, idle);
  if (sleep != displayAsleep) {
    displayAsleep = sleep;
    spotifyDisplaySleep(sleep);
    networkDisplaySleep(sleep);
    // Wi-Fi and the display bus keep working at 80 MHz, the lowest speed Wi-Fi allows.
    setCpuFrequencyMhz(sleep ? 80 : 240);
    if (sleep) {
      M5.Display.sleep();
    } else {
      M5.Display.wakeup();
      shownStale = true;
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
  if (showingSettings || showingSpotify) {
    clear(Base);
    if (showingSettings) {
      settingsView();
    } else {
      spotifyView(spotifyRenderer());
      drawToast(searchShowing() ? 220 : 160);
    }
  } else {
    drawHome(local, false);
    if (!drawToast() && !devices.empty() && !connected()) {
      showToast(connectionStatus() == Connection::Wifi ? "Wi-Fi disconnected" : "Network unavailable", Gold, 1500);
      drawToast();
    }
    drawNeighbor();
  }
  drawPress();
#ifdef MEDIADECK_DIAGNOSTICS
  drawMicros = micros() - started;
#endif
  present();
  drawn = millis();
  ++frames;
}

void changeDevice(int direction) {
  if (devices.size() < 2 || !connected()) return;
  const size_t count = devices.size();
  focus = devices[(selected + count + direction) % count]->id;
  volumeOpenFor.stop();
  render();
}

void tap(int x, int y) {
  standby.reset();
  if (displayAsleep) {
    render();
    return;
  }
  if (const Hit* found = hitAt(x, y)) {
    // Copied, because handling it can redraw the page and its touch areas.
    const Hit hit = *found;
    if (hit.local == Local::NextDevice) {
      changeDevice(1);
    } else if (hit.local != Local::None) {
      const auto action = hit.local;
      const int index = hit.value;
      if (action == Local::VolumeToggle) {
        if (volumeOpenFor.left(millis())) volumeOpenFor.stop();
        else volumeOpenFor.start(millis(), VolumeOpenMs);
      } else if (settingsLocal(action)) {
        settingsAction(action, index);
      } else if ((action == Local::SearchOpen && !spotifyPending) || action == Local::SearchBack ||
                 action == Local::SearchEdit || action == Local::SearchMic || action == Local::SearchKey ||
                 action == Local::SearchSubmit || action == Local::SearchMore) {
        searchAction(action, index);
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
        else if (spotify) openSpotifyLink = spotify->spotifyLink;
      } else if (action == Local::SpotifyItem && spotify && !spotifyPending && !searchBusy && index >= 0 &&
                 size_t(index) < spotify->items.size()) {
        spotifyStarting = spotifyPending = spotifyPlayItem(spotify->items[index].uri);
      } else if (action == Local::SpotifyDevice && spotify && !spotifyPending && index >= 0 &&
                 size_t(index) < spotify->devices.size()) {
        spotifyPending = spotifySelectDevice(spotify->devices[index].id);
      } else if (action == Local::SpotifyPage && spotify && !spotifyPending) {
        const int offset = spotify->offset + index;
        spotify.reset();
        spotifyOpen(spotifyTab, offset);
      }
      render();
    } else if (hit.player->kind == PlayerKind::Spotify ? controlOnline(*hit.player) : connected()) {
      // Each volume or mute tap keeps the controls open a little longer.
      if (hit.control == Volume || hit.control == Mute) volumeOpenFor.start(millis(), VolumeOpenMs);
      if (sendControl(*hit.player, hit.control, hit.value)) render();
    }
  }
}

// The progress bar under a finger, or nullptr.
const Player* seekable(int x, int y) {
  const Hit* hit = hitAt(x, y);
  return hit && hit->player && hit->control == Seek ? hit->player : nullptr;
}

bool sameScrub(const Player* player) {
  return player && player->title == scrubTitle && player->duration == scrubDuration;
}

int scrubAt(const Player& player, int x) {
  return lroundf(player.duration * std::clamp(float(x - ProgressLeft) / ProgressWidth, 0.0f, 1.0f));
}

// Volume and Delete repeat while they are held.
bool repeats(const Hit* hit) {
  return hit && ((hit->player && hit->control == Volume) ||
                 ((hit->local == Local::SearchKey || hit->local == Local::WifiKey) && hit->value == KeyDelete));
}

bool turnPage(int direction) {
  if (!showingSpotify || !spotify || spotifyPending || spotify->page != spotifyTab || searchShowing() ||
      spotifyTab == SpotifyPage::NowPlaying || !openSpotifyLink.isEmpty())
    return false;
  if (direction > 0 ? !spotify->more : spotify->offset <= 0) return false;
  const int offset = std::max(0, spotify->offset + direction * SpotifyPageSize);
  spotify.reset();
  spotifyOpen(spotifyTab, offset);
  return true;
}

// Artwork fading in, and the countdown around the microphone.
bool animating() {
  if (displayAsleep || settleStarted) return false;
  if (searchShowing() && voiceStatus() == VoiceStatus::Recording) return millis() - drawn >= 60;
  return !showingSpotify && !showingSettings && artworkFading();
}

void finishSettling() {
  settleStarted = 0;
  if (settleTo) {
    focus = neighborId;
    volumeOpenFor.stop();
  }
  swipeOffset = 0;
  render();
}

void touchBegan() {
  standby.reset();
  if (settleStarted) finishSettling();
  pressing = repeated = false;
  scrubPosition = -1;
  if (displayAsleep) {
    grip = Grip::Waking;
    render();
  } else if (brightnessHit(finger.startX, finger.startY)) {
    grip = Grip::Brightness;
    if (slideBrightness(finger.x)) render();
  } else if (const Player* player = seekable(finger.startX, finger.startY)) {
    grip = Grip::Scrub;
    scrubTitle = player->title;
    scrubDuration = player->duration;
    scrubPosition = scrubAt(*player, finger.x);
    render();
  } else {
    grip = Grip::Press;
    pressing = true;
    repeatWait.start(millis(), 450);
    if (const Hit* hit = hitAt(finger.startX, finger.startY); hit && hit->look.w) render();
  }
}

void touchMoved() {
  const int dx = finger.x - finger.startX, dy = finger.y - finger.startY;
  standby.reset();
  if (grip == Grip::Press) {
    if (pressing && repeats(hitAt(finger.startX, finger.startY)) && !repeatWait.left(millis())) {
      const Hit* hit = hitAt(finger.startX, finger.startY);
      repeatWait.start(millis(), hit->player ? 260 : 110);
      repeated = true;
      tap(finger.startX, finger.startY);
    }
    if (abs(dx) <= DragStart && abs(dy) <= DragStart) return;
    if (searchShowing() && !searchEditing && !voiceBusy() && finger.startY >= SearchTop && abs(dy) > abs(dx)) {
      grip = Grip::Scroll;
      scrollOrigin = searchScroll + dy;
    } else if (swipeAllowed() && abs(dx) > abs(dy) * 3 / 2 && !repeated) {
      grip = Grip::Swipe;
    } else if (abs(dx) > TapReach || abs(dy) > TapReach) {
      if (pressing) {
        pressing = false;
        render();
      }
      return;
    } else {
      return;
    }
    pressing = false;
    if (grip == Grip::Scroll) render();
  }
  if (grip == Grip::Swipe) {
    // Starts from where the drag was recognized, so the page doesn't jump.
    const int offset = std::clamp(dx - (dx < 0 ? -DragStart : DragStart), -W + 1, W - 1);
    if (offset == swipeOffset || !swipeAllowed()) return;
    const bool turned = !swipeOffset || (offset < 0) != (swipeOffset < 0);
    swipeOffset = offset;
    if (turned) render();
    else present();
  } else if (grip == Grip::Scroll) {
    const int previous = searchScroll;
    scrollSearch(scrollOrigin, -dy);
    if (searchScroll != previous) render();
  } else if (grip == Grip::Brightness) {
    if (slideBrightness(finger.x)) render();
  } else if (grip == Grip::Scrub) {
    const Player* player = seekable(finger.startX, finger.startY);
    // Pulling the finger away from the bar abandons the seek.
    const int position = sameScrub(player) && abs(dy) < 60 ? scrubAt(*player, finger.x) : -1;
    if (position == scrubPosition) return;
    scrubPosition = position;
    render();
  }
}

void touchEnded() {
  const int dx = finger.x - finger.startX, dy = finger.y - finger.startY;
  const Grip held = grip;
  const uint32_t before = frames;
  const bool pressed = pressing;
  grip = Grip::None;
  pressing = false;
  if (held == Grip::Swipe) {
    const bool leave = abs(swipeOffset) >= SwipeCommit && swipeAllowed();
    settleFrom = swipeOffset;
    settleTo = !leave ? 0 : swipeOffset < 0 ? -W : W;
    settleStarted = millis() | 1;
    if (!swipeOffset) finishSettling();
  } else if (held == Grip::Scrub) {
    const Player* player = seekable(finger.startX, finger.startY);
    const int position = scrubPosition;
    scrubPosition = -1;
    if (sameScrub(player) && position >= 0) sendControl(*player, Seek, position);
    render();
  } else if (held == Grip::Brightness) {
    slideBrightness(finger.x);
    saveBrightness();
    render();
  } else if (held == Grip::Press) {
    if (pressed && !repeated && abs(dx) <= TapReach && abs(dy) <= TapReach) tap(finger.startX, finger.startY);
    else if (abs(dy) >= 40 && abs(dy) > abs(dx)) turnPage(dy < 0 ? 1 : -1);
    else if (abs(dx) >= 40) turnPage(dx < 0 ? 1 : -1);
    // Clears the highlight when nothing else redrew the page.
    if (frames == before && !displayAsleep) render();
  }
}

void handleTouch(const Touch& touch) {
  finger = touch;
  if (touch.began) touchBegan();
  if (touch.down && !touch.began) touchMoved();
  if (touch.ended) touchEnded();
}

// Glides the released page to rest, slowing down as it arrives.
void settle() {
  if (!settleStarted) return;
  const float left = 1 - float(millis() - settleStarted) / SettleMs;
  if (left <= 0 || !swipeAllowed()) {
    finishSettling();
    return;
  }
  const int offset = settleTo + lroundf((settleFrom - settleTo) * left * left * left);
  if (offset == swipeOffset || !offset || abs(offset) >= W) return;
  swipeOffset = offset;
  present();
}
}  // namespace

void showCanvas() { present(); }
}  // namespace ui

using namespace ui;

void startDeck() {
  Serial.begin(115200);
  auto config = M5.config();
  config.internal_imu = false;
  config.internal_mic = config.internal_spk = true;
  M5.begin(config);
  startTlsMemory();
  M5.Display.setRotation(1);
  loadSettings();
  for (M5Canvas* page : {&canvas, &shown}) {
    page->setColorDepth(16);
    page->setPsram(true);
    page->createSprite(W, H);
  }
  neighborPixels = static_cast<uint16_t*>(heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  paintInto(pixelsOf(canvas));
  hits.reserve(48);
  startArtwork();
  startPictures();
  startNetwork();
  startSpotify();
  startVoice();
  startUpdater();
  render();
  // Restarts the CoreS3 if the display loop ever freezes for 5 seconds.
  enableLoopWDT();
  Serial.println("MEDIADECK 320x240");
}

void updateDeck() {
#ifdef MEDIADECK_DIAGNOSTICS
  // The longest pause between passes since the last STATE, which is how long touches can wait.
  static uint32_t passed = millis();
  longestPass = std::max(longestPass, uint32_t(millis() - passed));
  passed = millis();
#endif
  M5.update();
  pollSerial();
  if (workerStalled()) ESP.restart();
  updateKeepHealthy();
  const auto detail = M5.Touch.getDetail();
  Touch touch{detail.isPressed(), detail.wasPressed(), detail.wasReleased(), detail.x,
              detail.y,           detail.base_x,       detail.base_y};
#ifdef MEDIADECK_DIAGNOSTICS
  if (simulating) {
    touch = simulated;
    simulated.began = false;
    simulating = simulated.down;
  }
#endif
  handleTouch(touch);
  settle();
  bool changed = takeNewPicture();
  if (takeNewArtwork()) changed = true;
  if (const auto currentVoice = voiceStatus(); currentVoice != lastVoiceStatus) {
    lastVoiceStatus = currentVoice;
    changed |= searchShowing();
  }
  if (String transcript = voiceTakeText(); !transcript.isEmpty() && searchVoice && searchShowing()) {
    searchVoice = false;
    submitSearch(std::move(transcript));
    changed = true;
  }
  if (auto next = nextFrame()) {
    model = std::move(next);
    changed = true;
  }
  if (auto next = nextSpotifyFrame()) {
    spotify = std::move(next);
    if (searchShowing() && spotify->page == SpotifyPage::Search && spotify->searchQuery == searchText) {
      searchBusy = spotify->searching;
    }
    changed = true;
  }
  if (const auto result = spotifyResult(); result != SpotifyResult::None) {
    if (spotifyStarting && result == SpotifyResult::Success) {
      spotifyTab = SpotifyPage::NowPlaying;
      searchBusy = false;
    }
    spotifyStarting = spotifyPending = false;
    lastSpotifyResult = result;
    if (result == SpotifyResult::Saved) {
      showToast("Added to Liked Songs", Green, 1800);
      playChime(Chime::Saved);
    }
    if (result == SpotifyResult::Removed) showToast("Removed from Liked Songs", Green, 1800);
    if (result == SpotifyResult::Failed) {
      const SpotifyProblem problem = spotifyProblem();
      // Pages already explain a missing device with their own Choose a device prompt.
      if (!(problem.reason == SpotifyFailure::NoDevice && spotify && spotify->status == SpotifyStatus::ChooseDevice)) {
        showToast(spotifyProblemText(problem), Gold, problem.retry.started() ? 3500 : 2500);
        playChime(Chime::Trouble);
      }
    }
    controlFinished(true, result != SpotifyResult::Failed);
    changed = true;
  }
  if (const auto result = commandResult(); result != CommandResult::None) {
    pending = false;
    if (result != CommandResult::Done) {
      showToast(commandProblemText(result));
      playChime(Chime::Trouble);
    }
    controlFinished(false, result == CommandResult::Done);
    changed = true;
  }
  if (changed) applyExpected();
  if (changed || connectionStatus() != lastConnection || spotifyOutputs() != lastOutputs || millis() - drawn >= 1000 ||
      animating()) {
    lastConnection = connectionStatus();
    render();
  }
  ChimeCues::View cues;
  cues.now = millis();
  cues.asleep = displayAsleep;
  cues.touched = touch.down || touch.began;
  cues.online = connected();
  cues.receiver = !devices.empty();
  cues.output = lastOutputs == SpotifyOutputs::Available;
  cues.noOutputs = lastOutputs == SpotifyOutputs::Empty;
  playChime(chimeCues.next(cues));
  updateChimes();
  delay(displayAsleep ? 40 : 4);
}

void sendDisplayStatus() {
  Serial.printf("OK STATUS %u %u %u %u %s\n", unsigned(connectionStatus()), model ? unsigned(model->players.size()) : 0,
                unsigned(selected), 1u, devices.empty() ? "" : devices[selected]->id.c_str());
}

// Why the CoreS3 last started. "watchdog" and "crash" point to a problem.
const char* resetReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power";
    case ESP_RST_SW: return "restart";
    case ESP_RST_PANIC: return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_USB: return "usb";
    default: return "other";
  }
}

void sendDisplayState() {
  JsonDocument data;
  data["connected"] = connected();
  data["brightness"] = brightness;
  data["standby"] = displayAsleep;
  data["uptime_s"] = uint32_t(esp_timer_get_time() / 1000000);
  data["reset"] = resetReason();
  auto heap = data["heap"].to<JsonObject>();
  heap["internal_free"] = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  heap["internal_block"] = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  heap["internal_min"] = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  heap["psram_free"] = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  auto firmware = data["firmware"].to<JsonObject>();
  firmware["version"] = MEDIADECK_VERSION;
  const esp_partition_t* running = esp_ota_get_running_partition();
  esp_ota_img_states_t image;
  firmware["slot"] = running ? running->label : "";
  if (running && esp_ota_get_state_partition(running, &image) == ESP_OK) {
    firmware["state"] = image == ESP_OTA_IMG_PENDING_VERIFY ? "on probation" :
                        image == ESP_OTA_IMG_VALID          ? "valid" :
                                                              "other";
  }
  if (spotify) {
    auto info = data["spotify_api"].to<JsonObject>();
    info["http"] = spotify->httpStatus;
    info["page"] = static_cast<unsigned>(spotify->page);
    if (const uint32_t wait = spotify->retry.left(millis())) info["retry_ms"] = wait;
#ifdef MEDIADECK_DIAGNOSTICS
    info["message"] = spotify->apiError;
#endif
  }
#ifdef MEDIADECK_DIAGNOSTICS
  data["longest_pass_ms"] = longestPass;
  data["picture_ms"] = pictureMs();
  data["draw_us"] = drawMicros;
  data["show_us"] = showMicros;
  longestPass = 0;
  if (searchShowing()) {
    auto info = data["search"].to<JsonObject>();
    info["scroll"] = searchScroll;
    info["voice"] = static_cast<unsigned>(voiceStatus());
    const auto levels = voiceLevels();
    info["voice_windows"] = levels.loudWindows;
    info["voice_peak_rms"] = levels.peakRms;
    if (spotify && spotify->page == SpotifyPage::Search) {
      info["count"] = spotify->items.size();
      info["busy"] = searchBusy;
      info["http"] = spotify->searchStatus;
      if (const uint32_t wait = spotify->retry.left(millis())) info["retry_ms"] = wait;
      auto types = info["types"].to<JsonArray>();
      for (const auto& item : spotify->items) types.add(item.type);
    }
  }
  if (spotify) {
    auto playback = data["spotify"].to<JsonObject>();
    playback["track"] = spotify->trackUri;
    playback["device"] = spotify->player.name;
    playback["state"] = nameOf(spotify->player.state);
    playback["position"] = spotify->player.position;
    playback["duration"] = spotify->player.duration;
    playback["controls"] = spotify->player.controls;
    playback["http"] = spotify->controlStatus;
    if (spotify->savedKnown) playback["saved"] = spotify->saved;
    playback["result"] = static_cast<unsigned>(lastSpotifyResult);
  }
#endif
  auto players = data["players"].to<JsonArray>();
  for (const Player* player : devices) {
    auto entry = players.add<JsonObject>();
    entry["name"] = player->name;
    entry["kind"] = nameOf(player->kind);
    entry["state"] = nameOf(player->state);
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
// Moves a simulated finger through the same code as a real one, or lifts it.
void simulateDisplayTouch(bool down, int x, int y) {
  if (!down && !simulating) return;
  if (!simulating) {
    simulated = {true, true, false, x, y, x, y};
  } else if (down) {
    simulated.x = x;
    simulated.y = y;
  } else {
    simulated.down = false;
    simulated.ended = true;
  }
  simulating = true;
}
void simulateDisplayChime(int chime) { playChime(Chime(std::clamp(chime, 0, int(Chime::Trouble)))); }
void simulateDisplayDemo(int count) {
  demoPlayers.clear();
  // Together they cover seeking, long titles, other scripts, sources, and muting.
  constexpr const char* samples[][4] = {
      {"Kitchen Speaker", "Demo track", "Placeholder receiver", ""},
      {"Living Room TV", "Группа крови на рукаве, мой порядковый номер на рукаве", "Кино", "YouTube Music"},
      {"Office Display", "夜に駆ける (Racing into the Night)", "YOASOBI · 요아소비", "Radio"}};
  for (int i = 0; i < std::clamp(count, 0, 3); ++i) {
    Player p;
    p.id = String("demo-") + i;
    p.name = samples[i][0];
    p.kind = PlayerKind::Upnp;
    p.state = i == 2 ? PlayerState::Live : PlayerState::Paused;
    p.title = samples[i][1];
    p.detail = samples[i][2];
    p.source = samples[i][3];
    p.muted = i == 1;
    p.controls = Play | Volume | Mute | (i ? 0 : Seek | Previous | Next | Like);
    p.duration = i ? -1 : 245;
    p.position = i ? -1 : 80;
    p.volume = 30;
    demoPlayers.push_back(p);
  }
  render();
}

void sendDisplayFrame() {
  Serial.println("OK FRAME RGB565LE 320 240");
  uint16_t row[W];
  for (int y = 0; y < H; ++y) {
    // During a swipe the panel holds parts of two pages.
    const auto at = [y](int x) -> uint16_t {
      const uint16_t* page = pixelsOf(swipeOffset ? canvas : shown);
      const int from = x - swipeOffset;
      if (from < 0 || from >= W) return __builtin_bswap16(neighborPixels[y * W + (from + W) % W]);
      return __builtin_bswap16(page[y * W + from]);
    };
    for (int x = 0; x < W; ++x) row[x] = at(x);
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
