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

struct Backoff {
  Countdown wait;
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
SpotifyProblem problem;
portMUX_TYPE problemLock = portMUX_INITIALIZER_UNLOCKED;
std::atomic<bool> watchingLocal{false};
std::atomic<bool> watchingOutputs{false};
std::atomic<bool> sleepingDisplay{false};
std::atomic<bool> paused{false};
std::atomic<SpotifyOutputs> outputs{SpotifyOutputs::Unknown};

bool successful(int status) { return status >= 200 && status < 300; }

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
  SpotifyFailure lastFailure = SpotifyFailure::None;
  unsigned authFailures = 0;
  uint32_t positionAt = 0;
  // How long the access token lasts, and how long until the next request of each kind.
  Countdown tokenLife, nextPoll, nextSaved, nextDevices, nextSave;
  Backoff authBackoff, apiBackoff[static_cast<unsigned>(ApiGroup::Count)];

  bool token();
  bool failToken(int status, SpotifyStatus failure);
  uint32_t pollDelay() const;
  void setLimit(const String& body, int retry, Backoff& backoff);
  bool applyBackoff(Backoff& backoff);
  int api(const char* method, const String& path, const String& payload, JsonDocument& out);
  int request(const char* method, const String& path, const String& payload, JsonDocument& out);
  static SpotifyFailure failureFor(SpotifyStatus status);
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
  backoff.wait.start(millis(), std::clamp(retry, 1, 86400) * 1000);
  backoff.status = quota ? SpotifyStatus::QuotaExceeded : SpotifyStatus::RateLimited;
  backoff.http = 429;
  applyBackoff(backoff);
}

bool Spotify::applyBackoff(Backoff& backoff) {
  const uint32_t now = millis(), left = backoff.wait.left(now);
  if (!left) return false;
  view.status = backoff.status;
  view.retry.start(now, left);
  view.httpStatus = backoff.http;
  return true;
}

bool Spotify::failToken(int status, SpotifyStatus failure) {
  // Back off 15 s, doubling up to 8 minutes, so a dead network or account never spins.
  const uint32_t wait = std::min(15000u << std::min(authFailures, 5u), 480000u);
  ++authFailures;
  authBackoff.wait.start(millis(), wait);
  authBackoff.status = failure;
  authBackoff.http = status;
  applyBackoff(authBackoff);
  return false;
}

bool Spotify::token() {
  if (!access.isEmpty() && tokenLife.left(millis())) return true;
  if (revoked) {
    view.status = SpotifyStatus::SignIn;
    view.httpStatus = 400;
    return false;
  }
  if (applyBackoff(authBackoff)) return false;
  if (!tlsReady()) {
    view.status = SpotifyStatus::Loading;
    return false;
  }
  const String form = "grant_type=refresh_token&client_id=" + spotifyEncode(account.id) +
                      "&refresh_token=" + spotifyEncode(account.refresh);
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
                             status == 403                    ? SpotifyStatus::Forbidden :
                                                                SpotifyStatus::Offline);
  }
  if (!parsed) return failToken(status, SpotifyStatus::Offline);
  access = String(data["access_token"] | "");
  if (access.isEmpty()) return failToken(status, SpotifyStatus::SignIn);
  authFailures = 0;
  tokenLife.start(millis(), std::clamp((data["expires_in"] | 3600) - 60, 30, 86400) * 1000);
  String rotated = data["refresh_token"] | "";
  if (rotated.length() >= 20 && rotated != account.refresh) {
    account.refresh = rotated;
    // Spotify may invalidate the previous token, so keep retrying until the new one is stored.
    unsavedRefresh = !writeAccount(account);
    nextSave.start(millis(), 60000);
  }
  return true;
}

SpotifyFailure Spotify::failureFor(SpotifyStatus status) {
  switch (status) {
    case SpotifyStatus::RateLimited: return SpotifyFailure::RateLimited;
    case SpotifyStatus::QuotaExceeded: return SpotifyFailure::Quota;
    case SpotifyStatus::Offline: return SpotifyFailure::Offline;
    case SpotifyStatus::Unlinked:
    case SpotifyStatus::SignIn: return SpotifyFailure::SignIn;
    case SpotifyStatus::Forbidden: return SpotifyFailure::Forbidden;
    case SpotifyStatus::ChooseDevice: return SpotifyFailure::NoDevice;
    default: return SpotifyFailure::Unknown;
  }
}

int Spotify::api(const char* method, const String& path, const String& payload, JsonDocument& out) {
  const int status = request(method, path, payload, out);
  if (!successful(status) && lastFailure == SpotifyFailure::None) lastFailure = failureFor(view.status);
  return status;
}

