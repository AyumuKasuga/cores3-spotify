#include "SpotifyParse.h"

#include <algorithm>
#include <cctype>
#include <cstring>

String spotifyEncode(const String& value) {
  static constexpr char hex[] = "0123456789ABCDEF";
  String output;
  for (const unsigned char byte : value) {
    if (isalnum(byte) || byte == '-' || byte == '_' || byte == '.' || byte == '~') output += char(byte);
    else {
      output += '%';
      output += hex[byte >> 4];
      output += hex[byte & 15];
    }
  }
  return output;
}

bool spotifyUri(const String& uri, const char* type) {
  const String prefix = String("spotify:") + type + ":";
  if (!uri.startsWith(prefix) || uri.length() != prefix.length() + 22) return false;
  for (size_t i = prefix.length(); i < uri.length(); ++i)
    if (!isalnum(uint8_t(uri[i]))) return false;
  return true;
}

bool validClientId(const String& value) {
  if (value.length() != 32) return false;
  for (char c : value)
    if (!isxdigit(uint8_t(c))) return false;
  return true;
}

String searchWords(const String& value) {
  String words;
  for (const unsigned char ch : value) {
    if (ch >= 128 || isalnum(ch)) words += char(ch >= 128 ? ch : tolower(ch));
    else if (!words.isEmpty() && !words.endsWith(" ")) words += ' ';
  }
  words.trim();
  return words;
}

int searchScore(const SpotifyItem& item, const String& query) {
  const String name = searchWords(item.name);
  const String combined = name + " " + searchWords(item.subtitle);
  if (name == query) return 100;
  if (combined == query) return 95;
  if (name.startsWith(query + " ")) return 80;
  if (combined.indexOf(query) >= 0) return 65;
  int score = 0;
  for (unsigned start = 0; start < query.length();) {
    const int space = query.indexOf(' ', start);
    const unsigned end = space < 0 ? query.length() : unsigned(space);
    const String word = query.substring(start, end);
    if (name.indexOf(word) >= 0) score += 3;
    else if (combined.indexOf(word) >= 0) ++score;
    start = end + 1;
  }
  return std::min(score, 60);
}

bool parsePlayback(JsonVariantConst data, SpotifyPlayback& out) {
  out = {};
  const JsonVariantConst device = data["device"];
  Player& player = out.player;
  player.id = device["id"] | "";
  if (player.id.isEmpty() || !(device["is_active"] | false)) return false;
  const JsonVariantConst item = data["item"];
  out.uri = item["uri"] | "";
  out.link = item["external_urls"]["spotify"] | "";
  if (!out.link.startsWith("https://open.spotify.com/")) out.link = "";
  player.name = device["name"] | "";
  player.kind = PlayerKind::Spotify;
  player.source = "Spotify";
  player.title = item["name"] | "";
  // Episodes name their show instead of an artist.
  player.detail = item["artists"][0]["name"] | (item["show"]["name"] | "");
  player.state = (data["is_playing"] | false) ? PlayerState::Playing : PlayerState::Paused;
  const long duration = item["duration_ms"] | -1L;
  const long progress = data["progress_ms"] | -1L;
  if (duration > 0) player.duration = duration / 1000;
  if (progress >= 0 && (duration <= 0 || progress <= duration)) {
    player.position = progress / 1000;
    out.progressValid = true;
  }
  player.volume = device["volume_percent"] | -1;
  const JsonVariantConst rawActions = data["actions"];
  const JsonVariantConst actions = rawActions["disallows"].is<JsonObjectConst>() ? rawActions["disallows"] : rawActions;
  if (!(device["is_restricted"] | true)) {
    if (player.state == PlayerState::Playing && !(actions["pausing"] | false)) player.controls |= Pause;
    if (player.state == PlayerState::Paused && !(actions["resuming"] | false)) player.controls |= Play;
    if (!(actions["skipping_prev"] | false)) player.controls |= Previous;
    if (!(actions["skipping_next"] | false)) player.controls |= Next;
    out.canSeek = !(actions["seeking"] | false);
    if (player.volume >= 0 && (device["supports_volume"] | false)) player.controls |= Volume;
  }
  if (spotifyUri(out.uri, "track")) player.controls |= Like;
  // Episodes carry their own images instead of an album.
  const JsonVariantConst albumImages = item["album"]["images"];
  const JsonVariantConst images = albumImages.is<JsonArrayConst>() ? albumImages : item["images"];
  out.artUrl = images[1]["url"] | (images[0]["url"] | "");
  player.artKey = out.artUrl;
  return true;
}

bool parseDevices(JsonVariantConst data, std::vector<SpotifyDevice>& out) {
  const auto entries = data["devices"].as<JsonArrayConst>();
  if (entries.isNull()) return false;
  out.clear();
  for (JsonVariantConst device : entries) {
    const String id = device["id"] | "";
    if (id.isEmpty() || (device["is_restricted"] | true)) continue;
    out.push_back({id, device["name"] | "Spotify device", device["type"] | "", device["is_active"] | false});
  }
  std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
    const int comparison = a.name.compareTo(b.name);
    return comparison ? comparison < 0 : a.id.compareTo(b.id) < 0;
  });
  return true;
}

