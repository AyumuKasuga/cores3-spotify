#pragma once

// Shared state and drawing helpers for the display. Each screen lives in its own *View.cpp file;
// Display.cpp owns rendering order, touch routing, and standby.
#include "Deck.h"
#include "PlaybackStandby.h"
#include "Spotify.h"
#include "Voice.h"

#include <M5Unified.h>
#include <Preferences.h>
#include <memory>
#include <vector>

namespace ui {
constexpr int W = 320, H = 240;
constexpr int ProgressLeft = 67, ProgressWidth = 186;
constexpr uint32_t Base = 0x101320, Panel = 0x1C2134, Button = 0x2B344C;
constexpr uint32_t White = 0xF5F5FF, Muted = 0xB0BBD1, Dim = 0x717E97;
constexpr uint32_t Ice = 0xB6C7FF, Gold = 0xFFD194, Green = 0x44DC84, SpotifyGreen = 0x1ED760;
constexpr int TopBarRight = 269;
constexpr uint32_t VolumeOpenMs = 5000;
constexpr int SearchTop = 55, SearchRow = 44;

enum class Icon { Play, Pause, Back, Forward, Sound, Silent, Heart, Note };
enum class Local {
  None, PreviousDevice, NextDevice, Spotify, LocalDevices, SpotifyTab,
  SpotifyItem, SpotifyPage, SpotifyLink, SpotifyDevice, VolumeToggle,
  SearchOpen, SearchBack, SearchEdit, SearchMic, SearchKey, SearchSubmit, SearchMore,
  // Everything from OpenSettings to UpdateInstall is handled by settingsAction().
  OpenSettings, CloseSettings, SettingsPage, BrightnessSlider, BrightnessPreset,
  WifiAdd, WifiPick, WifiForget, WifiRescan, WifiPage, WifiKey, WifiJoin,
  StandbyChoice, SoundChoice, SpotifyUnlink, SpotifyClearOutput, VoiceForget, UpdateCheck, UpdateInstall
};
inline bool settingsLocal(Local local) { return local >= Local::OpenSettings && local <= Local::UpdateInstall; }
struct Hit {
  int x, y, w, h;
  const Player* player;
  Control control;
  int value;
  Local local;
};

// Canvas, fonts and the tap targets of the current frame.
extern M5Canvas canvas, backdrop, thumbnail;
extern bool backdropReady, thumbnailReady, smooth;
extern std::vector<Hit> hits;
void loadUi();

// Latest data from the network and Spotify tasks.
extern std::unique_ptr<Frame> model;
extern std::unique_ptr<SpotifyFrame> spotify;
extern std::vector<const Player*> devices;
extern size_t selected;
extern bool pending, spotifyPending, spotifyStarting;
extern bool showingSpotify, showingSettings;
extern SpotifyPage spotifyTab;
extern String openSpotifyLink;
extern uint32_t volumeOpenUntil;

// Search state.
extern String searchText, searchDraft;
extern bool searchEditing, searchBusy, searchVoice, searchFromHome;
extern int searchScroll;

// The on-screen keyboard (Keyboard.cpp). Keys report a character or one of the codes below.
struct Keyboard {
  bool numbers = false, shift = false;
};
constexpr int KeyMode = -1, KeyDelete = -2, KeyShift = -3;
extern Keyboard searchKeys;
void drawKeyboard(const Keyboard& board, const char* actionLabel, Local press, Local submit, bool actionEnabled = true);
void pressKey(Keyboard& board, String& text, int code, unsigned maximum);

// Drawing primitives (UiKit.cpp).
const lgfx::IFont* label();
const lgfx::IFont* headline();
void clipLast(String& text);
// Measures text as text() draws it, so prefer this to canvas.textWidth().
int textWidth(const String& value, const lgfx::IFont* font);
// The text as text() shows it: cleaned up and shortened with "..." to fit the width.
String fitText(const String& value, int width, const lgfx::IFont* font);
void text(const String& value, int x, int y, int width, const lgfx::IFont* font, uint32_t color);
int titleLines(const String& title);
void center(const String& value, int x, int y, const lgfx::IFont* font, uint32_t color);
void right(const String& value, int x, int y, const lgfx::IFont* font, uint32_t color);
void stroke(int x1, int y1, int x2, int y2, uint32_t color, float r = 0.9f);
void icon(Icon shape, int x, int y, uint32_t color, bool large = false);
void arc(float cx, float cy, float radius, float from, float to, float width, uint32_t color);
void glass(int x, int y, int width, int height, int radius);
void tint(RGBColor& pixel, int alpha);
void backButton();
void searchGlyph(int x, int y, uint32_t color);
void microphone(int x, int y, uint32_t color);
String timeText(int seconds);
void localHit(int x, int y, int w, int h, Local local, int value = 0);

// Players and the main screen (PlayerView.cpp).
bool connected();
bool controlOnline(const Player& p);
bool spotifySource(const Player& p);
bool friendlyName(const String& name, const String& id);
String spotifyDeviceName(const Player& player);
bool sameSpotifyTrack(const Player& local, const Player& remote);
const Player* spotifyRenderer();
void roundButton(const Player& p, int x, int y, int r, Icon shape, Control action,
                 int value = 0, bool primary = false, bool showDisabled = false);
void playButton(const Player& p, int x, int y, int radius);
void volumeButtons(const Player& p, int top, bool translucent);
void timeline(const Player& p);
void full(const Player& p, const Player& playback, const Player* volumePanel);
void empty();
void topBar(const Player* local, const Player* volumePlayer, bool volumeOpen);
void settingsShortcut();
void searchShortcut();

// Spotify pages (SpotifyView.cpp).
const char* spotifyNote(SpotifyStatus status);
void spotifyView(const Player* renderer);

// Toasts and optimistic control feedback (Feedback.cpp).
void showToast(const String& message, uint32_t color = Gold, uint32_t duration = 2500);
bool drawToast(int y = 146);
String spotifyProblemText(const SpotifyProblem& problem);
const char* commandProblemText(CommandResult result);
// Sends a player control and shows its expected result at once. Returns false if it wasn't sent.
bool sendControl(const Player& player, Control control, int value);
void controlFinished(bool fromSpotify, bool ok);
// Reapplies a pending change to a newly received frame.
void applyExpected();
bool expecting(const Player& player);
bool trackChangePending(const Player& player, Control control);

// Search (SearchView.cpp).
bool searchShowing();
bool voiceBusy();
void submitSearch(String query);
void searchView();
void scrollSearch(int origin, int distance);
void searchMore();
void searchAction(Local action, int index);

// Settings (SettingsView.cpp).
enum class SettingsScreen { Home, Brightness, Wifi, WifiScan, WifiPassword, Standby, Sounds, Accounts, Software };
extern int brightness;
extern bool adjustingBrightness;
extern uint32_t idleTimeout;
void loadSettings();
void settingsView();
// Opens Settings at a page, as the main screen does for Wi-Fi setup.
void openSettings(SettingsScreen screen);
bool brightnessHit(int x, int y);
bool slideBrightness(int x);
void saveBrightness();
void settingsAction(Local action, int index, int x);
// Signal bars for an RSSI in dBm; 0 draws them all empty.
void signalBars(int x, int bottom, int rssi, uint32_t color = White);

// Software updates over Wi-Fi (UpdateView.cpp), shown on the Software settings page.
void updateOpened();
void updatePanel();
void updateAction(Local action);
}  // namespace ui
