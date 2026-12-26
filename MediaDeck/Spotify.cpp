#include "Spotify.h"
#include "Pulse.h"
#include "SpotifyParse.h"
#include "Lan.h"
#include "LocalArt.h"

#include <ArduinoJson.h>
#include <Preferences.h>
#include <WiFi.h>
#include <algorithm>
#include <atomic>

namespace {
constexpr int SearchLimit = 96;
constexpr char Api[] = "https://api.spotify.com/v1";
constexpr char TokenUrl[] = "https://accounts.spotify.com/api/token";
enum class RequestKind { Open, Close, PlayItem, SelectDevice, Control, ToggleTrack, Search, MoreSearch, ForgetOutput };
enum class ApiGroup { PlaybackState, PlaybackControl, Devices, Playlists, Library, Search, Count };

// How a request ended. Only show() lets it change the page.
struct Reply {
  Reply(SpotifyFailure failure = SpotifyFailure::None, int http = 0) : failure(failure), http(http) {}
  SpotifyFailure failure;
  int http;
  Countdown retry;  // Started when similar requests should wait.
#ifdef MEDIADECK_DIAGNOSTICS
  String error;
#endif
  bool ok() const { return failure == SpotifyFailure::None; }
};

Reply replyTo(int http, const String& body, int retryAfter) {
  Reply reply{spotifyFailure(http, body), http};
  if (const uint32_t wait = spotifyWait(reply.failure, retryAfter)) reply.retry.start(millis(), wait);
#ifdef MEDIADECK_DIAGNOSTICS
  JsonDocument data;
  if (!reply.ok() && !deserializeJson(data, body)) {
    reply.error = String(data["error"]["message"] | "").substring(0, 100);
  }
#endif
  return reply;
}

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
SpotifyProblem problem;
portMUX_TYPE problemLock = portMUX_INITIALIZER_UNLOCKED;
std::atomic<bool> watchingLocal{false};
std::atomic<bool> watchingOutputs{false};
std::atomic<bool> sleepingDisplay{false};
std::atomic<bool> paused{false};
std::atomic<SpotifyOutputs> outputs{SpotifyOutputs::Unknown};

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

// The output picked on the Devices page, kept as an ID and the name to show in Settings.
void saveOutput(const String& id, const String& name) {
  Preferences store;
  if (!store.begin("mediadeck-spot", false)) return;
  if (id.isEmpty()) {
    if (store.isKey("output")) store.remove("output");
    return;
  }
  JsonDocument data;
  data["id"] = id;
  data["name"] = name;
  String payload;
  serializeJson(data, payload);
  store.putString("output", payload);
}

SpotifyAccount readAccount(String* outputId = nullptr) {
  Preferences store;
  SpotifyAccount account;
  if (!store.begin("mediadeck-spot", true)) return account;
  JsonDocument login, output;
  account.linked = !deserializeJson(login, store.getString("login")) && validClientId(login["id"] | "");
  if (!deserializeJson(output, store.getString("output"))) {
    account.output = output["name"] | "";
    if (outputId) *outputId = output["id"] | "";
  }
  return account;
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
  uint32_t positionAt = 0;
  // How long the access token lasts, and how long until the next request of each kind.
  Countdown tokenLife, nextPoll, nextSaved, nextDevices, nextSave;
  // The last failure that asked to wait. It answers further requests until the wait is over.
  Reply authLimit, apiLimits[static_cast<unsigned>(ApiGroup::Count)];

  Reply token();
  Reply failToken(SpotifyFailure failure, int http);
  uint32_t pollDelay() const;
  Reply api(const char* method, const String& path, const String& payload = "", JsonDocument* out = nullptr);
  void show(const Reply& reply);
  void nowPlaying();
  void library();
  void search(bool more);
  Reply discoverDevices();
  Reply selectDevice(const String& id);
  Reply playItem(const String& uri);
  Reply control(const String& playerId, Control action, int value);
  Reply readSaved(const String& uri, bool& saved);
  Reply toggleTrack(const String& uri, bool& saved);
  void handle(const Request& request);
};

Reply Spotify::failToken(SpotifyFailure failure, int http) {
  // Back off 15 s, doubling up to 8 minutes, so a dead network or account never spins.
  const uint32_t wait = std::min(15000u << std::min(authFailures, 5u), 480000u);
  ++authFailures;
  authLimit = {failure, http};
  authLimit.retry.start(millis(), wait);
  return authLimit;
}

Reply Spotify::token() {
  if (!access.isEmpty() && tokenLife.left(millis())) return {};
  if (revoked) return {SpotifyFailure::SignIn, 400};
  if (authLimit.retry.left(millis())) return authLimit;
  if (!tlsReady()) return {SpotifyFailure::NotReady};
  const String form = "grant_type=refresh_token&client_id=" + spotifyEncode(account.id) +
                      "&refresh_token=" + spotifyEncode(account.refresh);
  String body;
  int retryAfter;
  const int http = httpsText(TokenUrl, "POST", form, "application/x-www-form-urlencoded", "", body, retryAfter);
  if (http == 429) return authLimit = replyTo(http, body, retryAfter);
  JsonDocument data;
  const bool parsed = !deserializeJson(data, body);
  if (http != 200) {
    const char* error = parsed ? (data["error"] | "") : "";
    if (!strcmp(error, "invalid_grant") || !strcmp(error, "invalid_client")) {
      revoked = true;
      return {SpotifyFailure::SignIn, http};
    }
    return failToken((http == 400 || http == 401) ? SpotifyFailure::SignIn :
                     http == 403                  ? SpotifyFailure::Forbidden :
                                                    SpotifyFailure::Offline,
                     http);
  }
  if (!parsed) return failToken(SpotifyFailure::Offline, http);
  access = String(data["access_token"] | "");
  if (access.isEmpty()) return failToken(SpotifyFailure::SignIn, http);
  authFailures = 0;
  tokenLife.start(millis(), std::clamp((data["expires_in"] | 3600) - 60, 30, 86400) * 1000);
  String rotated = data["refresh_token"] | "";
  if (rotated.length() >= 20 && rotated != account.refresh) {
    account.refresh = rotated;
    // Spotify may invalidate the previous token, so keep retrying until the new one is stored.
    unsavedRefresh = !writeAccount(account);
    nextSave.start(millis(), 60000);
  }
  return {};
}

// Sends one request. Pass `out` to read a JSON response; an empty 204 leaves it empty.
Reply Spotify::api(const char* method, const String& path, const String& payload, JsonDocument* out) {
  if (account.id.isEmpty()) return {SpotifyFailure::Unlinked};
  if (WiFi.status() != WL_CONNECTED) return {SpotifyFailure::Offline};
  Reply& limit = apiLimits[static_cast<unsigned>(apiGroup(method, path))];
  if (limit.retry.left(millis())) return limit;
  if (const Reply login = token(); !login.ok()) return login;
  String body;
  int retryAfter;
  const int http = httpsText(String(Api) + path, method, payload, payload.isEmpty() ? "" : "application/json", access,
                             body, retryAfter);
  Reply reply = replyTo(http, body, retryAfter);
  if (http == 401) access = "";
  if (reply.retry.started()) limit = reply;
  if (reply.ok() && out && http != 204 && deserializeJson(*out, body)) reply.failure = SpotifyFailure::Offline;
  return reply;
}

void Spotify::show(const Reply& reply) {
  view.status = spotifyStatus(reply.failure, view.status);
  view.retry = reply.retry;
  view.httpStatus = reply.http;
#ifdef MEDIADECK_DIAGNOSTICS
  view.apiError = reply.error;
#endif
}

Reply Spotify::discoverDevices() {
  JsonDocument devices;
  Reply reply = api("GET", "/me/player/devices", "", &devices);
  if (reply.ok() && !parseDevices(devices.as<JsonVariantConst>(), view.devices)) {
    reply.failure = SpotifyFailure::Unknown;
  }
  if (!reply.ok()) {
    outputs.store(SpotifyOutputs::Unknown);
    nextDevices = reply.retry;
    if (!nextDevices.started()) nextDevices.start(millis(), 8000);
    return reply;
  }
  outputs.store(view.devices.empty() ? SpotifyOutputs::Empty : SpotifyOutputs::Available);
  nextDevices.start(millis(), 12000);
  if (view.page == SpotifyPage::Devices) {
    const int lastPage = view.devices.empty() ? 0 : (int(view.devices.size()) - 1) / SpotifyPageSize * SpotifyPageSize;
    view.offset = std::clamp(view.offset, 0, lastPage);
    view.more = view.offset + SpotifyPageSize < int(view.devices.size());
  }
  return reply;
}

Reply Spotify::selectDevice(const String& id) {
  Reply reply = discoverDevices();
  if (!reply.ok()) return reply;
  auto target =
      std::find_if(view.devices.begin(), view.devices.end(), [&](const auto& device) { return device.id == id; });
  if (target == view.devices.end()) return {SpotifyFailure::Restricted};
  const bool otherActive =
      std::any_of(view.devices.begin(), view.devices.end(), [](const auto& device) { return device.active; });
  if (!target->active && otherActive) {
    JsonDocument args;
    args["device_ids"].to<JsonArray>().add(id);
    String payload;
    serializeJson(args, payload);
    reply = api("PUT", "/me/player", payload);
    if (!reply.ok()) return reply;
    for (auto& device : view.devices) device.active = device.id == id;
  }
  if (view.selectedDevice != id) saveOutput(id, target->name);
  view.selectedDevice = id;
  show(reply);
  return reply;
}

void Spotify::nowPlaying() {
  JsonDocument data;
  const Reply reply = api("GET", "/me/player?additional_types=episode&market=from_token", "", &data);
  show(reply);
  if (!reply.ok()) return;
  SpotifyPlayback now;
  if (!parsePlayback(data.as<JsonVariantConst>(), now)) {
    view.player = {};
    view.sampled = millis();
    view.spotifyLink = view.trackUri = "";
    view.savedKnown = false;
    positionAt = 0;
    return;
  }
  const String uri = now.uri;
  Player& player = now.player;
  const bool changed = uri != view.trackUri || player.id != view.player.id || player.title != view.player.title;
  const uint32_t sampled = millis();
  if (player.duration <= 0 && !changed) player.duration = view.player.duration;
  if (changed) positionAt = 0;
  if (now.progressValid) {
    positionAt = sampled;
  } else if (!uri.isEmpty() && positionAt && sampled - positionAt < 12000 && view.player.position >= 0) {
    const bool continuous = player.state == "playing" && view.player.state == "playing";
    player.position = view.player.position + (continuous ? (sampled - view.sampled) / 1000 : 0);
    player.positionEstimated = true;
  }
  if (now.canSeek && player.duration > 0 && player.position >= 0) player.controls |= Seek;
  if (!now.artUrl.isEmpty()) {
    if (view.player.artKey == now.artUrl) player.art = view.player.art;
    if (active && !player.art) player.art = artworkFor(now.artUrl);
  }
  view.player = std::move(player);
  view.sampled = sampled;
  view.spotifyLink = now.link;
  if (changed) {
    view.trackUri = uri;
    view.savedKnown = false;
    nextSaved.stop();
    publish(view);
  }
  if (!nextSaved.left(sampled) && spotifyUri(uri, "track")) {
    // The Library group is rate-limited separately, so recheck sparingly after the track change.
    nextSaved.start(sampled, 120000);
    if (readSaved(uri, view.saved).ok()) view.savedKnown = true;
  }
}

void Spotify::library() {
  JsonDocument data;
  const bool playlists = view.page == SpotifyPage::Playlists;
  const String path = String(playlists ? "/me/playlists" : "/me/tracks") + "?limit=" + String(SpotifyPageSize) +
                      "&offset=" + String(view.offset);
  const Reply reply = api("GET", path, "", &data);
  show(reply);
  if (!reply.ok()) return;
  view.items.clear();
  view.more = parseLibrary(data.as<JsonVariantConst>(), playlists, view.items);
}

void Spotify::search(bool more) {
  if (view.page != SpotifyPage::Search || query.isEmpty() || (more && !view.more)) return;
  view.searching = true;
  publish(view);
  const String parameters =
      "/search?q=" + spotifyEncode(query) + "&limit=" + String(SpotifyPageSize) + "&offset=" + String(view.offset);
  // Search rejects market=from_token without the user-read-private scope, which linking doesn't request.
  JsonDocument data;
  const Reply reply = api("GET", parameters + "&type=track%2Calbum%2Cartist%2Cplaylist", "", &data);
  show(reply);
#ifdef MEDIADECK_DIAGNOSTICS
  view.searchStatus = reply.http;
#endif
  if (reply.ok()) {
    view.more = parseSearch(data.as<JsonVariantConst>(), searchWords(query), view.items, SearchLimit);
    view.offset += SpotifyPageSize;
  } else if (view.status == SpotifyStatus::Ready) {
    view.status = SpotifyStatus::Offline;
  }
  view.searching = false;
  publish(view);
}

Reply Spotify::playItem(const String& uri) {
  const bool context = spotifyUri(uri, "playlist") || spotifyUri(uri, "album") || spotifyUri(uri, "artist");
  if (!context && !spotifyUri(uri, "track")) return {SpotifyFailure::Restricted};
  const Reply found = discoverDevices();
  if (!found.ok()) return found;
  // Prefer the remembered output, then whatever is active, then the only device available.
  auto target = std::find_if(view.devices.begin(), view.devices.end(),
                             [&](const auto& device) { return device.id == view.selectedDevice; });
  if (view.selectedDevice.isEmpty() || target == view.devices.end()) {
    target = std::find_if(view.devices.begin(), view.devices.end(), [](const auto& device) { return device.active; });
  }
  if (target == view.devices.end() && view.devices.size() == 1) target = view.devices.begin();
  if (target == view.devices.end()) {
    show(found);
    view.status = SpotifyStatus::ChooseDevice;
    return {SpotifyFailure::NoDevice};
  }
  JsonDocument args;
  if (context) args["context_uri"] = uri;
  else if (view.page == SpotifyPage::Search) args["uris"].to<JsonArray>().add(uri);
  else {
    auto tracks = args["uris"].to<JsonArray>();
    bool starting = false;
    for (const auto& item : view.items) {
      if (item.uri == uri) starting = true;
      if (starting && spotifyUri(item.uri, "track")) tracks.add(item.uri);
    }
    if (!tracks.size()) tracks.add(uri);
  }
  String payload;
  serializeJson(args, payload);
  const Reply reply = api("PUT", "/me/player/play?device_id=" + spotifyEncode(target->id), payload);
  if (!reply.ok()) return reply;
  view.page = SpotifyPage::NowPlaying;
  view.player = {};
  show(reply);
  return reply;
}

Reply Spotify::readSaved(const String& uri, bool& saved) {
  JsonDocument response;
  Reply reply = api("GET", "/me/library/contains?uris=" + spotifyEncode(uri), "", &response);
  if (!reply.ok()) return reply;
  if (response[0].is<bool>()) saved = response[0].as<bool>();
  else reply.failure = SpotifyFailure::Unknown;
  return reply;
}

// Adds the track to Liked Songs or removes it. `saved` tells which on success.
Reply Spotify::toggleTrack(const String& uri, bool& saved) {
  if (!spotifyUri(uri, "track")) return {SpotifyFailure::Restricted};
  const bool current = uri == view.trackUri;
  bool before = view.saved;
  if (!(current && view.savedKnown)) {
    if (const Reply reply = readSaved(uri, before); !reply.ok()) return reply;
  }
  const Reply reply = api(before ? "DELETE" : "PUT", "/me/library?uris=" + spotifyEncode(uri));
  if (!reply.ok()) return reply;
  saved = !before;
  if (current) {
    view.savedKnown = true;
    view.saved = saved;
    nextSaved.start(millis(), 20000);
  }
  return reply;
}

Reply Spotify::control(const String& playerId, Control action, int value) {
  if (view.player.id.isEmpty() || view.player.id != playerId || !(view.player.controls & action)) {
    return {SpotifyFailure::Restricted};
  }
  const String target = "?device_id=" + spotifyEncode(view.player.id);
  String path;
  const char* method = "PUT";
  switch (action) {
    case Play: path = "play"; break;
    case Pause: path = "pause"; break;
    case Next:
      path = "next";
      method = "POST";
      break;
    case Previous:
      path = "previous";
      method = "POST";
      break;
    case Seek: path = "seek"; break;
    case Volume: path = "volume"; break;
    default: return {SpotifyFailure::Restricted};
  }
  path = "/me/player/" + path + target;
  if (action == Seek) path += "&position_ms=" + String(long(value) * 1000);
  if (action == Volume) path += "&volume_percent=" + String(value);
  const Reply reply = api(method, path);
  if (!reply.ok()) return reply;
  if (action == Previous || action == Next || action == Seek) positionAt = 0;
  if (action == Volume) view.player.volume = value;
  return reply;
}

void Spotify::handle(const Request& request) {
  if (request.kind == RequestKind::ForgetOutput) {
    view.selectedDevice = "";
    saveOutput("", "");
    publish(view);
    return;
  }
  if (request.kind == RequestKind::Close) {
    active = false;
    view.page = SpotifyPage::NowPlaying;
    nextPoll.stop();
    return;
  }
  if (request.kind == RequestKind::Open) {
    active = true;
    view.page = request.page;
    view.offset = request.value;
    view.status = account.id.isEmpty()                ? SpotifyStatus::Unlinked :
                  request.page == SpotifyPage::Search ? SpotifyStatus::Ready :
                                                        SpotifyStatus::Loading;
    view.items.clear();
    view.more = false;
    view.searching = false;
    view.retry.stop();
    view.httpStatus = 0;
    if (request.page == SpotifyPage::Search) { view.searchQuery = query = ""; }
    publish(view);
    nextPoll.stop();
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
    // A toast explains a failed command, so the page keeps showing what it did before.
    Reply reply;
    auto result = SpotifyResult::Success;
    if (request.kind == RequestKind::ToggleTrack) {
      bool saved = false;
      reply = toggleTrack(request.uri, saved);
      result = saved ? SpotifyResult::Saved : SpotifyResult::Removed;
    } else {
      if (request.kind == RequestKind::PlayItem) reply = playItem(request.uri);
      else if (request.kind == RequestKind::SelectDevice) reply = selectDevice(request.uri);
      else reply = control(request.uri, request.control, request.value);
      if (reply.ok()) nextPoll.start(millis(), 380);
    }
#ifdef MEDIADECK_DIAGNOSTICS
    view.controlStatus = reply.http;
    view.apiError = reply.error;
#endif
    if (!reply.ok()) {
      result = SpotifyResult::Failed;
      portENTER_CRITICAL(&problemLock);
      problem = {reply.failure, reply.retry};
      portEXIT_CRITICAL(&problemLock);
    }
    publish(view);
    completion = result;
  }
}

void Spotify::loop() {
  account = loadAccount();
  readAccount(&view.selectedDevice);
  bool wasWatching = false;
  bool wasWatchingOutputs = false;
  bool wasSleeping = false;
  for (;;) {
    pulse(Worker::Spotify);
    Request* raw;
    if (unsavedRefresh && !nextSave.left(millis())) {
      unsavedRefresh = !writeAccount(account);
      nextSave.start(millis(), 60000);
    }
    if (xQueueReceive(requests, &raw, pdMS_TO_TICKS(160)) == pdPASS) {
      std::unique_ptr<Request> request(raw);
      handle(*request);
    }
    const bool watch = watchingLocal.load() && !account.id.isEmpty();
    if (watch && !wasWatching && !active) nextPoll.stop();
    wasWatching = watch;
    const bool checkOutputs = watchingOutputs.load() && !account.id.isEmpty();
    if (checkOutputs && !wasWatchingOutputs) {
      outputs.store(SpotifyOutputs::Unknown);
      nextDevices.stop();
    }
    wasWatchingOutputs = checkOutputs;
    const bool sleeping = sleepingDisplay.load() || paused.load();
    if (wasSleeping && !sleeping) nextPoll.stop();
    wasSleeping = sleeping;
    if (!sleeping && (active || watch) && view.page != SpotifyPage::Search && !nextPoll.left(millis())) {
      if (view.page == SpotifyPage::NowPlaying) nowPlaying();
      else if (view.page == SpotifyPage::Devices) show(discoverDevices());
      else library();
      publish(view);
      nextPoll = view.retry;
      if (!nextPoll.started()) nextPoll.start(millis(), pollDelay());
    }
    if (checkOutputs && (sleeping || view.page != SpotifyPage::Devices) && !nextDevices.left(millis())) {
      discoverDevices();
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
}  // namespace

void startSpotify() {
  requests = xQueueCreate(5, sizeof(Request*));
  responses = xQueueCreate(1, sizeof(SpotifyFrame*));
  if (requests && responses &&
      xTaskCreate(
          [](void*) {
            Spotify spotify;
            spotify.loop();
          },
          "spotify", 17800, nullptr, 1, nullptr) == pdPASS)
    return;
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
bool spotifyClose() { return enqueue({RequestKind::Close, SpotifyPage::NowPlaying, 0, Play, ""}); }
void spotifyWatchLocal(bool watch) { watchingLocal.store(watch); }
void spotifyWatchOutputs(bool watch) { watchingOutputs.store(watch); }
void spotifyDisplaySleep(bool sleep) { sleepingDisplay.store(sleep); }
void spotifyPause(bool pause) { paused.store(pause); }
SpotifyOutputs spotifyOutputs() { return outputs.load(); }
bool spotifyPlayItem(const String& uri) {
  return enqueue({RequestKind::PlayItem, SpotifyPage::NowPlaying, 0, Play, uri});
}
bool spotifySearch(const String& query) {
  return !query.isEmpty() && query.length() <= MaxSearchQuery &&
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
SpotifyProblem spotifyProblem() {
  portENTER_CRITICAL(&problemLock);
  const SpotifyProblem copy = problem;
  portEXIT_CRITICAL(&problemLock);
  return copy;
}
bool saveSpotifyLogin(const String& payload) {
  JsonDocument data;
  if (deserializeJson(data, payload)) return false;
  return writeAccount({data["id"] | "", data["refresh"] | ""});
}
SpotifyAccount spotifyAccount() { return readAccount(); }
bool spotifyForgetOutput() { return enqueue({RequestKind::ForgetOutput, SpotifyPage::NowPlaying, 0, Play, ""}); }
bool forgetSpotifyLogin() {
  Preferences store;
  return store.begin("mediadeck-spot", false) && store.clear();
}