int Spotify::request(const char* method, const String& path, const String& payload, JsonDocument& out) {
  view.retry.stop();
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
  const int status =
      httpsText(String(Api) + path, method, payload, payload.isEmpty() ? "" : "application/json", access, body, retry);
  view.httpStatus = status;
  if (!successful(status)) lastFailure = spotifyFailure(status, body);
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
    backoff.wait.start(millis(), std::clamp(retry, 1, 3600) * 1000);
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
  if (status != 200 || !parseDevices(devices.as<JsonVariantConst>(), view.devices)) {
    outputs.store(SpotifyOutputs::Unknown);
    nextDevices = view.retry;
    if (!nextDevices.started()) nextDevices.start(millis(), 8000);
    return false;
  }
  outputs.store(view.devices.empty() ? SpotifyOutputs::Empty : SpotifyOutputs::Available);
  nextDevices.start(millis(), 12000);
  if (view.page == SpotifyPage::Devices) {
    const int lastPage = view.devices.empty() ? 0 : (int(view.devices.size()) - 1) / SpotifyPageSize * SpotifyPageSize;
    view.offset = std::clamp(view.offset, 0, lastPage);
    view.more = view.offset + SpotifyPageSize < int(view.devices.size());
  }
  view.status = SpotifyStatus::Ready;
  return true;
}

bool Spotify::selectDevice(const String& id) {
  if (!discoverDevices()) return false;
  auto target =
      std::find_if(view.devices.begin(), view.devices.end(), [&](const auto& device) { return device.id == id; });
  if (target == view.devices.end()) return false;
  const bool otherActive =
      std::any_of(view.devices.begin(), view.devices.end(), [](const auto& device) { return device.active; });
  if (!target->active && otherActive) {
    JsonDocument args, response;
    args["device_ids"].to<JsonArray>().add(id);
    String payload;
    serializeJson(args, payload);
    if (!successful(api("PUT", "/me/player", payload, response))) return false;
    for (auto& device : view.devices) device.active = device.id == id;
  }
  if (view.selectedDevice != id) saveOutput(id, target->name);
  view.selectedDevice = id;
  return true;
}

void Spotify::nowPlaying() {
  JsonDocument data;
  const int status = api("GET", "/me/player?additional_types=episode&market=from_token", "", data);
  if (status != 200 && status != 204) return;
  SpotifyPlayback now;
  if (!parsePlayback(data.as<JsonVariantConst>(), now)) {
    view.player = {};
    view.sampled = millis();
    view.spotifyLink = view.trackUri = "";
    view.savedKnown = false;
    positionAt = 0;
    view.status = SpotifyStatus::Ready;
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
  view.status = SpotifyStatus::Ready;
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
    if (readSaved(uri, view.saved)) view.savedKnown = true;
    view.status = SpotifyStatus::Ready;
    view.retry.stop();
    view.httpStatus = status;
#ifdef MEDIADECK_DIAGNOSTICS
    view.apiError = "";
#endif
  }
}

void Spotify::library() {
  JsonDocument data;
  const bool playlists = view.page == SpotifyPage::Playlists;
  const String path = String(playlists ? "/me/playlists" : "/me/tracks") + "?limit=" + String(SpotifyPageSize) +
                      "&offset=" + String(view.offset);
  if (api("GET", path, "", data) != 200) return;
  view.items.clear();
  view.more = parseLibrary(data.as<JsonVariantConst>(), playlists, view.items);
  view.status = SpotifyStatus::Ready;
}

void Spotify::search(bool more) {
  if (view.page != SpotifyPage::Search || query.isEmpty() || (more && !view.more)) return;
  view.searching = true;
  publish(view);
  const String parameters =
      "/search?q=" + spotifyEncode(query) + "&limit=" + String(SpotifyPageSize) + "&offset=" + String(view.offset);
  // Search rejects market=from_token without the user-read-private scope, which linking doesn't request.
  JsonDocument data;
  const int status = api("GET", parameters + "&type=track%2Calbum%2Cartist%2Cplaylist", "", data);
#ifdef MEDIADECK_DIAGNOSTICS
  view.searchStatus = status;
#endif
  if (status == 200) {
    view.more = parseSearch(data.as<JsonVariantConst>(), searchWords(query), view.items, SearchLimit);
    view.offset += SpotifyPageSize;
    view.status = SpotifyStatus::Ready;
  } else if (view.status == SpotifyStatus::Ready) {
    view.status = SpotifyStatus::Offline;
  }
  view.searching = false;
  publish(view);
}

