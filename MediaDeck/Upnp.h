#pragma once

#include "Lan.h"

class Upnp {
 public:
  void discover(const Service& service);
  void poll();
  bool command(Control action, int value);
  bool known() const { return !location.isEmpty() && !ignored; }
  Media media;
 private:
  IPAddress address;
  String location, transportUrl, transportType, renderUrl, renderType;
  // Actions, volume and mute change rarely, so they are refreshed every few seconds.
  String actionList, volumeValue, muteValue;
  bool actionsKnown = false;
  uint32_t extrasAt = 0;
  bool extended = false;
  bool described = false, ignored = false;
  uint32_t observed = 0, origin = 0, candidateAt = 0, lastMetadata = 0;
  int candidate = -1, confirmed = -1;
  uint32_t confirmedAt = 0;
  bool observedStart = false;
  unsigned idleSamples = 0, failures = 0;
  bool describe();
  bool soap(const String& url, const String& type, const char* action, String& reply,
            const String& fields = "", int timeout = 650);
  void clock(Player& player, int position, uint32_t now);
};
