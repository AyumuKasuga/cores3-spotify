#include "check.h"
#include "WifiList.h"

TEST(wifi_credentials_are_validated) {
  CHECK(validWifi("Home", ""));
  CHECK(validWifi("Home", "12345678"));
  CHECK(!validWifi("Home", "1234567"));
  CHECK(validWifi("Home", String("0123456789abcdef0123456789abcdef0123456789abcdef0123456789ABCDEF")));
  CHECK(!validWifi("Home", String("0123456789abcdef0123456789abcdef0123456789abcdef0123456789ABCDEG")));
  CHECK(!validWifi("", "12345678"));
  CHECK(!validWifi("123456789012345678901234567890123", "12345678"));
}

TEST(wifi_list_reads_the_old_single_network_format) {
  const auto networks = parseWifiNetworks(R"({"ssid":"Home","password":"secret123"})");
  CHECK(networks.size() == 1);
  CHECK_TEXT(networks[0].ssid, "Home");
  CHECK_TEXT(networks[0].password, "secret123");
  CHECK(parseWifiNetworks("").empty());
  CHECK(parseWifiNetworks("garbage").empty());
}

TEST(wifi_list_round_trips_and_skips_bad_entries) {
  const auto networks = parseWifiNetworks(
      R"([{"ssid":"Home","password":"secret123"},{"ssid":"Bad","password":"short"},{"ssid":"Cafe","password":""},{"ssid":"Home","password":"other123"}])");
  CHECK(networks.size() == 2);
  CHECK_TEXT(networks[1].ssid, "Cafe");
  const auto again = parseWifiNetworks(serializeWifiNetworks(networks));
  CHECK(again.size() == 2);
  CHECK_TEXT(again[0].password, "secret123");
}

TEST(remembering_moves_a_network_first_and_caps_the_list) {
  std::vector<WifiNetwork> networks;
  for (const char* name : {"A", "B", "C", "D", "E"}) CHECK(rememberWifi(networks, name, "password"));
  CHECK_TEXT(networks[0].ssid, "E");
  CHECK(rememberWifi(networks, "C", "newpassword"));
  CHECK(networks.size() == 5);
  CHECK_TEXT(networks[0].ssid, "C");
  CHECK_TEXT(networks[0].password, "newpassword");
  CHECK(rememberWifi(networks, "F", ""));
  CHECK(networks.size() == MaxWifiNetworks);
  CHECK_TEXT(networks[4].ssid, "B");
  CHECK(!rememberWifi(networks, "G", "short"));
  CHECK(forgetWifi(networks, "C"));
  CHECK(!forgetWifi(networks, "C"));
  CHECK(networks.size() == 4);
}

TEST(candidates_prefer_the_strongest_visible_network) {
  const std::vector<WifiNetwork> networks = {{"Home", ""}, {"Office", ""}, {"Hidden", ""}, {"Cafe", ""}};
  const auto order = wifiCandidates(networks, {{"Cafe", -80}, {"Office", -50}, {"Neighbor", -30}, {"Cafe", -60}});
  CHECK(order.size() == 4);
  CHECK(order[0] == 1);  // Office at -50
  CHECK(order[1] == 3);  // Cafe, strongest sighting -60
  CHECK(order[2] == 0);  // not seen, saved order
  CHECK(order[3] == 2);
}
