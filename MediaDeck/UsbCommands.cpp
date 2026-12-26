// The commands a computer can send over USB, one per line.
#include "Deck.h"
#include "Spotify.h"
#include "Updater.h"
#include "Voice.h"
#include "WifiLink.h"

extern void sendDisplayStatus();
extern void sendDisplayState();
#ifdef MEDIADECK_DIAGNOSTICS
extern void sendDisplayFrame();
extern void simulateDisplayTap(int x, int y);
extern void simulateDisplayTouch(bool down, int x, int y);
extern void simulateDisplayDemo(int count);
extern void simulateDisplayChime(int chime);
#endif

namespace {
String serialLine;
bool overflowed = false;
}  // namespace

void pollSerial() {
  for (int count = 0; count < 256 && Serial.available(); ++count) {
    const char c = Serial.read();
    if (c == '\r') continue;
    if (c != '\n') {
      if (serialLine.length() < 1300) serialLine += c;
      else overflowed = true;
      continue;
    }
    if (!overflowed) {
      if (serialLine == "HELLO") Serial.println("OK MEDIADECK");
      else if (serialLine == "STATUS") sendDisplayStatus();
      else if (serialLine == "STATE") sendDisplayState();
#ifdef MEDIADECK_DIAGNOSTICS
      else if (serialLine == "FRAME") sendDisplayFrame();
      else if (serialLine.startsWith("TAP ")) {
        int x, y;
        if (sscanf(serialLine.c_str(), "TAP %d %d", &x, &y) == 2) simulateDisplayTap(x, y);
      } else if (serialLine == "TOUCH UP") {
        simulateDisplayTouch(false, 0, 0);
      } else if (serialLine.startsWith("TOUCH ")) {
        int x, y;
        if (sscanf(serialLine.c_str(), "TOUCH %d %d", &x, &y) == 2) simulateDisplayTouch(true, x, y);
      } else if (serialLine.startsWith("UPDATEFROM ")) {
        updateOfferLocal(serialLine.substring(11));
        Serial.println("OK UPDATEFROM");
      } else if (serialLine.startsWith("DEMO ")) {
        simulateDisplayDemo(serialLine.substring(5).toInt());
      } else if (serialLine.startsWith("CHIME ")) {
        simulateDisplayChime(serialLine.substring(6).toInt());
      }
#endif
      else if (serialLine.startsWith("VOICE ")) {
        const bool ok = saveVoiceKey(serialLine.substring(6));
        Serial.println(ok ? "OK VOICE" : "ERR VOICE");
      } else if (serialLine.startsWith("SPOTIFY ")) {
        const bool ok =
            serialLine == "SPOTIFY FORGET" ? forgetSpotifyLogin() : saveSpotifyLogin(serialLine.substring(8));
        serialLine = "";
        Serial.println(ok ? "OK SPOTIFY" : "ERR SPOTIFY");
        if (ok) {
          Serial.flush();
          delay(200);
          ESP.restart();
        }
      } else if (serialLine.startsWith("CONFIG ")) {
        if (configureWifi(serialLine.substring(7))) {
          Serial.println("OK CONFIG");
          Serial.flush();
          delay(200);
          ESP.restart();
        } else Serial.println("ERR CONFIG");
      }
    }
    serialLine = "";
    overflowed = false;
  }
}
