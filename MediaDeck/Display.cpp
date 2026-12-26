#include "Ui.h"
#include "Chimes.h"
#include "Lan.h"
#include "LocalArt.h"
#include "Pictures.h"
#include "Updater.h"
#include "Version.h"

#include <ArduinoJson.h>
#include <algorithm>
#include <cmath>
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>

namespace ui {
std::unique_ptr<Frame> model;
std::unique_ptr<SpotifyFrame> spotify;
std::vector<const Player*> devices;
size_t selected = 0;
bool pending = false, spotifyPending = false, spotifyStarting = false;
bool showingSpotify = false, showingSettings = false;
SpotifyPage spotifyTab = SpotifyPage::NowPlaying;
String openSpotifyLink;
uint32_t volumeOpenUntil = 0;
String searchText, searchDraft;
bool searchEditing = false, searchBusy = false, searchVoice = false;
Keyboard searchKeys;
bool searchFromHome = false;
int searchScroll = 0;

namespace {
PlaybackStandby standby;
ChimeCues chimeCues;
bool displayAsleep = false, wakingTouch = false;
SpotifyOutputs lastOutputs = SpotifyOutputs::Unknown;
bool searchDragging = false, searchDragged = false;
// A horizontal drag on the main screen: the page follows the finger and reveals the next receiver.
M5Canvas stage(&M5.Display);
bool stageReady = false, swipeTracking = false;
int swipeOffset = 0;
int searchDragStart = 0, searchDragOrigin = 0;
VoiceStatus lastVoiceStatus = VoiceStatus::Idle;
String focus;
uint32_t drawn = 0;
#ifdef MEDIADECK_DIAGNOSTICS
uint32_t longestPass = 0;
#endif
SpotifyResult lastSpotifyResult = SpotifyResult::None;

// A short status pill when Spotify-backed controls on the main screen are waiting on Spotify.
void spotifyNotice(const SpotifyFrame& view) {
  if (view.status == SpotifyStatus::Ready || view.status == SpotifyStatus::Loading) return;
  String note = spotifyNote(view.status);
  const int32_t wait = view.retryAt ? int32_t(view.retryAt - millis()) : 0;
  if (wait > 0) note += " " + timeText((wait + 999) / 1000);
  const int width = std::min(279, int(textWidth(note, &fonts::DejaVu12)) + 14);
  glass(11, 39, width, 26, 8);
  text(note, 18, 44, 265, &fonts::DejaVu12, Gold);
}
Connection lastConnection = Connection::Setup;

int priority(const Player& p) {
  if (p.state == "playing" || p.state == "live") return 0;
  if (p.state == "buffering") return 1;
  if (p.active()) return 2;
  if (p.controls & (Volume | Mute)) return 3;
  return 4;
}

bool playing(const Player& player) {
  return player.state == "playing" || player.state == "live" || player.state == "buffering";
}

// Draws the page dots and the name of the receiver the drag reveals.
void drawSwipe(int offset) {
  stage.fillScreen(Base);
  canvas.pushSprite(&stage, offset, 0);
  const size_t count = devices.size();
  const size_t next = (selected + count + (offset < 0 ? 1 : -1)) % count;
  const int strip = abs(offset);
  const int left = offset < 0 ? W - strip : 0;
  stage.setFont(label());
  stage.setTextColor(Ice);
  stage.setTextDatum(middle_center);
  if (strip > 40) {
    stage.drawString(fitText(devices[next]->name, strip - 16, label()), left + strip / 2, H / 2 - 12);
    const int cx = left + strip / 2, cy = H / 2 + 14, d = offset < 0 ? 1 : -1;
    stage.drawWideLine(cx - 3 * d, cy - 6, cx + 3 * d, cy, 1.2f, Ice);
    stage.drawWideLine(cx + 3 * d, cy, cx - 3 * d, cy + 6, 1.2f, Ice);
  }
  stage.setTextDatum(top_left);
  // One dot per receiver, the current one highlighted and the target outlined.
  const int spacing = 12, first = W / 2 - int(count - 1) * spacing / 2;
  stage.fillSmoothRoundRect(first - 12, H - 19, int(count - 1) * spacing + 24, 14, 7, Panel);
  for (size_t i = 0; i < count; ++i) {
    const int x = first + int(i) * spacing;
    if (i == selected) stage.fillSmoothCircle(x, H - 12, 3, White);
    else if (i == next && strip >= 44) stage.fillSmoothCircle(x, H - 12, 3, Ice);
    else stage.fillSmoothCircle(x, H - 12, 2, Dim);
  }
}

void present() {
  if (stageReady && swipeOffset) {
    drawSwipe(swipeOffset);
    stage.pushSprite(0, 0);
  } else {
    canvas.pushSprite(0, 0);
  }
}

bool swipeAllowed() {
  return !displayAsleep && !showingSettings && !showingSpotify && devices.size() >= 2 && connected();
}

#ifdef MEDIADECK_DIAGNOSTICS
// Placeholder receivers for testing the switcher without more hardware (USB DEMO command).
std::vector<Player> demoPlayers;
#endif

void render() {
  hits.clear();
  devices.clear();
  if (model) for (const Player& p : model->players) {
    if (p.state != "offline" && (p.active() || p.controls)) {
      devices.push_back(&p);
    }
  }
#ifdef MEDIADECK_DIAGNOSTICS
  for (const Player& p : demoPlayers) devices.push_back(&p);
#endif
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
  const bool usingSearch = searchShowing() && (voiceBusy() || searchEditing || searchBusy);
  const uint32_t now = millis();
  const bool spotifyFresh = spotify && spotify->status == SpotifyStatus::Ready &&
                            spotify->sampled && now - spotify->sampled < 14000;
  const bool localPlaying = std::any_of(devices.begin(), devices.end(),
                                        [](const Player* p) { return playing(*p); });
  const bool spotifyPlaying = spotifyFresh && playing(spotify->player);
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
    present();
    drawn = millis();
    return;
  }
  const Player* renderer = spotifyRenderer();
  if (showingSpotify) {
    spotifyView(renderer);
    drawToast();
    present();
    drawn = millis();
    return;
  }