// Spotify lists the largest image first, so the last one is the smallest.
static String smallestImage(JsonVariantConst images) {
  String url;
  for (JsonVariantConst image : images.as<JsonArrayConst>()) url = image["url"] | url;
  return url;
}

bool parseLibrary(JsonVariantConst data, bool playlists, std::vector<SpotifyItem>& out) {
  for (JsonVariantConst entry : data["items"].as<JsonArrayConst>()) {
    const JsonVariantConst item = playlists ? entry : entry["track"];
    const String uri = item["uri"] | "";
    if (!spotifyUri(uri, playlists ? "playlist" : "track")) continue;
    out.push_back({item["name"] | "", item["artists"][0]["name"] | "", uri, "",
                   smallestImage(playlists ? item["images"] : item["album"]["images"])});
  }
  return !data["next"].isNull();
}

bool parseSearch(JsonVariantConst data, const String& words, std::vector<SpotifyItem>& items, size_t limit) {
  std::vector<std::pair<int, SpotifyItem>> results;
  bool next = false;
  for (const char* type : {"track", "album", "artist", "playlist"}) {
    const auto page = data[String(type) + "s"].as<JsonObjectConst>();
    next |= !page["next"].isNull();
    for (JsonVariantConst item : page["items"].as<JsonArrayConst>()) {
      const String uri = item["uri"] | "";
      const String name = item["name"] | "";
      if (name.isEmpty() || !spotifyUri(uri, type)) continue;
      if (std::any_of(items.begin(), items.end(), [&](const auto& earlier) { return earlier.uri == uri; }) ||
          std::any_of(results.begin(), results.end(), [&](const auto& found) { return found.second.uri == uri; })) {
        continue;
      }
      const bool track = !strcmp(type, "track");
      SpotifyItem result{name, item["artists"][0]["name"] | (item["owner"]["display_name"] | ""), uri, type,
                         smallestImage(track ? item["album"]["images"] : item["images"])};
      results.emplace_back(searchScore(result, words), std::move(result));
    }
  }
  std::stable_sort(results.begin(), results.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  for (auto& result : results) {
    if (items.size() >= limit) break;
    items.push_back(std::move(result.second));
  }
  return next && items.size() < limit;
}

SpotifyFailure spotifyFailure(int status, const String& body) {
  if (status >= 200 && status < 300) return SpotifyFailure::None;
  if (status <= 0 || status >= 500) return SpotifyFailure::Offline;
  JsonDocument data;
  String reason;
  if (!deserializeJson(data, body)) reason = data["error"]["reason"] | "";
  if (status == 429) return reason == "QUOTA_EXCEEDED" ? SpotifyFailure::Quota : SpotifyFailure::RateLimited;
  if (status == 401) return SpotifyFailure::SignIn;
  if (reason == "PREMIUM_REQUIRED") return SpotifyFailure::PremiumRequired;
  if (reason == "NO_ACTIVE_DEVICE" || status == 404) return SpotifyFailure::NoDevice;
  if (status == 403) {
    // Player commands that a device refuses come back as 403 with a restriction reason.
    const String message = data["error"]["message"] | "";
    if (message.indexOf("Restriction") >= 0 || reason == "UNKNOWN" || reason.endsWith("_DISALLOW")) {
      return SpotifyFailure::Restricted;
    }
    return SpotifyFailure::Forbidden;
  }
  return SpotifyFailure::Unknown;
}

SpotifyStatus spotifyStatus(SpotifyFailure failure, SpotifyStatus current) {
  switch (failure) {
    case SpotifyFailure::None: return SpotifyStatus::Ready;
    case SpotifyFailure::NotReady: return SpotifyStatus::Loading;
    case SpotifyFailure::Unlinked: return SpotifyStatus::Unlinked;
    case SpotifyFailure::Offline: return SpotifyStatus::Offline;
    case SpotifyFailure::RateLimited: return SpotifyStatus::RateLimited;
    case SpotifyFailure::Quota: return SpotifyStatus::QuotaExceeded;
    case SpotifyFailure::SignIn: return SpotifyStatus::SignIn;
    case SpotifyFailure::Forbidden:
    case SpotifyFailure::PremiumRequired:
    case SpotifyFailure::Restricted: return SpotifyStatus::Forbidden;
    case SpotifyFailure::NoDevice:
    case SpotifyFailure::Unknown: break;
  }
  return current;
}

uint32_t spotifyWait(SpotifyFailure failure, int retryAfter) {
  const bool quota = failure == SpotifyFailure::Quota;
  if (quota || failure == SpotifyFailure::RateLimited) {
    if (retryAfter <= 0) retryAfter = quota ? 300 : 30;
    return std::min(retryAfter, 86400) * 1000;
  }
  if (failure == SpotifyFailure::Offline && retryAfter > 0) return std::min(retryAfter, 3600) * 1000;
  return 0;
}
