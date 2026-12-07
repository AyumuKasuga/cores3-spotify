#include "Lan.h"

#include <HTTPClient.h>
#include <NetworkClient.h>
#include <NetworkClientSecure.h>
#include <new>

extern const uint8_t rootca_crt_bundle_start[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t rootca_crt_bundle_end[] asm("_binary_x509_crt_bundle_end");

namespace {
class BoundedString : public Stream {
 public:
  BoundedString(String& result, size_t limit) : output(result), limit(limit) {}
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t* bytes, size_t size) override {
    if (size > limit - output.length()) return 0;
    return output.concat(reinterpret_cast<const char*>(bytes), size) ? size : 0;
  }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}
 private:
  String& output;
  size_t limit;
};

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
}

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

bool localUrl(const String& url, const IPAddress& address) {
  if (!url.startsWith("http://")) return false;
  const String origin = httpOrigin(url);
  const String peer = "http://" + address.toString();
  if (origin == peer) return true;
  if (!origin.startsWith(peer + ":")) return false;
  const String port = origin.substring(peer.length() + 1);
  if (port.isEmpty() || port.length() > 5) return false;
  for (char digit : port) if (digit < '0' || digit > '9') return false;
  return port.toInt() > 0 && port.toInt() <= 65535;
}

int timeSeconds(const String& value) {
  unsigned hours, minutes, seconds;
  int used = 0;
  if (sscanf(value.c_str(), "%u:%u:%u%n", &hours, &minutes, &seconds, &used) != 3 ||
      (value[used] && value[used] != '.') || hours > 999 || minutes >= 60 || seconds >= 60) return -1;
  return hours * 3600 + minutes * 60 + seconds;
}

bool httpRead(const String& url, const String& body, const String& action, Stream& sink,
              size_t maximum, int timeout, int* status) {
  if (!url.startsWith("http://") && !url.startsWith("https://")) return false;
  NetworkClient tcp;
  NetworkClientSecure tls;
  NetworkClient* client = &tcp;
  if (url.startsWith("https://")) {
    tls.setCACertBundle(rootca_crt_bundle_start, rootca_crt_bundle_end - rootca_crt_bundle_start);
    tls.setHandshakeTimeout(3);
    client = &tls;
  }
  HTTPClient http;
  http.setConnectTimeout(timeout);
  http.setTimeout(timeout);
  http.setReuse(false);
  if (!http.begin(*client, url)) return false;
  int code;
  if (action.isEmpty()) code = http.GET();
  else {
    http.addHeader("Content-Type", "text/xml; charset=\"utf-8\"");
    http.addHeader("SOAPACTION", "\"" + action + "\"");
    code = http.POST(body);
  }
  if (status) *status = code;
  if (code != HTTP_CODE_OK && code != HTTP_CODE_INTERNAL_SERVER_ERROR) return false;
  const int length = http.getSize();
  if (length > 0 && size_t(length) > maximum) return false;
  return http.writeToStream(&sink) >= 0 && code == HTTP_CODE_OK;
}

bool httpText(const String& url, const String& body, const String& action, String& text,
              size_t maximum, int timeout) {
  text = "";
  BoundedString sink(text, maximum);
  return httpRead(url, body, action, sink, maximum, timeout);
}

namespace {
// One keep-alive TLS connection for the Spotify task. Only that task calls httpsText.
struct SpotifyLink {
  NetworkClientSecure tls;
  HTTPClient http;
  String origin;
  uint32_t used = 0;
  SpotifyLink() {
    tls.setHandshakeTimeout(3);
    http.setReuse(true);
    http.setConnectTimeout(1600);
    http.setTimeout(3000);
  }
  void close() {
    http.end();
    tls.stop();
    origin = "";
  }
};
SpotifyLink* spotifyLink = nullptr;

class Discard : public Stream {
 public:
  size_t write(uint8_t) override { return 1; }
  size_t write(const uint8_t*, size_t size) override { return size; }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}
};
}

