#pragma once

// Spotify Web API response parsing. Nothing here touches the network, the clock, or FreeRTOS, so
// the host tests in tests/ compile it on a computer.
#include "Spotify.h"

#include <ArduinoJson.h>
#include <vector>

String spotifyEncode(const String& value);
bool spotifyUri(const String& uri, const char* type);
bool validClientId(const String& value);
String searchWords(const String& value);
int searchScore(const SpotifyItem& item, const String& words);

// One /me/player response. `link` is empty unless it opens Spotify's site. `progressValid` is false when Spotify sent
// no usable position, and `canSeek` says whether the device allows seeking once a duration and position are known.
struct SpotifyPlayback {
  Player player;
  String uri, link, artUrl;
  bool progressValid = false, canSeek = false;
};

// Returns false when no device is active, including the empty 204 response.
bool parsePlayback(JsonVariantConst data, SpotifyPlayback& out);
// Collects unrestricted devices, sorted by name. Returns false if the response has no device list.
bool parseDevices(JsonVariantConst data, std::vector<SpotifyDevice>& out);
// Appends one page of /me/playlists or /me/tracks. Returns whether another page exists.
bool parseLibrary(JsonVariantConst data, bool playlists, std::vector<SpotifyItem>& out);
// Appends new /search results ranked by how well they match `words`, up to `limit` items in
// total. Returns whether Spotify has another page.
bool parseSearch(JsonVariantConst data, const String& words, std::vector<SpotifyItem>& items, size_t limit);

// Why a Spotify request failed, from its HTTP status and error body.
SpotifyFailure spotifyFailure(int status, const String& body);
// What a page shows after a request. Failures that say nothing about the page leave its status as it was.
SpotifyStatus spotifyStatus(SpotifyFailure failure, SpotifyStatus current);
// How long to hold back similar requests after a failure, in milliseconds. `retryAfter` is the number of seconds that
// Spotify asked for, or 0. Returns 0 when there's nothing to wait for.
uint32_t spotifyWait(SpotifyFailure failure, int retryAfter);
