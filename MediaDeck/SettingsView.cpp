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
constexpr int BrightnessLeft = 36, BrightnessRight = 284, BrightnessY = 130;
constexpr int BrightnessHitTop = 100, BrightnessHitBottom = 156;
constexpr int ListTop = 52, ListPitch = 37, HomePitch = 31, ScanRows = 4;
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
uint32_t confirmUntil = 0;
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
  if (confirming == action && confirmingIndex == index && int32_t(confirmUntil - millis()) > 0) {
    confirming = Local::None;
    return true;
  }
  confirming = action;
  confirmingIndex = index;
  confirmUntil = millis() + ConfirmMs;
  return false;
}

bool confirmPending(Local action, int index = 0) {
  return confirming == action && confirmingIndex == index && int32_t(confirmUntil - millis()) > 0;
}

SettingsScreen parent() {
  if (screen == SettingsScreen::WifiScan) return SettingsScreen::Wifi;
  if (screen == SettingsScreen::WifiPassword) return SettingsScreen::WifiScan;
  return SettingsScreen::Home;
}

void header(const char* title, const char* button = nullptr, Local action = Local::None) {
  backButton();
  localHit(0, 0, 60, 48, screen == SettingsScreen::Home ? Local::CloseSettings : Local::SettingsPage, int(parent()));
  text(title, 66, 12, button ? 160 : 228, headline(), White);
  if (button) {
    canvas.fillSmoothRoundRect(232, 8, 76, 32, 10, Button);
    center(button, 270, 17, &fonts::DejaVu12, Ice);
    localHit(226, 0, 94, 46, action);
  }
}

void chevron(int x, int y) {
  stroke(x, y - 5, x + 5, y, Dim, 1.1f);
  stroke(x + 5, y, x, y + 5, Dim, 1.1f);
}

void smallButton(int x, int y, int width, const char* name, Local action, int index, bool warning = false) {
  const bool asking = confirmPending(action, index);
  canvas.fillSmoothRoundRect(x, y, width, 26, 8, asking ? Gold : Button);
  center(asking ? "Confirm" : name, x + width / 2, y + 7, &fonts::DejaVu12, asking ? Base : warning ? Gold : Ice);
  localHit(x - 4, y - 4, width + 8, 34, action, index);
}