int httpsText(const String& url, const char* method, const String& body, const String& contentType,
              const String& bearer, String& text, int& retryAfter) {
  text = "";
  retryAfter = 0;
  // OAuth credentials must only be sent to these two verified HTTPS origins.
  if (!url.startsWith("https://api.spotify.com/") && !url.startsWith("https://accounts.spotify.com/")) return 0;
  if (!spotifyLink) spotifyLink = new (std::nothrow) SpotifyLink();
  if (!spotifyLink) return 0;
  auto& link = *spotifyLink;
  const String origin = httpOrigin(url);
  // HTTPClient reuses any open socket, so never carry one across hosts.
  if (origin != link.origin) {
    link.close();
    link.origin = origin;
  }
  const bool idempotent = strcmp(method, "POST") != 0;
  for (int attempt = 0; attempt < 2; ++attempt) {
    const bool reused = link.tls.connected();
    // stop() clears the TLS context, including the CA bundle hook, so attach it for every new connection.
    if (!reused) link.tls.setCACertBundle(rootca_crt_bundle_start, rootca_crt_bundle_end - rootca_crt_bundle_start);
    if (!link.http.begin(link.tls, url)) {
      link.close();
      return 0;
    }
    if (!bearer.isEmpty()) link.http.addHeader("Authorization", "Bearer " + bearer);
    if (!contentType.isEmpty()) link.http.addHeader("Content-Type", contentType);
    // HTTPClient only generates Content-Length when the request body is nonempty.
    if (body.isEmpty() && (!strcmp(method, "POST") || !strcmp(method, "PUT"))) {
      link.http.addHeader("Content-Length", "0");
    }
    const char* headers[] = {"Retry-After"};
    link.http.collectHeaders(headers, 1);
    const int code = link.http.sendRequest(method, body);
    link.used = millis();
    if (code < 0) {
      link.close();
      link.origin = origin;
      // A server may silently drop an idle keep-alive connection. Retry once on a fresh one,
      // unless the request may already have reached Spotify.
      if (reused && attempt == 0 && (idempotent || code != HTTPC_ERROR_READ_TIMEOUT)) continue;
      return code;  // Negative HTTPClient error, reported in STATE for diagnosis.
    }
    if (code == 429 || code == 503) retryAfter = link.http.header("Retry-After").toInt();
    const bool success = code >= 200 && code < 300;
    const size_t limit = success ? 64 * 1024 : 2048;
    const int size = link.http.getSize();
    bool complete;
    if (size > int(limit)) complete = false;
    else if (size == 0) complete = true;
    else if (success || code == 400 || code == 401 || code == 403 || code == 429) {
      BoundedString sink(text, limit);
      complete = link.http.writeToStream(&sink) >= 0;
    } else {
      Discard sink;
      complete = link.http.writeToStream(&sink) >= 0;
    }
    if (complete) link.http.end();
    else {
      // Unread bytes would corrupt the next response on this connection.
      link.close();
      link.origin = origin;
      text = "";
      if (success) return 0;
    }
    return code;
  }
  return 0;
}

void httpsRelease(uint32_t idle) {
  if (spotifyLink && !spotifyLink->origin.isEmpty() && millis() - spotifyLink->used >= idle) spotifyLink->close();
}

int httpsTranscribe(uint8_t* body, size_t size, const String& contentType, const String& key, String& response,
                    int& retryAfter) {
  retryAfter = 0;
  NetworkClientSecure tls;
  tls.setCACertBundle(rootca_crt_bundle_start, rootca_crt_bundle_end - rootca_crt_bundle_start);
  tls.setHandshakeTimeout(5);
  HTTPClient http;
  http.setConnectTimeout(3000);
  http.setTimeout(12000);
  if (!http.begin(tls, "https://api.groq.com/openai/v1/audio/transcriptions")) return 0;
  http.addHeader("Authorization", "Bearer " + key);
  http.addHeader("Content-Type", contentType);
  const char* headers[] = {"Retry-After"};
  http.collectHeaders(headers, 1);
  const int code = http.sendRequest("POST", body, size);
  if (code == 429) retryAfter = http.header("Retry-After").toInt();
  if (code != 200) return code;
  constexpr int MaxTranscript = 12288;
  if (http.getSize() > MaxTranscript) return 0;
  BoundedString sink(response, MaxTranscript);
  return http.writeToStream(&sink) >= 0 ? code : 0;
}
