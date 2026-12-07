#pragma once

#include <ArduinoJson.h>
#include <NetworkClientSecure.h>
#include "Lan.h"

class CastLan {
 public:
  void discover(const Service& service);
  bool poll(bool allowConnection);
  void close();
  bool command(Control action, int value);
  bool known() const { return bool(address); }
  bool connected() { return socket && socket->connected(); }
  Media media;
  uint32_t positionAt = 0;
 private:
  IPAddress address;
  uint16_t port = 8009;
  String name, app, transport;
  std::unique_ptr<NetworkClientSecure> socket;
  std::vector<uint8_t> incoming;
  uint32_t retry = 0, lastHeartbeat = 0, lastPing = 0, lastRefresh = 0;
  unsigned sequence = 0, awaiting = 0, completed = 0;
  int mediaSession = -1;
  bool accepted = false;
  void process(const char* body, size_t length, const String& channel, const String& from);
  bool send(const String& receiver, const char* channel, const String& body);
  unsigned request(const String& receiver, const char* channel, JsonDocument& data);
  void receive();
};
