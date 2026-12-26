#include "WifiList.h"

#include <ArduinoJson.h>
#include <algorithm>
#include <cctype>

bool validWifi(const String& ssid, const String& password) {
  if (ssid.isEmpty() || ssid.length() > 32) return false;
  if (password.isEmpty()) return true;
  if (password.length() == 64) {
    return std::all_of(password.begin(), password.end(), [](char c) { return isxdigit(uint8_t(c)); });
  }
  return password.length() >= 8 && password.length() <= 63;
}

std::vector<WifiNetwork> parseWifiNetworks(const String& json) {
  std::vector<WifiNetwork> networks;
  JsonDocument data;
  if (json.isEmpty() || deserializeJson(data, json)) return networks;
  const auto add = [&](JsonVariantConst entry) {
    const String ssid = entry["ssid"] | "";
    const String password = entry["password"] | "";
    if (networks.size() < MaxWifiNetworks && validWifi(ssid, password) &&
        std::none_of(networks.begin(), networks.end(), [&](const auto& known) { return known.ssid == ssid; })) {
      networks.push_back({ssid, password});
    }
  };
  if (data.is<JsonArrayConst>()) {
    for (JsonVariantConst entry : data.as<JsonArrayConst>()) add(entry);
  } else {
    add(data.as<JsonVariantConst>());
  }
  return networks;
}

String serializeWifiNetworks(const std::vector<WifiNetwork>& networks) {
  JsonDocument data;
  auto list = data.to<JsonArray>();
  for (const auto& network : networks) {
    auto entry = list.add<JsonObject>();
    entry["ssid"] = network.ssid;
    entry["password"] = network.password;
  }
  String json;
  serializeJson(data, json);
  return json;
}

bool rememberWifi(std::vector<WifiNetwork>& networks, const String& ssid, const String& password) {
  if (!validWifi(ssid, password)) return false;
  forgetWifi(networks, ssid);
  networks.insert(networks.begin(), {ssid, password});
  if (networks.size() > MaxWifiNetworks) networks.resize(MaxWifiNetworks);
  return true;
}

bool forgetWifi(std::vector<WifiNetwork>& networks, const String& ssid) {
  const auto end =
      std::remove_if(networks.begin(), networks.end(), [&](const auto& known) { return known.ssid == ssid; });
  const bool removed = end != networks.end();
  networks.erase(end, networks.end());
  return removed;
}

std::vector<size_t> wifiCandidates(const std::vector<WifiNetwork>& networks, const std::vector<WifiSighting>& seen) {
  std::vector<std::pair<int, size_t>> visible;
  std::vector<size_t> order;
  for (size_t i = 0; i < networks.size(); ++i) {
    int best = 0;
    bool found = false;
    for (const auto& sighting : seen) {
      if (sighting.ssid != networks[i].ssid) continue;
      best = found ? std::max(best, sighting.rssi) : sighting.rssi;
      found = true;
    }
    if (found) visible.emplace_back(best, i);
  }
  std::stable_sort(visible.begin(), visible.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  for (const auto& entry : visible) order.push_back(entry.second);
  for (size_t i = 0; i < networks.size(); ++i) {
    if (std::find(order.begin(), order.end(), i) == order.end()) order.push_back(i);
  }
  return order;
}
