#pragma once

// GitHub release parsing and version comparison for updates over Wi-Fi. Pure logic, covered by
// the host tests.
#include <Arduino.h>
#include <ArduinoJson.h>

constexpr char ReleaseBinary[] = "media-deck.bin";
constexpr char ReleaseSignature[] = "media-deck.bin.sig";
constexpr size_t MaxFirmwareSize = 0x300000;  // One OTA app partition.

struct ReleaseInfo {
  String tag, binaryUrl, signatureUrl;
  size_t binarySize = 0;
};

// Reads /repos/{owner}/{repo}/releases/latest. Returns false unless it names a published release
// with both firmware assets and a firmware size that fits the app partition.
bool parseRelease(JsonVariantConst data, ReleaseInfo& out);
// Whether `candidate` (a tag such as "v1.2.0") is newer than `current`. A build whose version
// isn't numeric, such as "dev" or a commit hash, treats every release as newer.
bool versionNewer(const String& candidate, const String& current);
