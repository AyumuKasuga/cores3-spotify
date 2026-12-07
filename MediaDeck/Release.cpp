#include "Release.h"

#include <cctype>
#include <vector>

namespace {
// Splits "v1.2.3" or "1.2.3-beta" into numbers. Returns false for anything else.
bool versionParts(String value, std::vector<long>& parts) {
  parts.clear();
  if (value.startsWith("v") || value.startsWith("V")) value = value.substring(1);
  const int suffix = value.indexOf('-');
  if (suffix >= 0) value = value.substring(0, suffix);
  if (value.isEmpty()) return false;
  long number = -1;
  for (const char c : value) {
    if (isdigit(uint8_t(c))) {
      number = (number < 0 ? 0 : number) * 10 + (c - '0');
      if (number > 1000000) return false;
    } else if (c == '.' && number >= 0) {
      parts.push_back(number);
      number = -1;
    } else {
      return false;
    }
  }
  if (number < 0) return false;
  parts.push_back(number);
  return true;
}
}  // namespace

bool parseRelease(JsonVariantConst data, ReleaseInfo& out) {
  out = {};
  if ((data["draft"] | false) || (data["prerelease"] | false)) return false;
  out.tag = data["tag_name"] | "";
  for (JsonVariantConst asset : data["assets"].as<JsonArrayConst>()) {
    const String name = asset["name"] | "";
    const String url = asset["browser_download_url"] | "";
    if (!url.startsWith("https://")) continue;
    if (name == ReleaseBinary) {
      out.binaryUrl = url;
      out.binarySize = asset["size"] | 0;
    } else if (name == ReleaseSignature) {
      out.signatureUrl = url;
    }
  }
  return !out.tag.isEmpty() && !out.binaryUrl.isEmpty() && !out.signatureUrl.isEmpty() &&
         out.binarySize > 0 && out.binarySize <= MaxFirmwareSize;
}

bool versionNewer(const String& candidate, const String& current) {
  std::vector<long> next, now;
  if (!versionParts(candidate, next)) return false;
  if (!versionParts(current, now)) return true;
  for (size_t i = 0; i < next.size() || i < now.size(); ++i) {
    const long a = i < next.size() ? next[i] : 0;
    const long b = i < now.size() ? now[i] : 0;
    if (a != b) return a > b;
  }
  return false;
}
