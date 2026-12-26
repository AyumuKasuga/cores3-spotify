// Settings: a home list that opens Brightness, Wi-Fi, Screen standby, Sounds, Accounts, and Software.
#include "Ui.h"
#include "Chimes.h"
#include "Updater.h"
#include "Version.h"

#include <Preferences.h>
#include <WiFi.h>
#include <algorithm>
#include <esp_heap_caps.h>

namespace ui {
namespace {
constexpr int MinimumBrightness = 5, DefaultBrightness = 57, MaximumBrightness = 100;
constexpr int BrightnessLeft = 60, BrightnessRight = 260, BrightnessY = 134;
constexpr int BrightnessHitTop = 108, BrightnessHitBottom = 160;
constexpr int ScanRows = 4;
constexpr uint32_t ConfirmMs = 4000;
constexpr uint16_t StandbyMinutes[] = {15, 30, 60, 120, 0};
constexpr const char* StandbyNames[] = {"15 minutes", "30 minutes", "1 hour", "2 hours", "Never"};
constexpr uint8_t SoundLevels[] = {0, 18, 28, 45};
constexpr const char* SoundNames[] = {"Off", "Soft", "Gentle", "Clear"};

Preferences displayPreferences;
bool brightnessSaveFailed = false;
int savedBrightness = DefaultBrightness;
SettingsScreen screen = SettingsScreen::Home;
// The account summary reads storage, so it refreshes when a page opens instead of every frame.
SpotifyAccount account;
bool voiceKey = false;
// A destructive button asks for a second tap within a few seconds.
Local confirming = Local::None;
int confirmingIndex = -1;
Countdown confirmFor;
// Wi-Fi setup.
int scanOffset = 0;
WifiSighting chosen;
String password;
Keyboard passwordKeys;
bool joinSent = false;

void applyBrightness() { M5.Display.setBrightness((brightness * 255 + 50) / 100); }

bool setBrightness(int value) {
  if (value == brightness) return false;
  brightness = value;
  applyBrightness();
  return true;
}

void refreshAccounts() {
  account = spotifyAccount();
  voiceKey = voiceKeySaved();
}

bool confirmed(Local action, int index) {
  if (confirming == action && confirmingIndex == index && confirmFor.left(millis())) {
    confirming = Local::None;
    return true;
  }
  confirming = action;
  confirmingIndex = index;
  confirmFor.start(millis(), ConfirmMs);
  return false;
}

bool confirmPending(Local action, int index = 0) {
  return confirming == action && confirmingIndex == index && confirmFor.left(millis());
}

SettingsScreen parent() {
  if (screen == SettingsScreen::WifiScan) return SettingsScreen::Wifi;
  if (screen == SettingsScreen::WifiPassword) return SettingsScreen::WifiScan;
  return SettingsScreen::Home;
}

void header(const char* title, const char* action = nullptr, Local local = Local::None) {
  pageHeader(title, screen == SettingsScreen::Home ? Local::CloseSettings : Local::SettingsPage, int(parent()));
  if (action) button(232, 6, 76, 32, action, Button, White, local, 0, 6);
}

void smallButton(int x, int y, int width, const char* name, Local action, int index) {
  const bool asking = confirmPending(action, index);
  button(x, y, width, 28, asking ? "Confirm" : name, asking ? Gold : Button, asking ? Base : White, action, index);
}

// A choice in a list, with a check mark on the current one.
void choice(int y, int height, const char* name, bool active, Local action, int index) {
  card(Margin, y, ContentWidth, height, active ? Button : Panel);
  text(name, Margin + 14, middle(Body, y + height / 2), 220, Body, White);
  if (active) icon(Icon::Check, 288, y + height / 2, Ice);
  localHit(Margin, y, ContentWidth, height + 3, action, index, {Margin, y, ContentWidth, height, 10});
}

String standbyName() {
  for (size_t i = 0; i < std::size(StandbyMinutes); ++i) {
    if (uint32_t(StandbyMinutes[i]) * 60000 == idleTimeout) return StandbyNames[i];
  }
  return String(idleTimeout / 60000) + " minutes";
}

String soundName() {
  for (size_t i = 0; i < std::size(SoundLevels); ++i) {
    if (SoundLevels[i] == chimeVolume) return SoundNames[i];
  }
  return String(chimeVolume) + "%";
}

// Two columns of large tiles, so that every page is one easy tap away without scrolling.
void homePage() {
  header("Settings");
  const WifiState wifi = wifiState();
  const bool update = updateStatus().phase == UpdatePhase::Available;
  const struct {
    Icon shape;
    const char* name;
    String value;
    SettingsScreen target;
  } tiles[] = {
      {Icon::Sun, "Brightness", String(brightness) + "%", SettingsScreen::Brightness},
      {Icon::Wifi, "Wi-Fi",
       !wifi.ssid.isEmpty() ? wifi.ssid :
       wifi.saved.empty()   ? "Set up" :
                              "Not connected",
       SettingsScreen::Wifi},
      {Icon::Moon, "Standby", standbyName(), SettingsScreen::Standby},
      {Icon::Bell, "Sounds", soundName(), SettingsScreen::Sounds},
      {Icon::Person, "Accounts", account.linked ? "Spotify linked" : "Not linked", SettingsScreen::Accounts},
      {Icon::Download, "Software", update ? "Update ready" : MEDIADECK_VERSION, SettingsScreen::Software},
  };
  constexpr int width = 145, height = 58, gap = 6;
  for (int i = 0; i < int(std::size(tiles)); ++i) {
    const int x = Margin + i % 2 * (width + gap), y = ListTop + i / 2 * (height + gap);
    const auto& tile = tiles[i];
    card(x, y, width, height);
    icon(tile.shape, x + 23, y + height / 2, Ice);
    text(tile.name, x + 44, y + 27, width - 50, Body, White);
    text(tile.value, x + 44, y + 44, width - 50, Caption,
         tile.target == SettingsScreen::Software && update ? Gold : Muted);
    localHit(x, y, width + gap, height + gap, Local::SettingsPage, int(tile.target), {x, y, width, height, 10});
  }
}

void brightnessPage() {
  header("Brightness");
  card(Margin, ListTop, ContentWidth, 124);
  center(String(brightness) + "%", 160, 94, Title, White);
  icon(Icon::SunSmall, 36, BrightnessY, Muted);
  icon(Icon::Sun, 285, BrightnessY, Muted);
  const float width = BrightnessRight - BrightnessLeft;
  const float fraction = float(brightness - MinimumBrightness) / (MaximumBrightness - MinimumBrightness);
  progressBar(BrightnessLeft, BrightnessY, width, fraction, 6, Ice);
  circle(BrightnessLeft + width * fraction, BrightnessY, 11, White);

  constexpr const char* names[] = {"Dim", "Default", "Max"};
  constexpr int presets[] = {20, DefaultBrightness, MaximumBrightness};
  for (int i = 0; i < 3; ++i) {
    const bool active = brightness == presets[i];
    button(Margin + i * 100, 180, 96, 40, names[i], active ? Ice : Button, active ? Base : White,
           Local::BrightnessPreset, presets[i], 2);
  }
  if (brightnessSaveFailed) center("Brightness could not be saved", 160, 234, Caption, Gold);
}

void wifiPage() {
  header("Wi-Fi", "Add", Local::WifiAdd);
  const WifiState wifi = wifiState();
  if (wifi.saved.empty()) {
    notice(Icon::Wifi, "No saved networks", "Tap Add to choose one");
    return;
  }
  constexpr int pitch = 38, height = 35;
  for (size_t i = 0; i < wifi.saved.size() && i < MaxWifiNetworks; ++i) {
    const int y = ListTop + int(i) * pitch;
    const bool current = wifi.saved[i] == wifi.ssid;
    card(Margin, y, ContentWidth, height, Panel);
    if (current) {
      signalBars(24, y + 24, wifiRssi());
      text(wifi.saved[i], 48, y + 16, 170, Body, White);
      text("Connected", 48, y + 31, 170, Caption, Green);
    } else {
      text(wifi.saved[i], 24, middle(Body, y + height / 2), 190, Body, White);
    }
    smallButton(228, y + 4, 74, "Forget", Local::WifiForget, int(i));
  }
}

void lookingForNetworks(const char* message) { center(message, 160, middle(Body, 124), Body, Muted); }

void scanPage() {
  header("Networks", "Rescan", Local::WifiRescan);
  const WifiState wifi = wifiState();
  if (wifi.scan.empty()) {
    if (wifi.scanning) lookingForNetworks("Looking for networks");
    else notice(Icon::Wifi, "No networks found", "Tap Rescan to look again");
    return;
  }
  constexpr int pitch = 40, height = 37;
  scanOffset = std::clamp(scanOffset, 0, std::max(0, int(wifi.scan.size()) - 1) / ScanRows * ScanRows);
  for (int row = 0; row < ScanRows && scanOffset + row < int(wifi.scan.size()); ++row) {
    const auto& network = wifi.scan[scanOffset + row];
    const int y = ListTop + row * pitch;
    const bool saved = std::find(wifi.saved.begin(), wifi.saved.end(), network.ssid) != wifi.saved.end();
    card(Margin, y, ContentWidth, height);
    text(network.ssid, 24, saved ? y + 17 : middle(Body, y + height / 2), 215, Body, White);
    if (saved) text(network.ssid == wifi.ssid ? "Connected" : "Saved", 24, y + 32, 120, Caption, Green);
    if (network.secure) icon(Icon::Lock, 262, y + height / 2, Muted);
    signalBars(280, y + 26, network.rssi);
    localHit(Margin, y, ContentWidth, pitch, Local::WifiPick, scanOffset + row, {Margin, y, ContentWidth, height, 10});
  }
  pager(scanOffset > 0, scanOffset + ScanRows < int(wifi.scan.size()), Local::WifiPage, ScanRows);
  if (wifi.scanning) center("Scanning", 160, middle(Caption, 223), Caption, Muted);
}

void passwordPage() {
  const WifiState wifi = wifiState();
  if (joinSent && wifi.join == WifiJoin::Joining) {
    notice(Icon::Wifi, chosen.ssid, "Connecting");
    return;
  }
  backButton(Local::SettingsPage, int(SettingsScreen::WifiScan));
  shape(44, 4, 264, 36, 18, Panel);
  inputText(password, "Password for " + chosen.ssid, 60, HeaderMiddle, 234);
  drawKeyboard(passwordKeys, "Join", Local::WifiKey, Local::WifiJoin,
               validWifi(chosen.ssid, password) && (!chosen.secure || !password.isEmpty()));
}

void standbyPage() {
  header("Screen standby");
  text("Turns off when nothing has played for", Margin + 2, 58, 294, Caption, Muted);
  for (size_t i = 0; i < std::size(StandbyMinutes); ++i) {
    choice(67 + int(i) * 34, 31, StandbyNames[i], uint32_t(StandbyMinutes[i]) * 60000 == idleTimeout,
           Local::StandbyChoice, int(i));
  }
}

void soundsPage() {
  header("Sounds");
  text("Short chimes for players and Wi-Fi", Margin + 2, 58, 294, Caption, Muted);
  for (size_t i = 0; i < std::size(SoundLevels); ++i) {
    choice(68 + int(i) * 42, 39, SoundNames[i], SoundLevels[i] == chimeVolume, Local::SoundChoice, int(i));
  }
}

void accountsPage() {
  header("Accounts");
  card(Margin, ListTop, ContentWidth, 100);
  text("Spotify", 26, 72, 160, Body, White);
  text(account.linked ? "Linked" : "Link it from a computer over USB", 26, 90, 270, Caption,
       account.linked ? Green : Muted);
  if (account.linked) smallButton(204, 60, 92, "Unlink", Local::SpotifyUnlink, 0);
  fill(26, 102, 268, 1, Button);
  const bool output = !account.output.isEmpty();
  text("Default output", 26, 120, 160, Caption, White);
  text(output ? account.output : String("Choose one on the Devices page"), 26, 137, output ? 170 : 270, Caption, Muted);
  if (output) smallButton(204, 111, 92, "Clear", Local::SpotifyClearOutput, 0);

  card(Margin, 154, ContentWidth, 58);
  text("Voice search", 26, 178, 160, Body, White);
  text(voiceKey ? "Groq key saved" : "Add a Groq key from a computer over USB", 26, 196, voiceKey ? 170 : 270, Caption,
       voiceKey ? Green : Muted);
  if (voiceKey) smallButton(204, 169, 92, "Forget key", Local::VoiceForget, 0);
}

void softwarePage() {
  header("Software");
  card(Margin, ListTop, ContentWidth, 84);
  const WifiState wifi = wifiState();
  const String rows[][2] = {
      {"Version", MEDIADECK_VERSION},
      {"Network address", wifi.ip.isEmpty() ? String("Offline") : wifi.ip},
      {"Free memory", String(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024) + " KB"},
  };
  for (int i = 0; i < 3; ++i) {
    const int y = 70 + i * 25;
    text(rows[i][0], 26, y, 140, Caption, Muted);
    right(rows[i][1], 294, y, Caption, White, 150);
  }
  updatePanel();
}

void leaveSettings() {
  saveBrightness();
  showingSettings = false;
  confirming = Local::None;
}
}  // namespace

int brightness = DefaultBrightness;
uint32_t idleTimeout = PlaybackStandby::DefaultIdleTimeout;

void loadSettings() {
  if (displayPreferences.begin("mediadeck-ui", false)) {
    savedBrightness = displayPreferences.getUChar("brightness", DefaultBrightness);
    brightness = std::clamp(savedBrightness, MinimumBrightness, MaximumBrightness);
    idleTimeout = uint32_t(displayPreferences.getUShort("idle", 60)) * 60000;
    chimeVolume = std::min<int>(displayPreferences.getUChar("chimes", chimeVolume), 100);
  }
  applyBrightness();
}

void openSettings(SettingsScreen page) {
  showingSettings = true;
  screen = page;
  confirming = Local::None;
  refreshAccounts();
  if (page == SettingsScreen::WifiScan) {
    scanOffset = 0;
    wifiScan();
  }
  if (page == SettingsScreen::Software) updateOpened();
}

bool slideBrightness(int x) {
  const int width = BrightnessRight - BrightnessLeft;
  const int offset = std::clamp(x - BrightnessLeft, 0, width);
  return setBrightness(MinimumBrightness + (offset * (MaximumBrightness - MinimumBrightness) + width / 2) / width);
}

void saveBrightness() {
  brightnessSaveFailed =
      brightness != savedBrightness && displayPreferences.putUChar("brightness", brightness) != sizeof(uint8_t);
  if (!brightnessSaveFailed) savedBrightness = brightness;
}

bool brightnessHit(int x, int y) {
  return showingSettings && screen == SettingsScreen::Brightness && x >= 12 && x < 308 && y >= BrightnessHitTop &&
         y < BrightnessHitBottom;
}

void settingsView() {
  // Finish a Wi-Fi join started from the password page.
  if (joinSent) {
    const WifiState wifi = wifiState();
    if (wifi.join != WifiJoin::Joining) {
      joinSent = false;
      if (wifi.join == WifiJoin::Joined) {
        showToast("Connected to " + chosen.ssid, Green);
        screen = SettingsScreen::Wifi;
        password = "";
      } else {
        showToast(wifi.join == WifiJoin::WrongPassword ? "Wrong password" :
                  wifi.join == WifiJoin::NotFound      ? "Network not found" :
                                                         "Couldn't connect");
        if (!chosen.secure) screen = SettingsScreen::WifiScan;
      }
    }
  }
  switch (screen) {
    case SettingsScreen::Home: homePage(); break;
    case SettingsScreen::Brightness: brightnessPage(); break;
    case SettingsScreen::Wifi: wifiPage(); break;
    case SettingsScreen::WifiScan: scanPage(); break;
    case SettingsScreen::WifiPassword: passwordPage(); break;
    case SettingsScreen::Standby: standbyPage(); break;
    case SettingsScreen::Sounds: soundsPage(); break;
    case SettingsScreen::Accounts: accountsPage(); break;
    case SettingsScreen::Software: softwarePage(); break;
  }
  drawToast(screen == SettingsScreen::WifiPassword ? HeaderMiddle : 220);
}

void settingsAction(Local action, int index) {
  if (action != confirming) confirming = Local::None;
  switch (action) {
    case Local::OpenSettings: openSettings(SettingsScreen::Home); break;
    case Local::CloseSettings: leaveSettings(); break;
    case Local::SettingsPage:
      if (screen == SettingsScreen::Brightness) saveBrightness();
      // Going back to the scan list keeps its results instead of scanning again.
      if (SettingsScreen(index) == SettingsScreen::WifiScan && screen == SettingsScreen::WifiPassword) {
        screen = SettingsScreen::WifiScan;
      } else {
        openSettings(SettingsScreen(index));
      }
      break;
    case Local::BrightnessPreset:
      setBrightness(index);
      saveBrightness();
      break;
    case Local::WifiAdd: openSettings(SettingsScreen::WifiScan); break;
    case Local::WifiRescan: wifiScan(); break;
    case Local::WifiPage: scanOffset += index; break;
    case Local::WifiForget: {
      const WifiState wifi = wifiState();
      if (index >= 0 && size_t(index) < wifi.saved.size() && confirmed(action, index)) wifiForget(wifi.saved[index]);
      break;
    }
    case Local::WifiPick: {
      const WifiState wifi = wifiState();
      if (index < 0 || size_t(index) >= wifi.scan.size()) break;
      chosen = wifi.scan[index];
      password = "";
      passwordKeys = {};
      if (chosen.secure) {
        screen = SettingsScreen::WifiPassword;
      } else if (wifiJoin(chosen.ssid, "")) {
        joinSent = true;
        screen = SettingsScreen::WifiPassword;
      }
      break;
    }
    case Local::WifiKey: pressKey(passwordKeys, password, index, 64); break;
    case Local::WifiJoin: joinSent = wifiJoin(chosen.ssid, password); break;
    case Local::StandbyChoice:
      if (index >= 0 && size_t(index) < std::size(StandbyMinutes)) {
        idleTimeout = uint32_t(StandbyMinutes[index]) * 60000;
        if (displayPreferences.putUShort("idle", StandbyMinutes[index]) != sizeof(uint16_t)) {
          showToast("Couldn't save the setting");
        }
      }
      break;
    case Local::SoundChoice:
      if (index >= 0 && size_t(index) < std::size(SoundLevels)) {
        chimeVolume = SoundLevels[index];
        stopChimes();
        playChime(Chime::Found);  // Lets the new level be heard.
        if (displayPreferences.putUChar("chimes", chimeVolume) != sizeof(uint8_t)) {
          showToast("Couldn't save the setting");
        }
      }
      break;
    case Local::SpotifyClearOutput:
      if (spotifyForgetOutput()) account.output = "";
      break;
    case Local::SpotifyUnlink:
      if (confirmed(action, 0)) {
        if (forgetSpotifyLogin()) {
          // The Spotify task reads the account at startup, so restart into the unlinked state.
          clear(Base);
          center("Restarting", 160, middle(Heading, H / 2), Heading, White);
          showCanvas();
          delay(400);
          ESP.restart();
        }
        showToast("Couldn't unlink Spotify");
      }
      break;
    case Local::VoiceForget:
      if (confirmed(action, 0)) {
        if (!saveVoiceKey("FORGET")) showToast("Couldn't forget the key");
        refreshAccounts();
      }
      break;
    case Local::UpdateCheck:
    case Local::UpdateInstall: updateAction(action); break;
    default: break;
  }
}
}  // namespace ui