void lock(int x, int y, uint32_t color) {
  canvas.fillSmoothRoundRect(x - 5, y - 1, 10, 8, 2, color);
  stroke(x - 3, y - 1, x - 3, y - 4, color, 1);
  stroke(x + 3, y - 1, x + 3, y - 4, color, 1);
  stroke(x - 3, y - 4, x, y - 6, color, 1);
  stroke(x + 3, y - 4, x, y - 6, color, 1);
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

void homePage() {
  header("Settings");
  const WifiState wifi = wifiState();
  const String rows[][2] = {
      {"Brightness", String(brightness) + "%"},
      {"Wi-Fi", !wifi.ssid.isEmpty() ? wifi.ssid : wifi.saved.empty() ? "Set up" : "Not connected"},
      {"Screen standby", standbyName()},
      {"Sounds", soundName()},
      {"Accounts", account.linked ? "Spotify linked" : "Spotify not linked"},
      {"Software", updateStatus().phase == UpdatePhase::Available ? "Update available" : MEDIADECK_VERSION},
  };
  constexpr SettingsScreen targets[] = {SettingsScreen::Brightness, SettingsScreen::Wifi, SettingsScreen::Standby,
                                        SettingsScreen::Sounds, SettingsScreen::Accounts, SettingsScreen::Software};
  for (int i = 0; i < int(std::size(rows)); ++i) {
    const int y = ListTop + i * HomePitch;
    canvas.fillSmoothRoundRect(12, y, 296, 28, 9, Panel);
    text(rows[i][0], 24, y + 5, 140, label(), White);
    const int width = std::min(130, int(textWidth(rows[i][1], &fonts::DejaVu12)));
    text(rows[i][1], 288 - width, y + 8, 130, &fonts::DejaVu12, Muted);
    chevron(294, y + 14);
    localHit(12, y, 296, HomePitch, Local::SettingsPage, int(targets[i]));
  }
}

void brightnessPage() {
  header("Brightness");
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

void wifiPage() {
  header("Wi-Fi", "Add", Local::WifiAdd);
  const WifiState wifi = wifiState();
  if (!wifi.ssid.isEmpty()) {
    signalBars(16, 66, wifiRssi());
    text("Connected to " + wifi.ssid, 38, 53, 200, &fonts::DejaVu12, White);
    right(wifi.ip, 308, 53, &fonts::DejaVu9, Muted);
  } else {
    text(wifi.saved.empty() ? "No saved networks" : "Trying saved networks", 16, 53, 290, &fonts::DejaVu12, Muted);
  }
  if (wifi.saved.empty()) {
    center("Tap Add to choose a network", 160, 130, label(), White);
    return;
  }
  for (size_t i = 0; i < wifi.saved.size() && i < MaxWifiNetworks; ++i) {
    const int y = 74 + int(i) * 33;
    const bool current = wifi.saved[i] == wifi.ssid;
    canvas.fillSmoothRoundRect(12, y, 296, 30, 8, current ? Button : Panel);
    text(wifi.saved[i], 24, y + 6, 190, label(), White);
    smallButton(228, y + 2, 74, "Forget", Local::WifiForget, int(i), true);
  }
  text("Joins the strongest saved network in range.", 16, 226, 290, &fonts::DejaVu9, Dim);
}

void scanPage() {
  header("Networks", "Rescan", Local::WifiRescan);
  const WifiState wifi = wifiState();
  if (wifi.scanning && wifi.scan.empty()) {
    center("Scanning...", 160, 110, label(), Muted);
    return;
  }
  if (wifi.scan.empty()) {
    center("No networks found", 160, 105, label(), White);
    center("Tap Rescan to look again", 160, 137, &fonts::DejaVu12, Muted);
    return;
  }
  scanOffset = std::clamp(scanOffset, 0, std::max(0, int(wifi.scan.size()) - 1) / ScanRows * ScanRows);
  for (int row = 0; row < ScanRows && scanOffset + row < int(wifi.scan.size()); ++row) {
    const auto& network = wifi.scan[scanOffset + row];
    const int y = ListTop + row * ListPitch;
    const bool saved = std::find(wifi.saved.begin(), wifi.saved.end(), network.ssid) != wifi.saved.end();
    canvas.fillSmoothRoundRect(12, y, 296, 33, 9, Panel);
    text(network.ssid, 24, y + (saved ? 3 : 8), 200, label(), White);
    if (saved) text(network.ssid == wifi.ssid ? "Connected" : "Saved", 24, y + 20, 120, &fonts::DejaVu9, Green);
    if (network.secure) lock(258, y + 17, Muted);
    signalBars(274, y + 24, network.rssi, Ice);
    localHit(12, y, 296, ListPitch, Local::WifiPick, scanOffset + row);
  }
  if (scanOffset > 0) {
    text("<  Back", 14, 214, 90, &fonts::DejaVu12, Ice);
    localHit(0, 204, 100, 36, Local::WifiPage, -ScanRows);
  }
  if (scanOffset + ScanRows < int(wifi.scan.size())) {
    right("More  >", 305, 214, &fonts::DejaVu12, Ice);
    localHit(222, 204, 98, 36, Local::WifiPage, ScanRows);
  }
  if (wifi.scanning) center("Scanning...", 160, 214, &fonts::DejaVu12, Muted);
}

void passwordPage() {
  const WifiState wifi = wifiState();
  if (joinSent && wifi.join == WifiJoin::Joining) {
    center("Connecting to", 160, 88, label(), Muted);
    center(chosen.ssid, 160, 112, headline(), White);
    return;
  }
  canvas.fillSmoothRoundRect(7, 5, 41, 44, 9, Button);
  stroke(29, 20, 23, 27, Ice, 1.3f);
  stroke(23, 27, 29, 34, Ice, 1.3f);
  localHit(0, 0, 49, 52, Local::SettingsPage, int(SettingsScreen::WifiScan));
  canvas.fillSmoothRoundRect(53, 5, 260, 44, 9, Panel);
  if (password.isEmpty()) text("Password for " + chosen.ssid, 62, 17, 242, label(), Muted);
  else text(password, 62, 17, 242, label(), White);
  drawKeyboard(passwordKeys, "Join", Local::WifiKey, Local::WifiJoin, validWifi(chosen.ssid, password));
}

void standbyPage() {
  header("Screen standby");
  text("Turn the screen off after no playback or touch for", 16, 50, 292, &fonts::DejaVu9, Muted);
  for (size_t i = 0; i < std::size(StandbyMinutes); ++i) {
    const int y = 68 + int(i) * 33;
    const bool active = uint32_t(StandbyMinutes[i]) * 60000 == idleTimeout;
    canvas.fillSmoothRoundRect(12, y, 296, 29, 8, active ? Ice : Panel);
    text(StandbyNames[i], 24, y + 6, 200, label(), active ? Base : White);
    localHit(12, y, 296, 33, Local::StandbyChoice, int(i));
  }
}

void soundsPage() {
  header("Sounds");
  text("Short chimes for players, Wi-Fi, and more", 16, 50, 292, &fonts::DejaVu9, Muted);
  for (size_t i = 0; i < std::size(SoundLevels); ++i) {
    const int y = 70 + int(i) * 39;
    const bool active = SoundLevels[i] == chimeVolume;
    canvas.fillSmoothRoundRect(12, y, 296, 34, 9, active ? Ice : Panel);
    text(SoundNames[i], 24, y + 8, 200, label(), active ? Base : White);
    localHit(12, y, 296, 39, Local::SoundChoice, int(i));
  }
}

void accountsPage() {
  header("Accounts");
  canvas.fillSmoothRoundRect(12, 50, 296, 98, 12, Panel);
  text("Spotify", 24, 58, 150, label(), White);
  text(account.linked ? "Linked" : "Not linked. Link it over USB.", 24, 81, 280, &fonts::DejaVu12,
       account.linked ? Green : Muted);
  text("Default output: " + (account.output.isEmpty() ? String("none") : account.output), 24, 103, 196,
       &fonts::DejaVu12, Muted);
  if (!account.output.isEmpty()) smallButton(228, 97, 72, "Clear", Local::SpotifyClearOutput, 0);
  if (account.linked) smallButton(208, 55, 92, "Unlink", Local::SpotifyUnlink, 0, true);
  text("Pick it on Spotify's Devices page.", 24, 128, 280, &fonts::DejaVu9, Dim);

  canvas.fillSmoothRoundRect(12, 156, 296, 74, 12, Panel);
  text("Voice search", 24, 164, 150, label(), White);
  text(voiceKey ? "Groq key saved" : "No Groq key. Add one over USB.", 24, 192, 200, &fonts::DejaVu12,
       voiceKey ? Green : Muted);
  if (voiceKey) smallButton(208, 186, 92, "Forget key", Local::VoiceForget, 0, true);
}

void softwarePage() {
  header("Software");
  canvas.fillSmoothRoundRect(12, 50, 296, 92, 12, Panel);
  const WifiState wifi = wifiState();
  const String rows[][2] = {
      {"Version", MEDIADECK_VERSION},
      {"Network address", wifi.ip.isEmpty() ? String("offline") : wifi.ip},
      {"Free memory", String(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024) + " KB"},
  };
  for (int i = 0; i < 3; ++i) {
    text(rows[i][0], 24, 60 + i * 27, 140, &fonts::DejaVu12, Muted);
    right(rows[i][1], 296, 60 + i * 27, &fonts::DejaVu12, White);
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
bool adjustingBrightness = false;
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
  brightnessSaveFailed = brightness != savedBrightness &&
                         displayPreferences.putUChar("brightness", brightness) != sizeof(uint8_t);
  if (!brightnessSaveFailed) savedBrightness = brightness;
}

bool brightnessHit(int x, int y) {
  return showingSettings && screen == SettingsScreen::Brightness && x >= 12 && x < 308 &&
         y >= BrightnessHitTop && y < BrightnessHitBottom;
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
                  wifi.join == WifiJoin::NotFound ? "Network not found" : "Couldn't connect");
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
  drawToast(screen == SettingsScreen::WifiPassword ? 22 : 206);
}

void settingsAction(Local action, int index, int x) {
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
    case Local::BrightnessSlider:
      if (action == Local::BrightnessPreset) setBrightness(index);
      else slideBrightness(x);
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
          canvas.fillScreen(Base);
          center("Restarting", 160, 108, headline(), White);
          canvas.pushSprite(0, 0);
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