  const Player* playback = local;
  if (local && localSpotify && local == renderer && !spotify->player.title.isEmpty() &&
      (local->title.isEmpty() || sameSpotifyTrack(*local, spotify->player))) {
    playback = &spotify->player;
  }
  const Player* volumePlayer = local && (local->controls & (Volume | Mute)) ? local : playback;
  if (volumePlayer && !(volumePlayer->controls & (Volume | Mute))) volumePlayer = nullptr;
  const bool volumeOpen = volumePlayer && int32_t(volumeOpenUntil - millis()) > 0;
  if (!local) empty();
  else full(*local, *playback, volumeOpen ? volumePlayer : nullptr);
  topBar(local, volumePlayer, volumeOpen);
  settingsShortcut();
  searchShortcut();

  if (spotify && playback == &spotify->player) spotifyNotice(*spotify);
  if (!drawToast(143) && !devices.empty() && !connected()) {
    const char* message = connectionStatus() == Connection::Wifi ? "Wi-Fi disconnected" : "Network unavailable";
    canvas.fillSmoothRoundRect(72, 143, 176, 26, 9, Button);
    center(message, 160, 149, label(), Gold);
  }
  present();
  drawn = millis();
}

void changeDevice(int direction) {
  if (devices.size() < 2 || !connected()) return;
  const size_t count = devices.size();
  focus = devices[(selected + count + direction) % count]->id;
  volumeOpenUntil = 0;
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
      if (action == Local::VolumeToggle) {
        volumeOpenUntil = int32_t(volumeOpenUntil - millis()) > 0 ? 0 : millis() + VolumeOpenMs;
      } else if (settingsLocal(action)) {
        settingsAction(action, index, x);
      } else if ((action == Local::SearchOpen && !spotifyPending) || action == Local::SearchBack ||
                 action == Local::SearchEdit ||
                 action == Local::SearchMic || action == Local::SearchKey ||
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
        else if (spotify && spotify->spotifyLink.startsWith("https://open.spotify.com/")) {
          openSpotifyLink = spotify->spotifyLink;
        }
      } else if (action == Local::SpotifyItem && spotify && !spotifyPending &&
                 !searchBusy && index >= 0 && size_t(index) < spotify->items.size()) {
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
    } else if (hit.player->kind == "spotify" ? controlOnline(*hit.player) : connected()) {
      int value = hit.value;
      if (hit.control == Seek) {
        value = lroundf(hit.player->duration * std::clamp(float(x - ProgressLeft) / ProgressWidth, 0.0f, 1.0f));
      }
      // Each volume or mute tap keeps the popover open a little longer.
      if (hit.control == Volume || hit.control == Mute) volumeOpenUntil = millis() + VolumeOpenMs;
      if (sendControl(*hit.player, hit.control, value)) render();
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
}  // namespace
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
  loadUi();
  stage.setColorDepth(16);
  stage.setPsram(true);
  stageReady = stage.createSprite(W, H) != nullptr;
  startArtwork();
  startPictures();
  startNetwork();
  startSpotify();
  startVoice();
  startUpdater();
  render();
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
  updateKeepHealthy();
  const auto touch = M5.Touch.getDetail();
  if (touch.isPressed()) standby.reset();
  if (touch.wasPressed()) {
    wakingTouch = displayAsleep;
    if (wakingTouch) render();
    else adjustingBrightness = showingSettings && brightnessHit(touch.x, touch.y);
    searchDragging = !wakingTouch && searchShowing() && !searchEditing && !voiceBusy() && touch.y >= SearchTop;
    searchDragged = false;
    searchDragStart = touch.y;
    searchDragOrigin = searchScroll;
    swipeTracking = !wakingTouch && !adjustingBrightness && !searchDragging && swipeAllowed();
    swipeOffset = 0;
  }
  if (swipeTracking && touch.isPressed() && !touch.wasPressed()) {
    const int dx = touch.x - touch.base_x, dy = touch.y - touch.base_y;
    // Start following once the drag is clearly horizontal, then track the finger.
    const int offset = swipeOffset || (abs(dx) > 12 && abs(dx) > abs(dy) * 3 / 2) ? std::clamp(dx, -W + 40, W - 40) : 0;
    if (offset != swipeOffset && swipeAllowed()) {
      swipeOffset = offset;
      present();
    }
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
  } else if (searchDragging) {
    const int distance = searchDragStart - touch.y;
    searchDragged |= abs(distance) > 8;
    if (searchDragged) {
      const int previous = searchScroll;
      scrollSearch(searchDragOrigin, distance);
      if (searchScroll != previous) render();
    } else if (touch.wasReleased()) gesture(touch.base_x, touch.base_y, touch.x, touch.y);
    if (touch.wasReleased()) searchDragging = false;
  } else if (touch.wasReleased()) {
    const bool dragged = swipeOffset != 0;
    swipeTracking = false;
    swipeOffset = 0;
    gesture(touch.base_x, touch.base_y, touch.x, touch.y);
    // A short drag springs back.
    if (dragged) render();
  }
  bool changed = takeNewPicture();
  if (const auto currentVoice = voiceStatus(); currentVoice != lastVoiceStatus) {
    lastVoiceStatus = currentVoice;
    changed = searchShowing();
  }
  if (String transcript = voiceTakeText(); !transcript.isEmpty() && searchVoice && searchShowing()) {
    searchVoice = false;
    submitSearch(std::move(transcript));
    changed = true;
  }
  if (Frame* next = nextFrame()) {
    model.reset(next);
    changed = true;
  }
  if (SpotifyFrame* next = nextSpotifyFrame()) {
    spotify.reset(next);
    if (searchShowing() && next->page == SpotifyPage::Search && next->searchQuery == searchText) {
      searchBusy = next->searching;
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
        showToast(spotifyProblemText(problem), Gold, problem.retryAt ? 3500 : 2500);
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
  if (changed || connectionStatus() != lastConnection || spotifyOutputs() != lastOutputs || millis() - drawn >= 1000) {
    lastConnection = connectionStatus();
    render();
  }
  ChimeCues::View cues;
  cues.now = millis();
  cues.asleep = displayAsleep;
  cues.touched = touch.isPressed() || touch.wasPressed();
  cues.online = connected();
  cues.receiver = !devices.empty();
  cues.output = lastOutputs == SpotifyOutputs::Available;
  cues.noOutputs = lastOutputs == SpotifyOutputs::Empty;
  playChime(chimeCues.next(cues));
  updateChimes();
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
    firmware["state"] = image == ESP_OTA_IMG_PENDING_VERIFY ? "on probation" : image == ESP_OTA_IMG_VALID ? "valid" : "other";
  }
  if (spotify) {
    auto info = data["spotify_api"].to<JsonObject>();
    info["http"] = spotify->httpStatus;
    info["page"] = static_cast<unsigned>(spotify->page);
    if (spotify->retryAt && int32_t(spotify->retryAt - millis()) > 0) {
      info["retry_ms"] = spotify->retryAt - millis();
    }
#ifdef MEDIADECK_DIAGNOSTICS
    info["message"] = spotify->apiError;
#endif
  }
#ifdef MEDIADECK_DIAGNOSTICS
  data["longest_pass_ms"] = longestPass;
  data["picture_ms"] = pictureMs();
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
      if (spotify->retryAt && int32_t(spotify->retryAt - millis()) > 0) {
        info["retry_ms"] = spotify->retryAt - millis();
      }
      auto types = info["types"].to<JsonArray>();
      for (const auto& item : spotify->items) types.add(item.type);
    }
  }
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
    playback["result"] = static_cast<unsigned>(lastSpotifyResult);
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
void simulateDisplayChime(int chime) { playChime(Chime(std::clamp(chime, 0, int(Chime::Trouble)))); }
void simulateDisplayDemo(int count) {
  demoPlayers.clear();
  constexpr const char* names[] = {"Kitchen Speaker", "Living Room TV", "Office Display"};
  for (int i = 0; i < std::clamp(count, 0, 3); ++i) {
    Player p;
    p.id = String("demo-") + i;
    p.name = names[i];
    p.kind = "upnp";
    p.state = "paused";
    p.title = "Demo track " + String(i + 1);
    p.detail = "Placeholder receiver";
    p.controls = Play | Volume;
    p.volume = 30;
    demoPlayers.push_back(p);
  }
  render();
}

void simulateDisplayHold(int offset) {
  swipeOffset = swipeAllowed() ? std::clamp(offset, -W + 40, W - 40) : 0;
  present();
}
void simulateDisplayDrag(int startY, int endY) {
  if (!searchShowing() || searchEditing || voiceBusy() || startY < SearchTop) return;
  scrollSearch(searchScroll, startY - endY);
  render();
}

void sendDisplayFrame() {
  Serial.println("OK FRAME RGB565LE 320 240");
  uint16_t row[W];
  for (int y = 0; y < H; ++y) {
    M5Canvas& source = stageReady && swipeOffset ? stage : canvas;
    for (int x = 0; x < W; ++x) row[x] = source.readPixel(x, y);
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
