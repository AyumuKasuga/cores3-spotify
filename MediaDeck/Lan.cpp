#include "Lan.h"

#include <HTTPClient.h>
#include <NetworkClient.h>
#include <NetworkClientSecure.h>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <mbedtls/platform.h>
#include <new>
#include <time.h>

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

// Each TLS session needs two 16 KB record buffers, plus certificates during the handshake. Small
// blocks stay in the faster internal RAM.
void* tlsAlloc(size_t count, size_t size) {
  constexpr size_t LargeBlock = 1024;
  constexpr uint32_t Internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  constexpr uint32_t External = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
  const bool large = size && count >= (LargeBlock + size - 1) / size;
  return heap_caps_calloc_prefer(count, size, 2, large ? External : Internal, large ? Internal : External);
}

}

bool tlsReady() {
#ifdef CONFIG_MBEDTLS_HAVE_TIME_DATE
  return time(nullptr) >= 1700000000;
#else
  return true;
#endif
}

void startTlsMemory() { mbedtls_platform_set_calloc_free(tlsAlloc, heap_caps_free); }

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

bool httpRead(const String& url, const String& body, const String& action, Stream& sink,
              size_t maximum, int timeout, int* status) {
  if (!url.startsWith("http://")) return false;
  NetworkClient tcp;
  HTTPClient http;
  http.setConnectTimeout(timeout);
  http.setTimeout(timeout);
  http.setReuse(false);
  if (!http.begin(tcp, url)) return false;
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
class TlsClient : public NetworkClientSecure {
 public:
  // stop() clears the TLS context, including this, so call it for every new connection.
  void trustBundle() { setCACertBundle(rootca_crt_bundle_start, rootca_crt_bundle_end - rootca_crt_bundle_start); }
  // Also asks the server for its RSA certificate, which is checked just as strictly. The CoreS3 verifies
  // RSA in hardware, while the elliptic-curve chain of Spotify's image servers takes it 2 seconds.
  void askForRsa() {
    sslclient->bundle_attach_cb = [](void* config) {
      static constexpr int suites[] = {MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
                                       MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384, 0};
      mbedtls_ssl_conf_ciphersuites(static_cast<mbedtls_ssl_config*>(config), suites);
      return esp_crt_bundle_attach(config);
    };
  }
};

// A TLS connection that stays open between requests. Each one belongs to a single task.
struct KeptLink {
  TlsClient tls;
  HTTPClient http;
  String origin;
  uint32_t used = 0;
  KeptLink(int connectTimeout, int timeout) {
    tls.setHandshakeTimeout(3);
    http.setReuse(true);
    http.setConnectTimeout(connectTimeout);
    http.setTimeout(timeout);
  }
  void close() {
    http.end();
    tls.stop();
    origin = "";
  }
};
KeptLink* spotifyLink = nullptr;  // Only the Spotify task calls httpsText.
KeptLink* artLink = nullptr;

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
  if (!spotifyLink) spotifyLink = new (std::nothrow) KeptLink(1600, 3000);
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
    if (!reused) link.tls.trustBundle();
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

bool artRead(const String& url, Stream& sink, size_t maximum) {
  constexpr int Timeout = 2200;
  if (!url.startsWith("https://")) return httpRead(url, "", "", sink, maximum, Timeout);
  if (!artLink) artLink = new (std::nothrow) KeptLink(Timeout, Timeout);
  if (!artLink) return false;
  auto& link = *artLink;
  const String origin = httpOrigin(url);
  if (origin != link.origin) {
    link.close();
    link.origin = origin;
  }
  bool rsa = true;
  // At most a dropped keep-alive connection, a server without an RSA certificate, and the real try.
  for (int attempt = 0; attempt < 3; ++attempt) {
    const bool reused = link.tls.connected();
    if (!reused) {
      link.tls.trustBundle();
      if (rsa) link.tls.askForRsa();
    }
    if (!link.http.begin(link.tls, url)) break;
    const int code = link.http.GET();
    if (code < 0) {
      link.close();
      link.origin = origin;
      if (reused) continue;
      if (!rsa || code != HTTPC_ERROR_CONNECTION_REFUSED) return false;
      rsa = false;
      continue;
    }
    const bool complete = code == HTTP_CODE_OK && link.http.getSize() <= int(maximum) &&
                          link.http.writeToStream(&sink) >= 0;
    if (!complete) break;
    link.http.end();
    return true;
  }
  // Unread bytes would corrupt the next image on this connection.
  link.close();
  return false;
}

void artRelease() {
  if (artLink && !artLink->origin.isEmpty()) artLink->close();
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
