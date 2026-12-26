#include "Markup.h"

#include <cstdio>
#include <cstdlib>

namespace {
bool xmlName(char value) {
  return isalnum(static_cast<unsigned char>(value)) || value == ':' || value == '-' || value == '_' || value == '.';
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
  if (text.startsWith("<![CDATA[") && text.endsWith("]]>")) { return text.substring(9, text.length() - 3); }
  String output;
  if (!output.reserve(text.length())) return "";
  for (size_t i = 0; i < text.length(); ++i) {
    if (text[i] != '&') {
      output += text[i];
      continue;
    }
    const int end = text.indexOf(';', i + 1);
    if (end < 0 || end - int(i) > 12) {
      output += '&';
      continue;
    }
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
    } else {
      output += '&';
      continue;
    }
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

uint32_t nextCodepoint(const String& text, unsigned& at) {
  constexpr uint32_t Invalid = 0xFFFD;
  constexpr uint32_t smallest[] = {0, 0x80, 0x800, 0x10000};
  const uint8_t lead = text[at++];
  if (lead < 0x80) return lead;
  const int more = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : 1;
  if (lead < 0xC0 || lead > 0xF4 || at + more > text.length()) return Invalid;
  uint32_t code = lead & (0x3F >> more);
  for (int i = 0; i < more; ++i) {
    const uint8_t next = text[at + i];
    if ((next & 0xC0) != 0x80) return Invalid;
    code = code << 6 | (next & 0x3F);
  }
  if (code < smallest[more] || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) return Invalid;
  at += more;
  return code;
}

bool isAscii(const String& text) {
  for (const char value : text) {
    if (uint8_t(value) >= 0x80) return false;
  }
  return true;
}

String displayText(const String& text) {
  if (isAscii(text)) return text;
  String output;
  if (!output.reserve(text.length())) return "";
  uint32_t held = 0;  // The last character, kept until a voicing mark can't follow it.
  for (unsigned at = 0; at < text.length();) {
    uint32_t code = nextCodepoint(text, at);
    if (code > 0xFFFF || (code >= 0x200B && code <= 0x200F) || (code >= 0x202A && code <= 0x202E) ||
        (code >= 0x2060 && code <= 0x206F) || (code >= 0xFE00 && code <= 0xFE0F) || code == 0xFEFF)
      continue;
    if (code == 0xA0 || (code >= 0x2000 && code <= 0x200A) || code == 0x202F) code = ' ';
    if (code == 0x3099 || code == 0x309A) {
      const uint32_t base = held >= 0x30A0 ? held - 0x60 : held;
      const bool ha = base >= 0x306F && base <= 0x307B && base % 3 == 0;
      // Plain kana alternate with voiced ones, shifted by the small tsu.
      const bool voiced = ha || (base >= 0x304B && base <= 0x3061 && base % 2 == 1) || base == 0x3064 ||
                          base == 0x3066 || base == 0x3068;
      if (code == 0x3099 ? voiced : ha) held += code - 0x3098;
      else if (code == 0x3099 && base == 0x3046) held += 0x4E;
      continue;
    }
    if (code >= 0x300 && code <= 0x36F) {
      // Cyrillic letters that need their mark; other letters stay readable without it.
      if (code == 0x306 && (held == 0x418 || held == 0x438)) ++held;                                     // Й й
      else if (code == 0x306 && (held == 0x423 || held == 0x443)) held = held == 0x423 ? 0x40E : 0x45E;  // Ў ў
      else if (code == 0x308 && (held == 0x415 || held == 0x435)) held = held == 0x415 ? 0x401 : 0x451;  // Ё ё
      else if (code == 0x308 && (held == 0x406 || held == 0x456)) ++held;                                // Ї ї
      continue;
    }
    if (held) appendCodepoint(output, held);
    held = code;
  }
  if (held) appendCodepoint(output, held);
  output.trim();
  return output.isEmpty() ? String("□") : output;
}

unsigned lineBreak(const String& text, unsigned fit) {
  if (fit >= text.length()) return text.length();
  // Hangul uses spaces, so only kana, Han, and full-width characters break anywhere.
  const auto breaks = [](uint32_t code) {
    return (code >= 0x2E80 && code < 0xA000) || (code >= 0xF900 && code < 0xFB00) || code >= 0xFF00;
  };
  // Closing punctuation, small kana, and the long vowel mark stay with the character before them.
  const auto trailing = [](uint32_t code) {
    for (const uint32_t mark :
         {0x3001, 0x3002, 0x3005, 0x3009, 0x300B, 0x300D, 0x300F, 0x3011, 0x3015, 0x3017, 0x3041, 0x3043, 0x3045,
          0x3047, 0x3049, 0x3063, 0x3083, 0x3085, 0x3087, 0x30A1, 0x30A3, 0x30A5, 0x30A7, 0x30A9, 0x30C3, 0x30E3,
          0x30E5, 0x30E7, 0x30FB, 0x30FC, 0xFF01, 0xFF09, 0xFF0C, 0xFF0E, 0xFF1A, 0xFF1F, 0xFF5E}) {
      if (code == mark) return true;
    }
    return false;
  };
  unsigned best = 0;
  uint32_t previous = 0;
  for (unsigned at = 0; at <= fit;) {
    const unsigned start = at;
    const uint32_t code = nextCodepoint(text, at);
    if (start && (code == ' ' || ((breaks(code) || breaks(previous)) && !trailing(code)))) best = start;
    previous = code;
  }
  return best ? best : fit;
}

int timeSeconds(const String& value) {
  unsigned hours, minutes, seconds;
  int used = 0;
  if (sscanf(value.c_str(), "%u:%u:%u%n", &hours, &minutes, &seconds, &used) != 3 ||
      (value[used] && value[used] != '.') || hours > 999 || minutes >= 60 || seconds >= 60)
    return -1;
  return hours * 3600 + minutes * 60 + seconds;
}

PlayerState upnpState(const String& state) {
  if (state == "PLAYING") return PlayerState::Playing;
  if (state == "PAUSED_PLAYBACK") return PlayerState::Paused;
  if (state == "TRANSITIONING") return PlayerState::Buffering;
  return PlayerState::Idle;
}

PlayerState castState(const String& state) {
  if (state == "PLAYING") return PlayerState::Playing;
  if (state == "PAUSED") return PlayerState::Paused;
  if (state == "BUFFERING") return PlayerState::Buffering;
  return PlayerState::Idle;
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
