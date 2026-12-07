#include "Spotify.h"
#include "Lan.h"
#include "LocalArt.h"

#include <ArduinoJson.h>
#include <Preferences.h>
#include <WiFi.h>
#include <algorithm>
#include <atomic>
#include <time.h>

namespace {
constexpr int ItemsPerPage = 4;
constexpr int SearchLimit = 96;
constexpr char Api[] = "https://api.spotify.com/v1";
constexpr char TokenUrl[] = "https://accounts.spotify.com/api/token";
enum class RequestKind { Open, Close, PlayItem, SelectDevice, Control, ToggleTrack, Search, MoreSearch };
enum class ApiGroup { PlaybackState, PlaybackControl, Devices, Playlists, Library, Search, Count };

struct Backoff {
  uint32_t until = 0;
  SpotifyStatus status = SpotifyStatus::RateLimited;
  int http = 429;
};

ApiGroup apiGroup(const char* method, const String& path) {
  if (path.startsWith("/search?")) return ApiGroup::Search;
  if (path == "/me/player/devices") return ApiGroup::Devices;
  if (path.startsWith("/me/playlists")) return ApiGroup::Playlists;
  if (path.startsWith("/me/tracks") || path.startsWith("/me/library")) return ApiGroup::Library;
  return !strcmp(method, "GET") ? ApiGroup::PlaybackState : ApiGroup::PlaybackControl;
}

struct Request {
  RequestKind kind;
  SpotifyPage page = SpotifyPage::NowPlaying;
  int value = 0;
  Control control = Play;
  String uri;
};

QueueHandle_t requests, responses;
std::atomic<SpotifyResult> completion{SpotifyResult::None};
std::atomic<bool> watchingLocal{false};
std::atomic<bool> watchingOutputs{false};
std::atomic<bool> sleepingDisplay{false};
std::atomic<SpotifyOutputs> outputs{SpotifyOutputs::Unknown};

bool successful(int status) { return status >= 200 && status < 300; }

String encode(const String& value) {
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

bool validUri(const String& uri, const char* type) {
  const String prefix = String("spotify:") + type + ":";
  if (!uri.startsWith(prefix) || uri.length() != prefix.length() + 22) return false;
  for (size_t i = prefix.length(); i < uri.length(); ++i) if (!isalnum(uint8_t(uri[i]))) return false;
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

bool validClientId(const String& value) {
  if (value.length() != 32) return false;
  for (char c : value) if (!isxdigit(uint8_t(c))) return false;
  return true;
}

struct Account {
  String id, refresh;
};

Account loadAccount() {
  Preferences store;
  if (!store.begin("mediadeck-spot", true)) return {};
  JsonDocument data;
  if (deserializeJson(data, store.getString("login"))) return {};
  return {data["id"] | "", data["refresh"] | ""};
}

bool writeAccount(const Account& account) {
  if (!validClientId(account.id) || account.refresh.length() < 20 || account.refresh.length() > 900) return false;
  Preferences store;
  if (!store.begin("mediadeck-spot", false)) return false;
  JsonDocument data;
  data["id"] = account.id;
  data["refresh"] = account.refresh;
  String payload;
  serializeJson(data, payload);
  return store.putString("login", payload) == payload.length();
}

bool enqueue(Request request) {
  if (!requests) return false;
  auto item = std::make_unique<Request>(std::move(request));
  Request* ptr = item.get();
  if (xQueueSend(requests, &ptr, 0) != pdPASS) return false;
  item.release();
  return true;
}

void publish(const SpotifyFrame& view) {
  SpotifyFrame* old;
  if (xQueueReceive(responses, &old, 0) == pdPASS) delete old;
  auto frame = std::make_unique<SpotifyFrame>(view);
  SpotifyFrame* ptr = frame.get();
  if (xQueueSend(responses, &ptr, 0) == pdPASS) frame.release();
}

class Spotify {
 public:
  void loop();
 private:
  Account account;
  SpotifyFrame view;
  String access, query;
  bool active = false;
  // A revoked refresh token stays revoked until the account is linked again, which restarts the device.
  bool revoked = false, unsavedRefresh = false;
  unsigned authFailures = 0;
  uint32_t expiry = 0, nextPoll = 0, positionAt = 0, savedRetry = 0, nextDevices = 0, nextSave = 0;
  Backoff authBackoff, apiBackoff[static_cast<unsigned>(ApiGroup::Count)];

  bool token();
  bool failToken(int status, SpotifyStatus failure);
  uint32_t pollDelay() const;
  void setLimit(const String& body, int retry, Backoff& backoff);
  bool applyBackoff(const Backoff& backoff);
  int api(const char* method, const String& path, const String& payload, JsonDocument& out);
  void nowPlaying();
  void library();
  void search(bool more);
  bool discoverDevices();
  bool selectDevice(const String& id);
  bool playItem(const String& uri);
  bool control(const String& playerId, Control action, int value);
  bool readSaved(const String& uri, bool& saved);
  SpotifyResult toggleTrack(const String& uri);
  void handle(const Request& request);
};

void Spotify::setLimit(const String& body, int retry, Backoff& backoff) {
  JsonDocument data;
  deserializeJson(data, body);
  const char* reason = data["error"]["reason"] | "";
  const bool quota = !strcmp(reason, "QUOTA_EXCEEDED");
  if (retry <= 0) retry = quota ? 300 : 30;
  backoff.until = millis() + std::clamp(retry, 1, 86400) * 1000;
  backoff.status = quota ? SpotifyStatus::QuotaExceeded : SpotifyStatus::RateLimited;
  backoff.http = 429;
  applyBackoff(backoff);
}

bool Spotify::applyBackoff(const Backoff& backoff) {
  if (!backoff.until || int32_t(backoff.until - millis()) <= 0) return false;
  view.status = backoff.status;
  view.retryAt = backoff.until;
  view.httpStatus = backoff.http;
  return true;
}

bool Spotify::failToken(int status, SpotifyStatus failure) {
  // Back off 15 s, doubling up to 8 minutes, so a dead network or account never spins.
  const uint32_t wait = std::min(15000u << std::min(authFailures, 5u), 480000u);
  ++authFailures;
  authBackoff.until = millis() + wait;
  authBackoff.status = failure;
  authBackoff.http = status;
  applyBackoff(authBackoff);
  return false;
}

bool Spotify::token() {
  if (!access.isEmpty() && int32_t(expiry - millis()) > 0) return true;
  if (revoked) {
    view.status = SpotifyStatus::SignIn;
    view.httpStatus = 400;
    return false;
  }
  if (applyBackoff(authBackoff)) return false;
  if (!time(nullptr) || time(nullptr) < 1700000000) {
    view.status = SpotifyStatus::Loading;
    return false;
  }
  const String form = "grant_type=refresh_token&client_id=" + encode(account.id) +
                      "&refresh_token=" + encode(account.refresh);
  String body;
  int retry;
  const int status = httpsText(TokenUrl, "POST", form, "application/x-www-form-urlencoded", "", body, retry);
  view.httpStatus = status;
  if (status == 429) {
    setLimit(body, retry, authBackoff);
    return false;
  }
  JsonDocument data;
  const bool parsed = !deserializeJson(data, body);
  if (status != 200) {
    const char* error = parsed ? (data["error"] | "") : "";
    if (!strcmp(error, "invalid_grant") || !strcmp(error, "invalid_client")) {
      revoked = true;
      view.status = SpotifyStatus::SignIn;
      return false;
    }
    return failToken(status, (status == 400 || status == 401) ? SpotifyStatus::SignIn :
                             status == 403 ? SpotifyStatus::Forbidden : SpotifyStatus::Offline);
  }
  if (!parsed) return failToken(status, SpotifyStatus::Offline);
  access = String(data["access_token"] | "");
  if (access.isEmpty()) return failToken(status, SpotifyStatus::SignIn);
  authFailures = 0;
  expiry = millis() + std::clamp((data["expires_in"] | 3600) - 60, 30, 86400) * 1000;
  String rotated = data["refresh_token"] | "";
  if (rotated.length() >= 20 && rotated != account.refresh) {
    account.refresh = rotated;
    // Spotify may invalidate the previous token, so keep retrying until the new one is stored.
    unsavedRefresh = !writeAccount(account);
    nextSave = millis() + 60000;
  }
  return true;
}

int Spotify::api(const char* method, const String& path, const String& payload, JsonDocument& out) {
  view.retryAt = 0;
  view.httpStatus = 0;
#ifdef MEDIADECK_DIAGNOSTICS
  view.apiError = "";
#endif
  if (account.id.isEmpty()) {
    view.status = SpotifyStatus::Unlinked;
    return 0;
  }
  if (WiFi.status() != WL_CONNECTED) {
    view.status = SpotifyStatus::Offline;
    return 0;
  }
  auto& backoff = apiBackoff[static_cast<unsigned>(apiGroup(method, path))];
  if (applyBackoff(backoff)) return 429;
  if (!token()) return view.httpStatus == 429 ? 429 : 0;
  String body;
  int retry;
  const int status = httpsText(String(Api) + path, method, payload,
                              payload.isEmpty() ? "" : "application/json", access, body, retry);
  view.httpStatus = status;
#ifdef MEDIADECK_DIAGNOSTICS
  if ((status == 403 || status == 429) && !deserializeJson(out, body)) {
    view.apiError = String(out["error"]["message"] | "").substring(0, 100);
    out.clear();
  }
#endif
  if (status == 401) {
    access = "";
    view.status = SpotifyStatus::SignIn;
  } else if (status == 429) {
    setLimit(body, retry, backoff);
  } else if (status >= 500 && retry > 0) {
    backoff.until = millis() + std::clamp(retry, 1, 3600) * 1000;
    backoff.status = SpotifyStatus::Offline;
    backoff.http = status;
    applyBackoff(backoff);
  } else if (status <= 0 || status >= 500) {
    view.status = SpotifyStatus::Offline;
  } else if (status == 403) {
    view.status = SpotifyStatus::Forbidden;
  } else if (status == 200 && !strcmp(method, "GET") && deserializeJson(out, body)) {
    view.status = SpotifyStatus::Offline;
    return 0;
  }
  return status;
}

bool Spotify::discoverDevices() {
  JsonDocument devices;
  const int status = api("GET", "/me/player/devices", "", devices);
  const auto entries = devices["devices"].as<JsonArrayConst>();
  if (status != 200 || entries.isNull()) {
    outputs.store(SpotifyOutputs::Unknown);
    nextDevices = view.retryAt ? view.retryAt : millis() + 8000;
    return false;
  }
  view.devices.clear();
  for (JsonVariantConst device : entries) {
    const String id = device["id"] | "";
    if (id.isEmpty() || (device["is_restricted"] | true)) continue;
    view.devices.push_back({id, device["name"] | "Spotify device", device["type"] | "",
                            device["is_active"] | false});
  }
  outputs.store(view.devices.empty() ? SpotifyOutputs::Empty : SpotifyOutputs::Available);
  nextDevices = millis() + 12000;
  std::sort(view.devices.begin(), view.devices.end(), [](const auto& a, const auto& b) {
    const int comparison = a.name.compareTo(b.name);
    return comparison ? comparison < 0 : a.id.compareTo(b.id) < 0;
  });
  if (view.page == SpotifyPage::Devices) {
    const int lastPage = view.devices.empty() ? 0 : (int(view.devices.size()) - 1) / ItemsPerPage * ItemsPerPage;
    view.offset = std::clamp(view.offset, 0, lastPage);
    view.more = view.offset + ItemsPerPage < int(view.devices.size());
  }
  view.status = SpotifyStatus::Ready;
  return true;
}

bool Spotify::selectDevice(const String& id) {
  if (!discoverDevices()) return false;
  auto target = std::find_if(view.devices.begin(), view.devices.end(),
                             [&](const auto& device) { return device.id == id; });
  if (target == view.devices.end()) return false;
  const bool otherActive = std::any_of(view.devices.begin(), view.devices.end(),
                                      [](const auto& device) { return device.active; });
  if (!target->active && otherActive) {
    JsonDocument args, response;
    args["device_ids"].to<JsonArray>().add(id);
    String payload;
    serializeJson(args, payload);
    if (!successful(api("PUT", "/me/player", payload, response))) return false;
    for (auto& device : view.devices) device.active = device.id == id;
  }
  view.selectedDevice = id;
  return true;
}

void Spotify::nowPlaying() {
  JsonDocument data;
  const int status = api("GET", "/me/player?additional_types=episode&market=from_token", "", data);
  if (status != 200 && status != 204) return;
  const JsonVariantConst device = data["device"];
  const String name = device["name"] | "";
  const String id = device["id"] | "";
  if (id.isEmpty() || !(device["is_active"] | false)) {
    view.player = {};
    view.sampled = millis();
    view.spotifyLink = view.trackUri = "";
    view.savedKnown = false;
    positionAt = 0;
    view.status = SpotifyStatus::Ready;
    return;
  }
  const auto item = data["item"];
  const String uri = item["uri"] | "";
  const bool changed = uri != view.trackUri || id != view.player.id ||
                       String(item["name"] | "") != view.player.title;
  const uint32_t sampled = millis();
  Player player;
  player.id = id;
  player.name = name;
  player.kind = "spotify";
  player.source = "Spotify";
  player.title = item["name"] | "";
  player.detail = item["artists"][0]["name"] | (item["show"]["name"] | "");
  player.state = (data["is_playing"] | false) ? "playing" : "paused";
  const long duration = item["duration_ms"] | -1L;
  const long progress = data["progress_ms"] | -1L;
  if (duration > 0) player.duration = duration / 1000;
  else if (!changed) player.duration = view.player.duration;
  if (changed) positionAt = 0;
  if (progress >= 0 && (duration <= 0 || progress <= duration)) {
    player.position = progress / 1000;
    positionAt = sampled;
  } else if (!uri.isEmpty() && positionAt && sampled - positionAt < 12000 && view.player.position >= 0) {
    const bool continuous = player.state == "playing" && view.player.state == "playing";
    player.position = view.player.position + (continuous ? (sampled - view.sampled) / 1000 : 0);
    player.positionEstimated = true;
  }
  player.volume = device["volume_percent"] | -1;
  const JsonVariantConst rawActions = data["actions"];
  const JsonVariantConst actions = rawActions["disallows"].is<JsonObjectConst>() ? rawActions["disallows"] : rawActions;
  if (!(device["is_restricted"] | true)) {
    if (player.state == "playing" && !(actions["pausing"] | false)) player.controls |= Pause;
    if (player.state == "paused" && !(actions["resuming"] | false)) player.controls |= Play;
    if (!(actions["skipping_prev"] | false)) player.controls |= Previous;
    if (!(actions["skipping_next"] | false)) player.controls |= Next;
    if (player.duration > 0 && player.position >= 0 && !(actions["seeking"] | false)) player.controls |= Seek;
    if (player.volume >= 0 && (device["supports_volume"] | false)) player.controls |= Volume;
  }
  if (validUri(uri, "track")) player.controls |= Like;
  // Episodes carry their own images instead of an album.
  const JsonVariantConst albumImages = item["album"]["images"];
  const JsonVariantConst images = albumImages.is<JsonArrayConst>() ? albumImages : JsonVariantConst(item["images"]);
  const String artUrl = images[1]["url"] | (images[0]["url"] | "");
  if (!artUrl.isEmpty()) {
    player.artKey = artUrl;
    if (view.player.artKey == artUrl) player.art = view.player.art;
    if (active && !player.art) player.art = artworkFor(artUrl);
  }
  view.player = std::move(player);
  view.sampled = sampled;
  view.status = SpotifyStatus::Ready;
  view.spotifyLink = item["external_urls"]["spotify"] | "";
  if (changed) {
    view.trackUri = uri;
    view.savedKnown = false;
    savedRetry = 0;
    publish(view);
  }
  if ((!savedRetry || int32_t(sampled - savedRetry) >= 0) && validUri(uri, "track")) {
    // The Library group is rate-limited separately, so recheck sparingly after the track change.
    savedRetry = sampled + 120000;
    if (readSaved(uri, view.saved)) view.savedKnown = true;
    view.status = SpotifyStatus::Ready;
    view.retryAt = 0;
    view.httpStatus = status;
#ifdef MEDIADECK_DIAGNOSTICS
    view.apiError = "";
#endif
  }
}

void Spotify::library() {
  JsonDocument data;
  const bool playlists = view.page == SpotifyPage::Playlists;
  const String path = String(playlists ? "/me/playlists" : "/me/tracks") +
                      "?limit=" + String(ItemsPerPage) + "&offset=" + String(view.offset);
  if (api("GET", path, "", data) != 200) return;
  view.items.clear();
  for (JsonVariantConst entry : data["items"].as<JsonArrayConst>()) {
    const JsonVariantConst item = playlists ? entry : entry["track"];
    const String uri = item["uri"] | "";
    if (!validUri(uri, playlists ? "playlist" : "track")) continue;
    view.items.push_back({item["name"] | "", item["artists"][0]["name"] | "", uri, "", ""});
  }
  view.more = !data["next"].isNull();
  view.status = SpotifyStatus::Ready;
}

void Spotify::search(bool more) {
  if (view.page != SpotifyPage::Search || query.isEmpty() || (more && !view.more)) return;
  view.searching = true;
  publish(view);
  const String parameters = "/search?q=" + encode(query) + "&limit=" + String(ItemsPerPage) +
                            "&offset=" + String(view.offset);
  // Search rejects market=from_token without the user-read-private scope, which linking doesn't request.
  JsonDocument data;
  const int status = api("GET", parameters + "&type=track%2Calbum%2Cartist%2Cplaylist", "", data);
#ifdef MEDIADECK_DIAGNOSTICS
  view.searchStatus = status;
#endif
  if (status == 200) {
    std::vector<std::pair<int, SpotifyItem>> results;
    const String words = searchWords(query);
    bool next = false;
    for (const char* type : {"track", "album", "artist", "playlist"}) {
      const String group = String(type) + "s";
      const auto page = data[group].as<JsonObjectConst>();
      next |= !page["next"].isNull();
      for (JsonVariantConst item : page["items"].as<JsonArrayConst>()) {
        const String uri = item["uri"] | "";
        const String name = item["name"] | "";
        if (name.isEmpty() || !validUri(uri, type)) continue;
        if (std::any_of(view.items.begin(), view.items.end(),
                        [&](const auto& earlier) { return earlier.uri == uri; })) continue;
        const bool track = !strcmp(type, "track");
        const auto images = (track ? item["album"]["images"] : item["images"]).as<JsonArrayConst>();
        String thumb;
        for (auto image : images) thumb = image["url"] | thumb;
        SpotifyItem result{name, item["artists"][0]["name"] | (item["owner"]["display_name"] | ""),
                           uri, type, thumb};
        results.emplace_back(searchScore(result, words), std::move(result));
      }
    }
    std::stable_sort(results.begin(), results.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (auto& result : results) {
      if (view.items.size() >= SearchLimit) break;
      view.items.push_back(std::move(result.second));
    }
    view.offset += ItemsPerPage;
    view.more = next && view.items.size() < SearchLimit;
    view.status = SpotifyStatus::Ready;
  } else if (view.status == SpotifyStatus::Ready) {
    view.status = SpotifyStatus::Offline;
  }
  view.searching = false;
  publish(view);
}

bool Spotify::playItem(const String& uri) {
  const bool context = validUri(uri, "playlist") || validUri(uri, "album") || validUri(uri, "artist");
  if (!(context || validUri(uri, "track")) || !discoverDevices()) return false;
  auto target = std::find_if(view.devices.begin(), view.devices.end(), [&](const auto& device) {
    return view.selectedDevice.isEmpty() ? device.active : device.id == view.selectedDevice;
  });
  if (target == view.devices.end() && view.selectedDevice.isEmpty() && view.devices.size() == 1) {
    target = view.devices.begin();
  }
  if (target == view.devices.end()) {
    view.status = SpotifyStatus::ChooseDevice;
    return false;
  }
  JsonDocument args, response;
  if (context) args["context_uri"] = uri;
  else if (view.page == SpotifyPage::Search) args["uris"].to<JsonArray>().add(uri);
  else {
    auto tracks = args["uris"].to<JsonArray>();
    bool starting = false;
    for (const auto& item : view.items) {
      if (item.uri == uri) starting = true;
      if (starting && validUri(item.uri, "track")) tracks.add(item.uri);
    }
    if (!tracks.size()) tracks.add(uri);
  }
  String payload;
  serializeJson(args, payload);
  if (!successful(api("PUT", "/me/player/play?device_id=" + encode(target->id), payload, response))) return false;
  view.page = SpotifyPage::NowPlaying;
  view.player = {};
  view.status = SpotifyStatus::Ready;
  return true;
}

bool Spotify::readSaved(const String& uri, bool& saved) {
  JsonDocument response;
  if (api("GET", "/me/library/contains?uris=" + encode(uri), "", response) != 200 || !response[0].is<bool>()) {
    return false;
  }
  saved = response[0].as<bool>();
  return true;
}

SpotifyResult Spotify::toggleTrack(const String& uri) {
  if (!validUri(uri, "track")) return SpotifyResult::Failed;
  const bool current = uri == view.trackUri;
  const auto statusBefore = view.status;
  bool saved = view.saved;
  if (!(current && view.savedKnown) && !readSaved(uri, saved)) {
    view.status = statusBefore;
    return SpotifyResult::Failed;
  }
  JsonDocument response;
  const int status = api(saved ? "DELETE" : "PUT", "/me/library?uris=" + encode(uri), "", response);
  view.status = statusBefore;
  if (!successful(status)) return SpotifyResult::Failed;
  if (current) {
    view.savedKnown = true;
    view.saved = !saved;
    savedRetry = millis() + 20000;
  }
  return saved ? SpotifyResult::Removed : SpotifyResult::Saved;
}

bool Spotify::control(const String& playerId, Control action, int value) {
#ifdef MEDIADECK_DIAGNOSTICS
  view.controlStatus = 0;
#endif
  if (view.player.id.isEmpty() || view.player.id != playerId || !(view.player.controls & action)) return false;
  JsonDocument response;
  const String target = "?device_id=" + encode(view.player.id);
  String path;
  const char* method = "PUT";
  switch (action) {
    case Play: path = "play"; break;
    case Pause: path = "pause"; break;
    case Next: path = "next"; method = "POST"; break;
    case Previous: path = "previous"; method = "POST"; break;
    case Seek: path = "seek"; break;
    case Volume: path = "volume"; break;
    default: return false;
  }
  path = "/me/player/" + path + target;
  if (action == Seek) path += "&position_ms=" + String(long(value) * 1000);
  if (action == Volume) path += "&volume_percent=" + String(value);
  const int status = api(method, path, "", response);
#ifdef MEDIADECK_DIAGNOSTICS
  view.controlStatus = status;
#endif
  if (!successful(status)) return false;
  if (action == Previous || action == Next || action == Seek) positionAt = 0;
  if (action == Volume) view.player.volume = value;
  return true;
}

void Spotify::handle(const Request& request) {
  if (request.kind == RequestKind::Close) {
    active = false;
    view.page = SpotifyPage::NowPlaying;
    nextPoll = 0;
    return;
  }
  if (request.kind == RequestKind::Open) {
    active = true;
    view.page = request.page;
    view.offset = request.value;
    view.status = account.id.isEmpty() ? SpotifyStatus::Unlinked :
                  request.page == SpotifyPage::Search ? SpotifyStatus::Ready : SpotifyStatus::Loading;
    view.items.clear();
    view.more = false;
    view.searching = false;
    view.retryAt = 0;
    view.httpStatus = 0;
    if (request.page == SpotifyPage::Search) {
      view.searchQuery = query = "";
    }
    publish(view);
    nextPoll = 0;
  } else if (request.kind == RequestKind::Search || request.kind == RequestKind::MoreSearch) {
    if (request.kind == RequestKind::Search) {
      active = true;
      view.page = SpotifyPage::Search;
      view.items.clear();
      view.offset = 0;
      view.more = false;
      view.searchQuery = query = request.uri;
    }
    search(request.kind == RequestKind::MoreSearch);
  } else {
    SpotifyResult result;
    if (request.kind == RequestKind::ToggleTrack) {
      result = toggleTrack(request.uri);
    } else {
      bool ok;
      if (request.kind == RequestKind::PlayItem) ok = playItem(request.uri);
      else if (request.kind == RequestKind::SelectDevice) ok = selectDevice(request.uri);
      else ok = control(request.uri, request.control, request.value);
      result = ok ? SpotifyResult::Success : SpotifyResult::Failed;
      if (ok) nextPoll = millis() + 380;
    }
    publish(view);
    completion = result;
  }
}

void Spotify::loop() {
  account = loadAccount();
  bool wasWatching = false;
  bool wasWatchingOutputs = false;
  bool wasSleeping = false;
  for (;;) {
    Request* raw;
    if (unsavedRefresh && int32_t(millis() - nextSave) >= 0) {
      unsavedRefresh = !writeAccount(account);
      nextSave = millis() + 60000;
    }
    if (xQueueReceive(requests, &raw, pdMS_TO_TICKS(160)) == pdPASS) {
      std::unique_ptr<Request> request(raw);
      handle(*request);
    }
    const bool watch = watchingLocal.load() && !account.id.isEmpty();
    if (watch && !wasWatching && !active) nextPoll = 0;
    wasWatching = watch;
    const bool checkOutputs = watchingOutputs.load() && !account.id.isEmpty();
    if (checkOutputs && !wasWatchingOutputs) {
      outputs.store(SpotifyOutputs::Unknown);
      nextDevices = 0;
    }
    wasWatchingOutputs = checkOutputs;
    const bool sleeping = sleepingDisplay.load();
    if (wasSleeping && !sleeping) nextPoll = 0;
    wasSleeping = sleeping;
    if (!sleeping && (active || watch) && view.page != SpotifyPage::Search &&
        (!nextPoll || int32_t(millis() - nextPoll) >= 0)) {
      if (view.page == SpotifyPage::NowPlaying) nowPlaying();
      else if (view.page == SpotifyPage::Devices) discoverDevices();
      else library();
      publish(view);
      nextPoll = view.retryAt ? view.retryAt : millis() + pollDelay();
    }
    if (checkOutputs && (sleeping || view.page != SpotifyPage::Devices) &&
        (!nextDevices || int32_t(millis() - nextDevices) >= 0)) {
      const auto status = view.status;
      const auto retryAt = view.retryAt;
      const auto httpStatus = view.httpStatus;
#ifdef MEDIADECK_DIAGNOSTICS
      const auto apiError = view.apiError;
#endif
      discoverDevices();
      view.status = status;
      view.retryAt = retryAt;
      view.httpStatus = httpStatus;
#ifdef MEDIADECK_DIAGNOSTICS
      view.apiError = apiError;
#endif
    }
    // Keep the TLS connection between regular polls. Free its RAM while the display sleeps, and
    // on Search, where requests are rare and a voice upload needs room for its own TLS session.
    httpsRelease(sleeping || view.page == SpotifyPage::Search ? 0 : 15000);
  }
}

uint32_t Spotify::pollDelay() const {
  if (view.status == SpotifyStatus::Forbidden) return 30000;
  if (view.page == SpotifyPage::Devices) return 8000;
  if (view.page != SpotifyPage::NowPlaying) return 30000;
  const Player& player = view.player;
  if (view.status != SpotifyStatus::Ready || player.state == "playing") {
    // Check again shortly after the current track should end.
    if (player.duration > 0 && player.position >= 0) {
      const int remaining = (player.duration - player.position) * 1000 + 800;
      if (remaining > 0 && remaining < 3000) return std::max(remaining, 1000);
    }
    return 3000;
  }
  return 6000;
}
}

void startSpotify() {
  requests = xQueueCreate(5, sizeof(Request*));
  responses = xQueueCreate(1, sizeof(SpotifyFrame*));
  if (requests && responses && xTaskCreate([](void*) {
        Spotify spotify;
        spotify.loop();
      }, "spotify", 17800, nullptr, 1, nullptr) == pdPASS) return;
  if (requests) vQueueDelete(requests);
  if (responses) vQueueDelete(responses);
  requests = responses = nullptr;
}

SpotifyFrame* nextSpotifyFrame() {
  SpotifyFrame* frame = nullptr;
  if (responses) xQueueReceive(responses, &frame, 0);
  return frame;
}

bool spotifyOpen(SpotifyPage page, int offset) { return enqueue({RequestKind::Open, page, offset, Play, ""}); }
void spotifyClose() { enqueue({RequestKind::Close, SpotifyPage::NowPlaying, 0, Play, ""}); }
void spotifyWatchLocal(bool watch) { watchingLocal.store(watch); }
void spotifyWatchOutputs(bool watch) { watchingOutputs.store(watch); }
void spotifyDisplaySleep(bool sleep) { sleepingDisplay.store(sleep); }
SpotifyOutputs spotifyOutputs() { return outputs.load(); }
bool spotifyPlayItem(const String& uri) {
  return enqueue({RequestKind::PlayItem, SpotifyPage::NowPlaying, 0, Play, uri});
}
bool spotifySearch(const String& query) {
  return !query.isEmpty() && query.length() <= 160 &&
         enqueue({RequestKind::Search, SpotifyPage::Search, 0, Play, query});
}
bool spotifyMoreSearch() { return enqueue({RequestKind::MoreSearch, SpotifyPage::Search, 0, Play, ""}); }
bool spotifySelectDevice(const String& id) {
  return enqueue({RequestKind::SelectDevice, SpotifyPage::Devices, 0, Play, id});
}
bool spotifyControl(const String& playerId, Control action, int value) {
  return enqueue({RequestKind::Control, SpotifyPage::NowPlaying, value, action, playerId});
}
bool spotifyToggleTrack(const String& uri) {
  return enqueue({RequestKind::ToggleTrack, SpotifyPage::NowPlaying, 0, Like, uri});
}
SpotifyResult spotifyResult() { return completion.exchange(SpotifyResult::None); }
bool saveSpotifyLogin(const String& payload) {
  JsonDocument data;
  if (deserializeJson(data, payload)) return false;
  return writeAccount({data["id"] | "", data["refresh"] | ""});
}
bool forgetSpotifyLogin() {
  Preferences store;
  return store.begin("mediadeck-spot", false) && store.clear();
}
