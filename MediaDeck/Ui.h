#pragma once

// Shared state and drawing helpers for the display. Each screen lives in its own *View.cpp file;
// Display.cpp owns rendering order, touch routing, and standby.
#include "Countdown.h"
#include "Deck.h"
#include "Paint.h"
#include "PlaybackStandby.h"
#include "Spotify.h"
#include "Type.h"
#include "Voice.h"

#include <M5Unified.h>
#include <memory>
#include <vector>

namespace ui {
// Colors sit on exact RGB565 steps, so the panel shows them without a tint.
constexpr uint32_t Base = 0x080C18, Panel = 0x181C29, Button = 0x293142, Line = 0x424D63;
constexpr uint32_t White = 0xF7F7FF, Muted = 0xB5BED6, Dim = 0x8492AD;
constexpr uint32_t Ice = 0xB5C7FF, Gold = 0xFFD394, Green = 0x42DB84, SpotifyGreen = 0x18D763;

// Page geometry shared by every screen.
constexpr int Margin = 12, ContentWidth = W - 2 * Margin;
constexpr int HeaderMiddle = 22, HeaderBottom = 44, ListTop = 48;
constexpr int ProgressLeft = 62, ProgressWidth = 196, ProgressMiddle = 168;
constexpr uint32_t VolumeOpenMs = 5000;
constexpr int SearchTop = 48, SearchRow = 44;

enum class Local {
  None,
  NextDevice,
  Spotify,
  LocalDevices,
  SpotifyTab,
  SpotifyItem,
  SpotifyPage,
  SpotifyLink,
  SpotifyDevice,
  VolumeToggle,
  SearchOpen,
  SearchBack,
  SearchEdit,
  SearchMic,
  SearchKey,
  SearchSubmit,
  SearchMore,
  // Everything from OpenSettings to UpdateInstall is handled by settingsAction().
  OpenSettings,
  CloseSettings,
  SettingsPage,
  BrightnessPreset,
  WifiAdd,
  WifiPick,
  WifiForget,
  WifiRescan,
  WifiPage,
  WifiKey,
  WifiJoin,
  StandbyChoice,
  SoundChoice,
  SpotifyUnlink,
  SpotifyClearOutput,
  VoiceForget,
  UpdateCheck,
  UpdateInstall
};
inline bool settingsLocal(Local local) { return local >= Local::OpenSettings && local <= Local::UpdateInstall; }
// The area that lights up while a finger is on a control. Without a size, nothing does.
struct Look {
  int x = 0, y = 0, w = 0, h = 0, radius = 0;
};
inline Look round(int x, int y, int radius) { return {x - radius, y - radius, radius * 2, radius * 2, radius}; }
struct Hit {
  int x, y, w, h;
  const Player* player;
  Control control;
  int value;
  Local local;
  Look look;
  bool holds(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

// The page being drawn, and a way to show it at once before the device restarts.
extern M5Canvas canvas;
void showCanvas();
// The tap targets of the current frame. The first one that holds the finger wins.
extern std::vector<Hit> hits;

// Latest data from the network and Spotify tasks.
extern std::unique_ptr<Frame> model;
extern std::unique_ptr<SpotifyFrame> spotify;
extern std::vector<const Player*> devices;
extern size_t selected;
extern bool pending, spotifyPending, spotifyStarting;
extern bool showingSpotify, showingSettings;
extern SpotifyPage spotifyTab;
extern String openSpotifyLink;
extern Countdown volumeOpenFor;
// The position under a finger on the progress bar in seconds, or -1.
extern int scrubPosition;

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
void inputText(const String& value, const String& hint, int x, int y, int width);
void pressKey(Keyboard& board, String& text, int code, unsigned maximum);

// Type and shared components (UiKit.cpp). Paint.h has the shapes and icons.
// Title is for track names, Heading for pages, Body for names and controls, Caption for the rest.
extern const Font Title, Heading, Body, Caption;
// The baseline that centers a font's capitals on a line.
inline int middle(const Font& font, int y) { return y + font.capital / 2; }
void clipLast(String& text);
int textWidth(const String& value, const Font& font);
// Draws the text cleaned up, and shortened with an ellipsis to fit the width.
void text(const String& value, int x, int baseline, int width, const Font& font, uint32_t color);
void center(const String& value, int x, int baseline, const Font& font, uint32_t color, int width = ContentWidth);
void right(const String& value, int x, int baseline, const Font& font, uint32_t color, int width = ContentWidth);
// Draws up to two lines that end at a baseline.
void titleLines(const String& title, int baseline, int width);
void localHit(int x, int y, int w, int h, Local local, int value = 0, Look look = {});
void card(int x, int y, int width, int height, uint32_t color = Panel);
// A labeled button. Its touch area reaches `reach` px past the edges.
void button(int x, int y, int width, int height, const char* label, uint32_t color, uint32_t ink, Local action,
            int value = 0, int reach = 4);
void backButton(Local action, int value = 0);
void pageHeader(const String& title, Local back, int value = 0);
// Back and More below a list of pages.
void pager(bool back, bool more, Local action, int step);
// A centered message with an icon, for pages without content.
void notice(Icon shape, const String& heading, const String& detail);
// A short status label over the artwork.
void statusPill(const String& message, uint32_t color);
void progressBar(float x, float middle, float width, float fraction, float thickness, uint32_t color);
String timeText(int seconds);
// The time left of a wait, rounded up to whole seconds.
String waitText(uint32_t ms);

// Players and the main screen (PlayerView.cpp).
bool connected();
// Whether Spotify's playback data is recent enough to rely on.
bool spotifyFresh();
bool controlOnline(const Player& p);
bool spotifySource(const Player& p);
bool friendlyName(const String& name, const String& id);
String spotifyDeviceName(const Player& player);
bool sameSpotifyTrack(const Player& local, const Player& remote);
const Player* spotifyRenderer();
void transport(const Player& p, bool showDisabled);
void volumeButtons(const Player& p, int x, int y, int width, int height, uint32_t color);
void timeline(const Player& p);
void full(const Player& p, const Player& playback, bool preview);
void empty();
void topBar(const Player* local, const Player* volumePlayer, bool volumeOpen);
void searchShortcut();
// Whether new artwork is still fading in and needs more frames.
bool artworkFading();

// Spotify pages (SpotifyView.cpp).
const char* spotifyNote(SpotifyStatus status);
void spotifyView(const Player* renderer);

// Toasts and optimistic control feedback (Feedback.cpp).
void showToast(const String& message, uint32_t color = Gold, uint32_t duration = 2500);
bool drawToast(int middle = 146);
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
// A playlist, song, album, or artist with its cover.
void itemRow(const SpotifyItem& item, int index, int y, int height, int top = 0);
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
extern uint32_t idleTimeout;
void loadSettings();
void settingsView();
// Opens Settings at a page, as the main screen does for Wi-Fi setup.
void openSettings(SettingsScreen screen);
bool brightnessHit(int x, int y);
bool slideBrightness(int x);
void saveBrightness();
void settingsAction(Local action, int index);
// Signal bars for an RSSI in dBm; 0 draws them all empty.
void signalBars(int x, int bottom, int rssi, uint32_t color = White);

// Software updates over Wi-Fi (UpdateView.cpp), shown on the Software settings page.
void updateOpened();
void updatePanel();
void updateAction(Local action);
}  // namespace ui
