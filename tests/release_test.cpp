#include "check.h"
#include "Release.h"

namespace {
JsonDocument json(const char* text) {
  JsonDocument document;
  CHECK(!deserializeJson(document, text));
  return document;
}
}  // namespace

TEST(versions_compare_numerically) {
  CHECK(versionNewer("v1.2.0", "v1.1.9"));
  CHECK(versionNewer("v1.10.0", "v1.9.0"));
  CHECK(versionNewer("1.0.1", "v1.0"));
  CHECK(!versionNewer("v1.0", "v1.0.0"));
  CHECK(!versionNewer("v1.0.0", "v1.0.1"));
  CHECK(versionNewer("v2.0.0-rc1", "v1.9.9"));
  CHECK(!versionNewer("nightly", "v1.0.0"));
  // Local builds report "dev" or a commit, and treat any release as newer.
  CHECK(versionNewer("v1.0.0", "dev"));
  CHECK(versionNewer("v1.0.0", "5c40fe9-dirty"));
  CHECK(!versionNewer("v1..0", "dev"));
}

TEST(release_needs_both_assets_within_the_partition) {
  const auto data = json(R"({"tag_name": "v1.2.0", "draft": false, "prerelease": false, "assets": [
    {"name": "media-deck.bin", "size": 1650000, "browser_download_url": "https://github.com/o/r/releases/download/v1.2.0/media-deck.bin"},
    {"name": "media-deck.bin.sig", "size": 71, "browser_download_url": "https://github.com/o/r/releases/download/v1.2.0/media-deck.bin.sig"},
    {"name": "media-deck-full.bin", "size": 1800000, "browser_download_url": "https://github.com/o/r/releases/download/v1.2.0/media-deck-full.bin"}
  ]})");
  ReleaseInfo release;
  CHECK(parseRelease(data.as<JsonVariantConst>(), release));
  CHECK_TEXT(release.tag, "v1.2.0");
  CHECK(release.binarySize == 1650000);
  CHECK(release.signatureUrl.endsWith(".sig"));

  CHECK(!parseRelease(json(R"({"tag_name": "v1", "assets": [
    {"name": "media-deck.bin", "size": 10, "browser_download_url": "https://x/media-deck.bin"}]})").as<JsonVariantConst>(), release));
  CHECK(!parseRelease(json(R"({"tag_name": "v1", "prerelease": true, "assets": [
    {"name": "media-deck.bin", "size": 10, "browser_download_url": "https://x/a"},
    {"name": "media-deck.bin.sig", "size": 10, "browser_download_url": "https://x/b"}]})").as<JsonVariantConst>(), release));
  CHECK(!parseRelease(json(R"({"tag_name": "v1", "assets": [
    {"name": "media-deck.bin", "size": 4000000, "browser_download_url": "https://x/a"},
    {"name": "media-deck.bin.sig", "size": 10, "browser_download_url": "https://x/b"}]})").as<JsonVariantConst>(), release));
  CHECK(!parseRelease(json(R"({"tag_name": "v1", "assets": [
    {"name": "media-deck.bin", "size": 10, "browser_download_url": "http://x/a"},
    {"name": "media-deck.bin.sig", "size": 10, "browser_download_url": "https://x/b"}]})").as<JsonVariantConst>(), release));
}
