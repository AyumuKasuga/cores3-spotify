#include "Markup.h"

#include <cstdio>
#include <cstdlib>

namespace {
bool xmlName(char value) {
  return isalnum(static_cast<unsigned char>(value)) || value == ':' || value == '-' ||
         value == '_' || value == '.';
}

void appendCodepoint(String& output, uint32_t code) {
  if (code > 0x10ffff || !code || (code >= 0xd800 && code <= 0xdfff)) return;
  if (code < 0x80) output += char(code);
  else if (code < 0x800) {
    output += char(0xc0 | (code >> 6));
    output += char(0x80 | (code & 63));
  } else {
    if (code > 0xffff) {
      output += char(0xf0 | (code >> 18));
      output += char(0x80 | ((code >> 12) & 63));
    } else output += char(0xe0 | (code >> 12));
    output += char(0x80 | ((code >> 6) & 63));
    output += char(0x80 | (code & 63));
  }
}
}  // namespace

String xmlValue(const String& xml, const char* field, int from, int* end) {
  while ((from = xml.indexOf('<', from)) >= 0) {
    int start = ++from;
    int local = start;
    while (xmlName(xml[from])) {
      if (xml[from] == ':') local = from + 1;
      ++from;
    }
    const int openEnd = xml.indexOf('>', from);
    if (openEnd < 0) break;
    if (from != start && xml.substring(local, from) == field) {
      if (xml[openEnd - 1] == '/') {
        if (end) *end = openEnd + 1;
        return "";
      }
      const String closing = "</" + xml.substring(start, from) + ">";
      const int close = xml.indexOf(closing, openEnd + 1);
      if (close < 0) break;
      if (end) *end = close + closing.length();
      return xml.substring(openEnd + 1, close);
    }
    from = openEnd + 1;
  }
  if (end) *end = -1;
  return "";
}

String xmlDecode(String text) {
  if (text.startsWith("<![CDATA[") && text.endsWith("]]>")) {
    return text.substring(9, text.length() - 3);
  }
  String output;
  if (!output.reserve(text.length())) return "";
  for (size_t i = 0; i < text.length(); ++i) {
    if (text[i] != '&') { output += text[i]; continue; }
    const int end = text.indexOf(';', i + 1);
    if (end < 0 || end - int(i) > 12) { output += '&'; continue; }
    const String entity = text.substring(i + 1, end);
    if (entity == "amp") output += '&';
    else if (entity == "lt") output += '<';
    else if (entity == "gt") output += '>';
    else if (entity == "quot") output += '"';
    else if (entity == "apos") output += '\'';
    else if (entity.startsWith("#")) {
      const bool hex = entity[1] == 'x' || entity[1] == 'X';
      const char* digits = entity.c_str() + (hex ? 2 : 1);
      char* remainder = nullptr;
      const uint32_t code = strtoul(digits, &remainder, hex ? 16 : 10);
      if (digits != remainder && !*remainder) appendCodepoint(output, code);
    } else { output += '&'; continue; }
    i = end;
  }
  return output;
}

String httpOrigin(const String& url) {
  const int scheme = url.indexOf("://");
  if (scheme < 0) return "";
  const int slash = url.indexOf('/', scheme + 3);
  return slash < 0 ? url : url.substring(0, slash);
}

String resolveUrl(const String& base, const String& path) {
  if (path.isEmpty() || path.startsWith("http://") || path.startsWith("https://")) return path;
  const String origin = httpOrigin(base);
  if (path.startsWith("//")) return base.substring(0, base.indexOf(':') + 1) + path;
  if (path[0] == '/') return origin + path;
  int slash = base.lastIndexOf('/');
  return slash < int(origin.length()) ? origin + "/" + path : base.substring(0, slash + 1) + path;
}

int timeSeconds(const String& value) {
  unsigned hours, minutes, seconds;
  int used = 0;
  if (sscanf(value.c_str(), "%u:%u:%u%n", &hours, &minutes, &seconds, &used) != 3 ||
      (value[used] && value[used] != '.') || hours > 999 || minutes >= 60 || seconds >= 60) return -1;
  return hours * 3600 + minutes * 60 + seconds;
}

const char* upnpState(const String& state) {
  if (state == "PLAYING") return "playing";
  if (state == "PAUSED_PLAYBACK") return "paused";
  if (state == "TRANSITIONING") return "buffering";
  return "idle";
}

String upnpSource(String uri) {
  uri.toLowerCase();
  if (uri.startsWith("spotify")) return "Spotify Connect";
  if (uri.startsWith("airplay")) return "AirPlay";
  if (uri.startsWith("bluetooth")) return "Bluetooth";
  if (uri.startsWith("chromecast")) return "Google Cast";
  return "UPnP / DLNA";
}

bool hasAction(const String& list, const char* action) {
  int from = 0;
  while (from < int(list.length())) {
    int end = list.indexOf(',', from);
    if (end < 0) end = list.length();
    String value = list.substring(from, end);
    value.trim();
    if (value.equalsIgnoreCase(action)) return true;
    from = end + 1;
  }
  return false;
}
