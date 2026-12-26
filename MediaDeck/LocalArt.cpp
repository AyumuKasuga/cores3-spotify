#include "LocalArt.h"
#include "Lan.h"

#include <atomic>
#include <esp_heap_caps.h>

namespace {
constexpr size_t MaxArt = 256 * 1024;
constexpr uint32_t RetryDelay = 12000;
// Covers often come in groups, so the connection stays open briefly.
constexpr uint32_t KeepOpenMs = 8000;

struct Entry {
  String url;
  std::shared_ptr<const Artwork> image;
  uint32_t used = 0, failed = 0;
  bool pending = false;
};

// Room for the current artwork plus a screen of search thumbnails and scrolling headroom.
Entry cache[12];
QueueHandle_t requests;
SemaphoreHandle_t cacheLock;
std::atomic<bool> arrived{false};

class ArtBuffer : public Stream {
 public:
  explicit ArtBuffer(Artwork& output) : image(output) {}
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t* bytes, size_t count) override {
    if (count > MaxArt - image.size) return 0;
    if (image.size + count > capacity) {
      const size_t wanted = std::min(MaxArt, std::max(capacity * 2, image.size + count + 4096));
      auto* resized = static_cast<uint8_t*>(
          heap_caps_realloc(image.bytes, wanted, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
      if (!resized) return 0;
      image.bytes = resized;
      capacity = wanted;
    }
    memcpy(image.bytes + image.size, bytes, count);
    image.size += count;
    return count;
  }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}
 private:
  Artwork& image;
  size_t capacity = 0;
};

uint32_t integer(const uint8_t* bytes) {
  return uint32_t(bytes[0]) << 24 | uint32_t(bytes[1]) << 16 | uint32_t(bytes[2]) << 8 | bytes[3];
}

bool geometry(Artwork& image) {
  const uint8_t* data = image.bytes;
  const size_t size = image.size;
  if (size >= 24 && integer(data) == 0x89504e47 && integer(data + 12) == 0x49484452) {
    const auto width = integer(data + 16), height = integer(data + 20);
    if (!width || !height || width > 2048 || height > 2048) return false;
    image.width = width;
    image.height = height;
    image.png = true;
    return true;
  }
  if (size < 4 || data[0] != 0xff || data[1] != 0xd8) return false;
  size_t pos = 2;
  while (pos + 4 < size && data[pos++] == 0xff) {
    while (pos < size && data[pos] == 0xff) ++pos;
    if (pos + 2 >= size) return false;
    const auto marker = data[pos++];
    const auto segment = unsigned(data[pos]) << 8 | data[pos + 1];
    if (segment < 2 || pos + segment > size) return false;
    if ((marker == 0xc0 || marker == 0xc1 || marker == 0xc2) && segment >= 8) {
      image.height = unsigned(data[pos + 3]) << 8 | data[pos + 4];
      image.width = unsigned(data[pos + 5]) << 8 | data[pos + 6];
      return image.width && image.height && image.width <= 2048 && image.height <= 2048;
    }
    pos += segment;
  }
  return false;
}
std::shared_ptr<Artwork> downloadArtwork(const String& url) {
  auto image = std::make_shared<Artwork>();
  ArtBuffer buffer(*image);
  if (!artRead(url, buffer, MaxArt) || !geometry(*image)) return {};
  return image;
}

void artworkTask(void*) {
  for (;;) {
    Entry* entry;
    if (xQueueReceive(requests, &entry, pdMS_TO_TICKS(KeepOpenMs)) != pdPASS) {
      artRelease();
      if (xQueueReceive(requests, &entry, portMAX_DELAY) != pdPASS) continue;
    }
    // The slot and its URL stay in place until the download completes.
    auto image = downloadArtwork(entry->url);
    xSemaphoreTake(cacheLock, portMAX_DELAY);
    entry->image = std::move(image);
    entry->failed = entry->image ? 0 : millis();
    entry->pending = false;
    if (entry->image) arrived.store(true);
    xSemaphoreGive(cacheLock);
  }
}
}

void startArtwork() {
  cacheLock = xSemaphoreCreateMutex();
  requests = xQueueCreate(4, sizeof(Entry*));
  if (cacheLock && requests && xTaskCreate(artworkTask, "media-art", 8192, nullptr, 1, nullptr) == pdPASS) return;
  if (requests) vQueueDelete(requests);
  if (cacheLock) vSemaphoreDelete(cacheLock);
  requests = nullptr;
  cacheLock = nullptr;
}

std::shared_ptr<const Artwork> artworkFor(const String& url) {
  if (!requests || url.length() > 900 ||
      (!url.startsWith("https://") && !url.startsWith("http://"))) return {};
  if (url.startsWith("https://") && !tlsReady()) return {};
  xSemaphoreTake(cacheLock, portMAX_DELAY);
  const uint32_t now = millis();
  Entry* entry = nullptr;
  Entry* oldest = nullptr;
  for (auto& candidate : cache) {
    if (candidate.url == url) {
      entry = &candidate;
      break;
    }
    if (!candidate.pending && (!oldest || candidate.url.isEmpty() ||
        (!oldest->url.isEmpty() && now - candidate.used > now - oldest->used))) oldest = &candidate;
  }
  if (!entry && oldest && uxQueueSpacesAvailable(requests)) {
    *oldest = Entry{};
    oldest->url = url;
    entry = oldest;
  }
  std::shared_ptr<const Artwork> image;
  if (entry) {
    entry->used = now;
    image = entry->image;
    if (!image && !entry->pending && (!entry->failed || now - entry->failed >= RetryDelay)) {
      entry->pending = xQueueSend(requests, &entry, 0) == pdPASS;
    }
  }
  xSemaphoreGive(cacheLock);
  return image;
}

bool takeNewArtwork() { return arrived.exchange(false); }
