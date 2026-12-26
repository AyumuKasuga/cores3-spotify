#pragma once

// Text helpers for UPnP XML and URLs. They depend only on Arduino's String, so the host tests
// in tests/ compile them on a computer.
#include <Arduino.h>

String xmlValue(const String& xml, const char* field, int from = 0, int* end = nullptr);
String xmlDecode(String text);
String httpOrigin(const String& url);
String resolveUrl(const String& base, const String& path);
// The code point at a byte position, which moves past it. Invalid bytes return U+FFFD one at a time.
uint32_t nextCodepoint(const String& text, unsigned& at);
bool isAscii(const String& text);
// Text the fonts can draw: joins kana and Cyrillic letters with separate marks, and drops emoji and
// other characters that need more than 16 bits along with invisible formatting characters. Text with
// nothing left becomes a box.
String displayText(const String& text);
// Where to end a line that has room for `fit` bytes: after a space, or next to any character of a
// script written without spaces.
unsigned lineBreak(const String& text, unsigned fit);
int timeSeconds(const String& value);

// UPnP transport state ("PLAYING", ...) as a player state ("playing", ...).
const char* upnpState(const String& state);
// A display name for the source behind a UPnP track URI.
String upnpSource(String uri);
// Whether a comma-separated UPnP action list contains an action, ignoring case.
bool hasAction(const String& list, const char* action);
