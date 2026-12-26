#pragma once

#include <Arduino.h>
#include <IPAddress.h>
#include <Stream.h>
#include "Deck.h"
#include "Markup.h"

class NetworkClientSecure;

// A sleeping receiver can take several seconds to resume after a single Play.
constexpr uint32_t PlayConfirmationMs = 4000;

enum class Protocol { Upnp, Cast };

struct Service {
  Protocol protocol;
  IPAddress address;
  uint16_t port = 0;
  String name, location;
};

// Receives a download. Subclasses decide where the bytes go.
class Sink : public Stream {
 public:
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t* bytes, size_t size) override = 0;
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}
};

// A big-endian number, as image files and Cast packets store them.
inline uint32_t bigEndian(const uint8_t* bytes) {
  return uint32_t(bytes[0]) << 24 | uint32_t(bytes[1]) << 16 | uint32_t(bytes[2]) << 8 | bytes[3];
}

struct Media {
  Player player;
  uint32_t updated = 0;
  bool available() const { return updated && millis() - updated < 11000; }
};

// Moves large TLS buffers to PSRAM, because the bundled library only uses internal RAM. Call it
// before Wi-Fi or any TLS connection starts.
void startTlsMemory();
// False while certificates can't be checked because the clock isn't set. The bundled library doesn't
// check their dates, so HTTPS works before network time arrives, or without it.
bool tlsReady();
// Checks servers against the built-in certificate bundle. Closing a connection clears this, so call it
// for every new one.
void trustBundle(NetworkClientSecure& tls);
bool localUrl(const String& url, const IPAddress& address);
bool httpRead(const String& url, const String& body, const String& action, Stream& sink,
              size_t maximum, int timeout);
bool httpText(const String& url, const String& body, const String& action, String& text,
              size_t maximum = 24576, int timeout = 650);

int httpsText(const String& url, const char* method, const String& body, const String& contentType,
              const String& bearer, String& text, int& retryAfter);
void httpsRelease(uint32_t idle);
// Downloads an image over HTTP or HTTPS. Only the artwork task may call these two.
bool artRead(const String& url, Stream& sink, size_t maximum);
// Closes the artwork connection, which stays open after a download for the next image.
void artRelease();
int httpsTranscribe(uint8_t* body, size_t size, const String& contentType, const String& key, String& response,
                    int& retryAfter);
