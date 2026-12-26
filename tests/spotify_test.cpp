#include "check.h"
#include "SpotifyParse.h"

namespace {
JsonDocument json(const char* text) {
  JsonDocument document;
  CHECK(!deserializeJson(document, text));
  return document;
}

constexpr char Track[] = "spotify:track:4uLU6hMCjMI75M1A2tKUQC";
}  // namespace

TEST(spotify_uris_and_encoding) {
  CHECK(spotifyUri(Track, "track"));
  CHECK(!spotifyUri(Track, "album"));
  CHECK(!spotifyUri("spotify:track:short", "track"));
  CHECK(!spotifyUri("spotify:track:4uLU6hMCjMI75M1A2tKU-C", "track"));
  CHECK_TEXT(spotifyEncode("miles davis/kind of blue?"), "miles%20davis%2Fkind%20of%20blue%3F");
  CHECK_TEXT(spotifyEncode("caf\xC3\xA9"), "caf%C3%A9");
  CHECK(validClientId("0123456789abcdef0123456789ABCDEF"));
  CHECK(!validClientId("0123456789abcdef"));
}

TEST(search_words_and_ranking) {
  CHECK_TEXT(searchWords("  Miles   Davis - Kind of Blue!"), "miles davis kind of blue");
  const String query = searchWords("miles davis");
  CHECK(searchScore({"Miles Davis", "", "", "artist", ""}, query) == 100);
  CHECK(searchScore({"Miles", "Davis", "", "track", ""}, query) == 95);
  CHECK(searchScore({"Miles Davis Quintet", "", "", "album", ""}, query) == 80);
  CHECK(searchScore({"So What", "Miles Davis", "", "track", ""}, query) == 65);
  CHECK(searchScore({"Davis Cup", "Miles Away", "", "track", ""}, query) == 4);
}

TEST(playback_keeps_only_links_to_spotify) {
  const auto data = json(R"({
    "device": {"id": "abc", "is_active": true},
    "item": {"name": "So What", "external_urls": {"spotify": "https://example.com/track/x"}}
  })");
  SpotifyPlayback playback;
  CHECK(parsePlayback(data.as<JsonVariantConst>(), playback));
  CHECK_TEXT(playback.link, "");
}

TEST(playback_parses_a_playing_track) {
  const auto data = json(R"({
    "device": {"id": "abc", "name": "Kitchen", "is_active": true, "is_restricted": false,
               "volume_percent": 40, "supports_volume": true},
    "is_playing": true, "progress_ms": 61500,
    "actions": {"disallows": {"skipping_prev": true}},
    "item": {"uri": "spotify:track:4uLU6hMCjMI75M1A2tKUQC", "name": "So What", "duration_ms": 562000,
             "artists": [{"name": "Miles Davis"}],
             "album": {"images": [{"url": "big"}, {"url": "medium"}, {"url": "small"}]},
             "external_urls": {"spotify": "https://open.spotify.com/track/x"}}
  })");
  SpotifyPlayback playback;
  CHECK(parsePlayback(data.as<JsonVariantConst>(), playback));
  const Player& player = playback.player;
  CHECK_TEXT(player.id, "abc");
  CHECK_TEXT(player.name, "Kitchen");
  CHECK_TEXT(player.title, "So What");
  CHECK_TEXT(player.detail, "Miles Davis");
  CHECK(player.state == PlayerState::Playing);
  CHECK(player.duration == 562 && player.position == 61 && playback.progressValid);
  CHECK(player.volume == 40);
  CHECK(player.controls == (Pause | Next | Volume | Like));
  CHECK(playback.canSeek);
  CHECK_TEXT(playback.artUrl, "medium");
  CHECK_TEXT(playback.link, "https://open.spotify.com/track/x");
}

TEST(playback_parses_a_paused_episode_on_a_restricted_device) {
  const auto data = json(R"({
    "device": {"id": "tv", "name": "TV", "is_active": true, "is_restricted": true},
    "is_playing": false, "progress_ms": 999999,
    "item": {"uri": "spotify:episode:4uLU6hMCjMI75M1A2tKUQC", "name": "Episode 1", "duration_ms": 1000,
             "show": {"name": "The Show"}, "images": [{"url": "cover"}]}
  })");
  SpotifyPlayback playback;
  CHECK(parsePlayback(data.as<JsonVariantConst>(), playback));
  CHECK_TEXT(playback.player.detail, "The Show");
  CHECK(playback.player.state == PlayerState::Paused);
  CHECK(!playback.progressValid && playback.player.position == -1);
  CHECK(playback.player.controls == 0);
  CHECK(!playback.canSeek);
  CHECK_TEXT(playback.artUrl, "cover");
}

