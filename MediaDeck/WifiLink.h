#pragma once

// Keeps the CoreS3 on one of its saved Wi-Fi networks. These calls belong to the network task, which owns the Wi-Fi
// driver. The display uses wifiState(), wifiScan(), wifiJoin(), and wifiForget() from Deck.h instead.
#include "Deck.h"

// Loads the saved networks, before the network task starts. Returns false when memory runs out.
bool startWifi();
void beginWifi();
bool hasSavedWifi();
// Scans, joins, or forgets a network if the display asked for it.
void handleWifiRequest();
// Call once when the connection comes up, once when it goes away, and reconnectWifi() on every pass without one.
void wifiConnected();
void wifiLost();
void reconnectWifi();
// Saves a network sent over USB as {"ssid", "password"}. It is used after a restart, so this one
// may be called from the display loop.
bool configureWifi(const String& input);