bool Spotify::playItem(const String& uri) {
  const bool context = spotifyUri(uri, "playlist") || spotifyUri(uri, "album") || spotifyUri(uri, "artist");
  if (!(context || spotifyUri(uri, "track")) || !discoverDevices()) return false;
  // Prefer the remembered output, then whatever is active, then the only device available.
  auto target = std::find_if(view.devices.begin(), view.devices.end(),
                             [&](const auto& device) { return device.id == view.selectedDevice; });
  if (view.selectedDevice.isEmpty() || target == view.devices.end()) {
    target = std::find_if(view.devices.begin(), view.devices.end(), [](const auto& device) { return device.active; });
  }
  if (target == view.devices.end() && view.devices.size() == 1) target = view.devices.begin();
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
      if (starting && spotifyUri(item.uri, "track")) tracks.add(item.uri);
    }
    if (!tracks.size()) tracks.add(uri);
  }
  String payload;
  serializeJson(args, payload);
  if (!successful(api("PUT", "/me/player/play?device_id=" + spotifyEncode(target->id), payload, response)))
    return false;
  view.page = SpotifyPage::NowPlaying;
  view.player = {};
  view.status = SpotifyStatus::Ready;
  return true;
}

bool Spotify::readSaved(const String& uri, bool& saved) {
  JsonDocument response;
  if (api("GET", "/me/library/contains?uris=" + spotifyEncode(uri), "", response) != 200 || !response[0].is<bool>()) {
    return false;
  }
  saved = response[0].as<bool>();
  return true;
}

SpotifyResult Spotify::toggleTrack(const String& uri) {
  if (!spotifyUri(uri, "track")) return SpotifyResult::Failed;
  const bool current = uri == view.trackUri;
  bool saved = view.saved;
  if (!(current && view.savedKnown) && !readSaved(uri, saved)) return SpotifyResult::Failed;
  JsonDocument response;
  const int status = api(saved ? "DELETE" : "PUT", "/me/library?uris=" + spotifyEncode(uri), "", response);
  if (!successful(status)) return SpotifyResult::Failed;
  if (current) {
    view.savedKnown = true;
    view.saved = !saved;
    nextSaved.start(millis(), 20000);
  }
  return saved ? SpotifyResult::Removed : SpotifyResult::Saved;
}

bool Spotify::control(const String& playerId, Control action, int value) {
#ifdef MEDIADECK_DIAGNOSTICS
  view.controlStatus = 0;
#endif
  if (view.player.id.isEmpty() || view.player.id != playerId || !(view.player.controls & action)) return false;
  JsonDocument response;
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
    SpotifyResult result;
    const auto status = view.status;
    const auto retry = view.retry;
    lastFailure = SpotifyFailure::None;
    if (request.kind == RequestKind::ToggleTrack) {
      result = toggleTrack(request.uri);
    } else {
      bool ok;
      if (request.kind == RequestKind::PlayItem) ok = playItem(request.uri);
      else if (request.kind == RequestKind::SelectDevice) ok = selectDevice(request.uri);
      else ok = control(request.uri, request.control, request.value);
      result = ok ? SpotifyResult::Success : SpotifyResult::Failed;
      if (ok) nextPoll.start(millis(), 380);
    }
    if (result == SpotifyResult::Failed) {
      portENTER_CRITICAL(&problemLock);
      // A command refused before any request means no device was ready or the control isn't allowed.
      problem.reason = lastFailure != SpotifyFailure::None        ? lastFailure :
                       view.status == SpotifyStatus::ChooseDevice ? SpotifyFailure::NoDevice :
                                                                    SpotifyFailure::Restricted;
      problem.retry = view.retry;
      portEXIT_CRITICAL(&problemLock);
      // A toast explains the failure, so the page keeps showing what it did before the command.
      if (view.status != SpotifyStatus::ChooseDevice) {
        view.status = status;
        view.retry = retry;
      }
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
      else if (view.page == SpotifyPage::Devices) discoverDevices();
      else library();
      publish(view);
      nextPoll = view.retry;
      if (!nextPoll.started()) nextPoll.start(millis(), pollDelay());
    }
    if (checkOutputs && (sleeping || view.page != SpotifyPage::Devices) && !nextDevices.left(millis())) {
      const auto status = view.status;
      const auto retry = view.retry;
      const auto httpStatus = view.httpStatus;
#ifdef MEDIADECK_DIAGNOSTICS
      const auto apiError = view.apiError;
#endif
      discoverDevices();
      view.status = status;
      view.retry = retry;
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