TEST(playback_without_an_active_device) {
  SpotifyPlayback playback;
  CHECK(!parsePlayback(JsonVariantConst(), playback));
  const auto idle = json(R"({"device": {"id": "abc", "is_active": false}})");
  CHECK(!parsePlayback(idle.as<JsonVariantConst>(), playback));
}

TEST(devices_skip_restricted_entries_and_sort_by_name) {
  const auto data = json(R"({"devices": [
    {"id": "2", "name": "Speaker", "type": "Speaker", "is_active": false, "is_restricted": false},
    {"id": "1", "name": "Car", "type": "Automobile", "is_active": true, "is_restricted": true},
    {"id": "3", "name": "Laptop", "type": "Computer", "is_active": true, "is_restricted": false},
    {"name": "No id", "is_restricted": false}
  ]})");
  std::vector<SpotifyDevice> devices;
  CHECK(parseDevices(data.as<JsonVariantConst>(), devices));
  CHECK(devices.size() == 2);
  CHECK_TEXT(devices[0].name, "Laptop");
  CHECK(devices[0].active);
  CHECK_TEXT(devices[1].id, "2");
  CHECK(!parseDevices(json("{}").as<JsonVariantConst>(), devices));
  CHECK(devices.size() == 2);
}

TEST(library_pages_keep_only_valid_uris) {
  const auto data = json(R"({"next": "https://api.spotify.com/v1/me/tracks?offset=4", "items": [
    {"track": {"uri": "spotify:track:4uLU6hMCjMI75M1A2tKUQC", "name": "So What", "artists": [{"name": "Miles Davis"}],
      "album": {"images": [{"url": "large"}, {"url": "small"}]}}},
    {"track": {"uri": "spotify:local:abc", "name": "Local file"}}
  ]})");
  std::vector<SpotifyItem> items;
  CHECK(parseLibrary(data.as<JsonVariantConst>(), false, items));
  CHECK(items.size() == 1);
  CHECK_TEXT(items[0].subtitle, "Miles Davis");
  CHECK_TEXT(items[0].artUrl, "small");
  const auto playlists = json(R"({"next": null, "items": [
    {"uri": "spotify:playlist:37i9dQZF1DXbITWG1ZJKYt", "name": "Jazz Classics", "images": [{"url": "cover"}]},
    {"uri": "spotify:playlist:37i9dQZF1DXbITWG1ZJKYu", "name": "Empty", "images": null}]})");
  items.clear();
  CHECK(!parseLibrary(playlists.as<JsonVariantConst>(), true, items));
  CHECK_TEXT(items[0].name, "Jazz Classics");
  CHECK_TEXT(items[0].artUrl, "cover");
  CHECK_TEXT(items[1].artUrl, "");
}

TEST(search_ranks_and_deduplicates_results) {
  const auto data = json(R"({
    "tracks": {"next": "more", "items": [
      {"uri": "spotify:track:4uLU6hMCjMI75M1A2tKUQC", "name": "So What", "artists": [{"name": "Miles Davis"}],
       "album": {"images": [{"url": "large"}, {"url": "small"}]}}]},
    "artists": {"next": null, "items": [
      {"uri": "spotify:artist:0kbYTNQb4Pb1rPbbaF0pT4", "name": "Miles Davis", "images": []}]},
    "playlists": {"next": null, "items": [
      null,
      {"uri": "spotify:playlist:37i9dQZF1DXbITWG1ZJKYt", "name": "Miles Davis Essentials",
       "owner": {"display_name": "Spotify"}}]}
  })");
  std::vector<SpotifyItem> items;
  CHECK(parseSearch(data.as<JsonVariantConst>(), "miles davis", items, 96));
  CHECK(items.size() == 3);
  CHECK_TEXT(items[0].type, "artist");
  CHECK_TEXT(items[1].type, "playlist");
  CHECK_TEXT(items[1].subtitle, "Spotify");
  CHECK_TEXT(items[2].artUrl, "small");
  // A second page skips results already shown and respects the limit.
  CHECK(!parseSearch(data.as<JsonVariantConst>(), "miles davis", items, 3));
  CHECK(items.size() == 3);
}

