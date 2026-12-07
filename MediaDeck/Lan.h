#pragma once

#include <Arduino.h>
#include <IPAddress.h>
#include <Stream.h>
#include "Deck.h"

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

String xmlValue(const String& xml, const char* field, int from = 0, int* end = nullptr);
String xmlDecode(String text);
String httpOrigin(const String& url);
String resolveUrl(const String& base, const String& path);
int timeSeconds(const String& value);
bool localUrl(const String& url, const IPAddress& address);
bool httpRead(const String& url, const String& body, const String& action, Stream& sink,
              size_t maximum, int timeout, int* status = nullptr);
bool httpText(const String& url, const String& body, const String& action, String& text,
              size_t maximum = 24576, int timeout = 650);

int httpsText(const String& url, const char* method, const String& body, const String& contentType,
              const String& bearer, String& text, int& retryAfter);
void httpsRelease(uint32_t idle);
int httpsTranscribe(uint8_t* body, size_t size, const String& contentType, const String& key, String& response,
                    int& retryAfter);
