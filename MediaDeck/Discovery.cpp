#include "Discovery.h"
#include "Pulse.h"

#include <ESPmDNS.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <mdns.h>

namespace {
constexpr char Renderer[] = "urn:schemas-upnp-org:device:MediaRenderer:";

QueueHandle_t sightings = nullptr;
TaskHandle_t task = nullptr;

void found(Service service) {
  auto item = std::make_unique<Service>(std::move(service));
  Service* raw = item.get();
  if (xQueueSend(sightings, &raw, 0) == pdPASS) item.release();
}

String header(const String& packet, const char* field) {
  int start = 0;
  while ((start = packet.indexOf('\n', start)) >= 0) {
    ++start;
    int end = packet.indexOf('\n', start);
    if (end < 0) end = packet.length();
    const int colon = packet.indexOf(':', start);
    if (colon >= start && colon < end && packet.substring(start, colon).equalsIgnoreCase(field)) {
      String value = packet.substring(colon + 1, end);
      value.trim();
      return value;
    }
  }
  return "";
}

void search(WiFiUDP& udp, const String& service) {
  if (!udp.beginPacket(IPAddress(239, 255, 255, 250), 1900)) return;
  udp.print("M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\nST: ");
  udp.print(service + "1\r\n\r\n");
  udp.endPacket();
}

void upnpFound(WiFiUDP& udp) {
  char bytes[1600];
  const int count = udp.read(bytes, sizeof(bytes) - 1);
  if (count <= 0) return;
  bytes[count] = 0;
  const String packet = bytes;
  const String service = header(packet, "ST");
  const String url = header(packet, "LOCATION");
  const auto address = udp.remoteIP();
  if (localUrl(url, address) && service.startsWith(Renderer)) found({Protocol::Upnp, address, 0, "", url});
}

String castText(const mdns_result_t& result, const char* key) {
  for (size_t i = 0; i < result.txt_count; ++i) {
    if (!strcmp(result.txt[i].key, key)) return String(result.txt[i].value);
  }
  return "";
}

void castFound(const mdns_result_t& result) {
  const mdns_ip_addr_t* entry = result.addr;
  while (entry && entry->addr.type != ESP_IPADDR_TYPE_V4) entry = entry->next;
  if (!entry || !entry->addr.u_addr.ip4.addr || !result.port) return;
  const IPAddress address(entry->addr.u_addr.ip4.addr);
  String name = castText(result, "fn");
  if (name.isEmpty()) name = result.instance_name;
  String model = castText(result, "md");
  model.toLowerCase();
  String deviceName = name;
  deviceName.toLowerCase();
  found({Protocol::Cast, address, result.port, name, ""});
  if (model.indexOf("authentics") >= 0 || deviceName.indexOf("authentics") >= 0) {
    found({Protocol::Upnp, address, 0, name, "http://" + address.toString() + ":49152/description.xml"});
  }
}

// Looks for UPnP and Cast receivers at the same time. UPnP receivers count as soon as they answer; the
// Cast answers arrive together when the query ends.
void discover(bool cast, uint32_t duration) {
  mdns_search_once_t* query =
      !cast ? nullptr : mdns_query_async_new(nullptr, "_googlecast", "_tcp", MDNS_TYPE_PTR, duration, 20, nullptr);
  WiFiUDP udp;
  const bool listening = udp.begin(0);
  if (listening) search(udp, Renderer);
  const uint32_t started = millis();
  // An mDNS query can only be freed once it has ended, even if Wi-Fi is gone by then.
  while (query || (millis() - started < duration && WiFi.status() == WL_CONNECTED)) {
    mdns_result_t* results = nullptr;
    if (query && mdns_query_async_get_results(query, 0, &results, nullptr)) {
      for (const mdns_result_t* result = results; result; result = result->next) castFound(*result);
      mdns_query_results_free(results);
      mdns_query_async_delete(query);
      query = nullptr;
    }
    if (listening && udp.parsePacket() > 0) upnpFound(udp);
    else delay(25);
  }
  udp.stop();
}

void discoveryTask(void*) {
  IPAddress mdnsAddress;
  // The first look after joining Wi-Fi is short, so that Cast receivers show up sooner. The full one
  // follows at once and finds slower receivers.
  bool quick = true;
  for (;;) {
    pulse(Worker::Discovery);
    if (WiFi.status() == WL_CONNECTED) {
      const auto address = WiFi.localIP();
      if (address != mdnsAddress) {
        if (mdnsAddress) MDNS.end();
        mdnsAddress = MDNS.begin("cores3-mediadeck") ? address : IPAddress();
      }
      discover(bool(mdnsAddress), quick ? 1000 : 3000);
      for (int i = 0; !quick && i < 20 && WiFi.status() == WL_CONNECTED; ++i) delay(500);
      quick = false;
    } else {
      if (mdnsAddress) {
        MDNS.end();
        mdnsAddress = IPAddress();
      }
      quick = true;
      delay(100);
    }
  }
}
}  // namespace

bool startDiscovery() {
  sightings = xQueueCreate(20, sizeof(Service*));
  return sightings && xTaskCreate(discoveryTask, "media-discovery", 6144, nullptr, 1, &task) == pdPASS;
}

void stopDiscovery() {
  if (task) vTaskDelete(task);
  if (sightings) vQueueDelete(sightings);
  task = nullptr;
  sightings = nullptr;
}

std::unique_ptr<Service> nextService() {
  Service* service = nullptr;
  if (sightings) xQueueReceive(sightings, &service, 0);
  return std::unique_ptr<Service>(service);
}