TEST(failures_name_the_cause) {
  CHECK(spotifyFailure(204, "") == SpotifyFailure::None);
  CHECK(spotifyFailure(-1, "") == SpotifyFailure::Offline);
  CHECK(spotifyFailure(503, "") == SpotifyFailure::Offline);
  CHECK(spotifyFailure(429, "") == SpotifyFailure::RateLimited);
  CHECK(spotifyFailure(429, R"({"error": {"reason": "QUOTA_EXCEEDED"}})") == SpotifyFailure::Quota);
  CHECK(spotifyFailure(401, "") == SpotifyFailure::SignIn);
  CHECK(spotifyFailure(403, R"({"error": {"status": 403, "reason": "PREMIUM_REQUIRED"}})") ==
        SpotifyFailure::PremiumRequired);
  CHECK(spotifyFailure(404, R"({"error": {"reason": "NO_ACTIVE_DEVICE"}})") == SpotifyFailure::NoDevice);
  CHECK(spotifyFailure(403, R"({"error": {"message": "Player command failed: Restriction violated", "reason": "UNKNOWN"}})") ==
        SpotifyFailure::Restricted);
  CHECK(spotifyFailure(403, R"({"error": {"message": "Insufficient client scope"}})") == SpotifyFailure::Forbidden);
  CHECK(spotifyFailure(400, "not json") == SpotifyFailure::Unknown);
}

TEST(failures_decide_what_the_page_shows) {
  const auto loading = SpotifyStatus::Loading;
  CHECK(spotifyStatus(SpotifyFailure::None, SpotifyStatus::Offline) == SpotifyStatus::Ready);
  CHECK(spotifyStatus(SpotifyFailure::Unlinked, loading) == SpotifyStatus::Unlinked);
  CHECK(spotifyStatus(SpotifyFailure::Offline, loading) == SpotifyStatus::Offline);
  CHECK(spotifyStatus(SpotifyFailure::RateLimited, loading) == SpotifyStatus::RateLimited);
  CHECK(spotifyStatus(SpotifyFailure::Quota, loading) == SpotifyStatus::QuotaExceeded);
  CHECK(spotifyStatus(SpotifyFailure::SignIn, loading) == SpotifyStatus::SignIn);
  CHECK(spotifyStatus(SpotifyFailure::NotReady, SpotifyStatus::Ready) == loading);
  // Every reason for a 403 reads as denied access.
  for (const auto denied : {SpotifyFailure::Forbidden, SpotifyFailure::PremiumRequired, SpotifyFailure::Restricted}) {
    CHECK(spotifyStatus(denied, loading) == SpotifyStatus::Forbidden);
  }
  CHECK(spotifyStatus(SpotifyFailure::NoDevice, SpotifyStatus::Ready) == SpotifyStatus::Ready);
  CHECK(spotifyStatus(SpotifyFailure::Unknown, loading) == loading);
}

TEST(waits_follow_retry_after) {
  CHECK(spotifyWait(SpotifyFailure::RateLimited, 7) == 7000);
  CHECK(spotifyWait(SpotifyFailure::RateLimited, 0) == 30000);
  CHECK(spotifyWait(SpotifyFailure::RateLimited, 200000) == 86400000);
  CHECK(spotifyWait(SpotifyFailure::Quota, 0) == 300000);
  CHECK(spotifyWait(SpotifyFailure::Quota, 60) == 60000);
  // A server error only waits when Spotify says so, and an hour at most.
  CHECK(spotifyWait(SpotifyFailure::Offline, 0) == 0);
  CHECK(spotifyWait(SpotifyFailure::Offline, 10) == 10000);
  CHECK(spotifyWait(SpotifyFailure::Offline, 90000) == 3600000);
  CHECK(spotifyWait(SpotifyFailure::Forbidden, 10) == 0);
  CHECK(spotifyWait(SpotifyFailure::None, 10) == 0);
}
