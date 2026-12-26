#pragma once

#include <Arduino.h>
#include <IPAddress.h>
#include <Stream.h>
#include "Deck.h"
#include "Markup.h"

// A sleeping receiver can take several seconds to resume after a single Play.
constexpr uint32_t PlayConfirmationMs = 4000;

enum class Protocol { Upnp, Cast };

struct Service {
  Protocol protocol;
  IPAddress address;
  uint16_t port = 0;
  String name, location;
};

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
bool localUrl(const String& url, const IPAddress& address);
bool httpRead(const String& url, const String& body, const String& action, Stream& sink,
              size_t maximum, int timeout, int* status = nullptr);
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
