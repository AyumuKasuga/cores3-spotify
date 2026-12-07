#pragma once

// The saved Wi-Fi networks, most recently joined first. Pure logic, so the host tests cover it.
#include <Arduino.h>
#include <vector>

struct WifiNetwork {
  String ssid, password;
};

struct WifiSighting {
  String ssid;
  int rssi = 0;
  bool secure = true;
};

constexpr size_t MaxWifiNetworks = 5;

// An SSID of 1-32 bytes and an open, WPA passphrase (8-63), or 64-digit hex key.
bool validWifi(const String& ssid, const String& password);
// Reads the stored list. Also accepts the single {"ssid", "password"} object older builds saved.
std::vector<WifiNetwork> parseWifiNetworks(const String& json);
String serializeWifiNetworks(const std::vector<WifiNetwork>& networks);
// Puts the network first, replacing an entry with the same SSID and dropping the oldest past the limit.
bool rememberWifi(std::vector<WifiNetwork>& networks, const String& ssid, const String& password);
bool forgetWifi(std::vector<WifiNetwork>& networks, const String& ssid);
// Saved networks in the order to try: those seen in the scan by signal strength, then the rest
// in saved order, which also covers hidden networks.
std::vector<size_t> wifiCandidates(const std::vector<WifiNetwork>& networks, const std::vector<WifiSighting>& seen);
