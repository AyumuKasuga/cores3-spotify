#pragma once

#include "Countdown.h"
#include "Deck.h"

enum class SpotifyPage { NowPlaying, Playlists, LikedSongs, Devices, Search };
enum class SpotifyStatus {
  Unlinked,
  Loading,
  Ready,
  ChooseDevice,
  Forbidden,
  RateLimited,
  QuotaExceeded,
  Offline,
  SignIn
};
enum class SpotifyOutputs { Unknown, Empty, Available };
enum class SpotifyResult { None, Success, Failed, Saved, Removed };
enum class SpotifyFailure {
  None,
  NotReady,  // Waiting for network time after a start.
  Unlinked,
  Offline,
  RateLimited,
  Quota,
  SignIn,
  Forbidden,
  PremiumRequired,
  NoDevice,
  Restricted,
  Unknown
};
// Why the last failed command failed, and how long Spotify asked to wait, if it said.
struct SpotifyProblem {
  SpotifyFailure reason = SpotifyFailure::None;
  Countdown retry;
};

// Playlists, songs, and devices per page, and new search results per request.
constexpr int SpotifyPageSize = 4;
// The longest search, in bytes.
constexpr unsigned MaxSearchQuery = 160;

struct SpotifyItem {
  String name, subtitle, uri, type, artUrl;
};

struct SpotifyDevice {
  String id, name, type;
  bool active;
};

struct SpotifyFrame {
  SpotifyStatus status = SpotifyStatus::Unlinked;
  SpotifyPage page = SpotifyPage::NowPlaying;
  Player player;
  std::vector<SpotifyItem> items;
  std::vector<SpotifyDevice> devices;
  String selectedDevice;
  uint32_t sampled = 0;
  bool saved = false;
  bool savedKnown = false;
  bool more = false;
  bool searching = false;
  Countdown retry;  // Started when Spotify asked to wait.
  int httpStatus = 0;
  int offset = 0;
  String trackUri, spotifyLink, searchQuery;
#ifdef MEDIADECK_DIAGNOSTICS
  int controlStatus = 0;
  int searchStatus = 0;
  String apiError;
#endif
};

void startSpotify();
std::unique_ptr<SpotifyFrame> nextSpotifyFrame();
bool spotifyOpen(SpotifyPage page, int offset = 0);
bool spotifyClose();
void spotifyWatchLocal(bool watch);
void spotifyWatchOutputs(bool watch);
void spotifyDisplaySleep(bool sleep);
// Stops polling and frees the TLS connection, for example during a firmware download.
void spotifyPause(bool pause);
SpotifyOutputs spotifyOutputs();
bool spotifyPlayItem(const String& uri);
bool spotifySearch(const String& query);
bool spotifyMoreSearch();
bool spotifySelectDevice(const String& id);
bool spotifyControl(const String& playerId, Control control, int value);
bool spotifyToggleTrack(const String& uri);
SpotifyResult spotifyResult();
// Read after spotifyResult() reports Failed.
SpotifyProblem spotifyProblem();
bool saveSpotifyLogin(const String& payload);
bool forgetSpotifyLogin();
// Whether an account is linked, and the output chosen on the Devices page, which Media Deck
// remembers across restarts and uses when nothing else is playing.
struct SpotifyAccount {
  bool linked = false;
  String output;
};
SpotifyAccount spotifyAccount();
bool spotifyForgetOutput();
