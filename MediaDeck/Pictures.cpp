#include "Pictures.h"
#include "Ui.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <esp_heap_caps.h>
#include <freertos/idf_additions.h>

namespace {
enum class Stage : uint8_t { Empty, Wanted, Painting, Done };

struct Slot {
  PictureKind kind;
  Stage stage = Stage::Empty;
  // Weak, so finished pictures don't keep the much larger downloads in memory.
  std::weak_ptr<const Artwork> source;
  std::shared_ptr<const Picture> picture;  // Stays empty if decoding failed.
  uint32_t used = 0;
};

// Three backdrops make switching between receivers instant. Rows cover a screen of search results
// and some scrolling.
constexpr size_t Backdrops = 3, Covers = 2, Rows = 12;
Slot slots[Backdrops + Covers + Rows];
constexpr unsigned MaxQuickPixels = 1200 * 1200;
uint32_t uses = 0;
SemaphoreHandle_t lock;
TaskHandle_t painter;
std::atomic<bool> finished{false};
#ifdef MEDIADECK_DIAGNOSTICS
std::atomic<uint32_t> lastMs{0};
#endif

// Darkens the art where text and controls go.
void shade(M5Canvas& picture) {
  using namespace ui;
  static constexpr int rows[] = {0, 32, 54, 74, 96, 147, 176, 239};
  static constexpr float brightness[] = {.27f, .55f, .88f, .55f, .37f, .26f, .14f, .10f};
  RGBColor pixels[W];
  int segment = 0;
  for (int y = 0; y < H; ++y) {
    if (segment < 6 && y > rows[segment + 1]) ++segment;
    const float fraction = float(y - rows[segment]) / (rows[segment + 1] - rows[segment]);
    const float strength = brightness[segment] + (brightness[segment + 1] - brightness[segment]) * fraction;
    picture.readRectRGB(0, y, W, 1, pixels);
    for (int x = 0; x < W; ++x) {
      tint(pixels[x], lroundf(255 * (1 - strength * (.79f + .21f * x / (W - 1)))));
    }
    picture.pushImage(0, y, W, 1, pixels);
  }
}

std::shared_ptr<const Picture> paint(const Artwork& image, PictureKind kind) {
  const bool backdrop = kind == PictureKind::Backdrop;
  const int width = backdrop ? ui::W : kind == PictureKind::Cover ? 86 : 34;
  const int height = backdrop ? ui::H : width;
  auto picture = std::make_shared<Picture>();
  picture->width = width;
  picture->height = height;
  picture->pixels = static_cast<uint16_t*>(heap_caps_malloc(width * height * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!picture->pixels) return {};
  M5Canvas sprite;
  sprite.setBuffer(picture->pixels, width, height, 16);
  sprite.fillScreen(kind == PictureKind::Row ? ui::Panel : ui::Base);

  const float across = float(width) / image.width, down = float(height) / image.height;
  // A backdrop is cropped to fill the screen. The others show the whole image.
  const float scale = backdrop ? std::max(across, down) : std::min(across, down);
  int x = 0, y = 0, cropX = 0, cropY = 0;
  if (backdrop) {
    cropX = std::max(0L, lroundf((image.width * scale - width) * .5f));
    cropY = std::max(0L, lroundf((image.height * scale - height) * .39f));
  } else if (kind == PictureKind::Cover) {
    x = (width - lroundf(image.width * scale)) / 2;
    y = (height - lroundf(image.height * scale)) / 2;
  }
  const int maxWidth = backdrop ? width : 0, maxHeight = backdrop ? height : 0;
  const bool decoded = image.png ?
      sprite.drawPng(image.bytes, image.size, x, y, maxWidth, maxHeight, cropX, cropY, scale, scale) :
      sprite.drawJpg(image.bytes, image.size, x, y, maxWidth, maxHeight, cropX, cropY, scale, scale);
  sprite.releasePngMemory();
  if (!decoded) return {};
  if (backdrop) shade(sprite);
  return picture;
}

// Paints the most recently requested picture first, so skipping through tracks doesn't queue up
// covers that are no longer shown.
bool paintNext() {
  xSemaphoreTake(lock, portMAX_DELAY);
  Slot* next = nullptr;
  for (auto& slot : slots) {
    if (slot.stage == Stage::Wanted && (!next || slot.used > next->used)) next = &slot;
  }
  if (!next) {
    xSemaphoreGive(lock);
    return false;
  }
  auto art = next->source.lock();
  next->stage = art ? Stage::Painting : Stage::Empty;
  const PictureKind kind = next->kind;
  xSemaphoreGive(lock);
  if (!art) return true;

#ifdef MEDIADECK_DIAGNOSTICS
  const uint32_t started = millis();
#endif
  // Covers decode at normal priority. Huge images drop to idle priority, which lets the idle task
  // feed the watchdog.
  vTaskPrioritySet(nullptr, art->width * art->height <= MaxQuickPixels ? 1 : tskIDLE_PRIORITY);
  auto picture = paint(*art, kind);
#ifdef MEDIADECK_DIAGNOSTICS
  lastMs.store(millis() - started);
#endif
  xSemaphoreTake(lock, portMAX_DELAY);
  next->picture = std::move(picture);
  next->stage = Stage::Done;
  xSemaphoreGive(lock);
  finished.store(true);
  return true;
}

void pictureTask(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    while (paintNext()) {}
  }
}
}  // namespace

void startPictures() {
  for (size_t i = 0; i < std::size(slots); ++i) {
    slots[i].kind = i < Backdrops ? PictureKind::Backdrop : i < Backdrops + Covers ? PictureKind::Cover : PictureKind::Row;
  }
  lock = xSemaphoreCreateMutex();
  // The stack is in PSRAM because TLS needs the internal RAM. The display loop runs on the other
  // core, so decoding doesn't slow it down.
  if (lock && xTaskCreatePinnedToCoreWithCaps(pictureTask, "pictures", 10240, nullptr, tskIDLE_PRIORITY, &painter, 0,
                                              MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS) return;
  painter = nullptr;
}

std::shared_ptr<const Picture> pictureFor(const std::shared_ptr<const Artwork>& art, PictureKind kind) {
  if (!painter || !art) return {};
  std::shared_ptr<const Picture> picture, dropped;
  bool wake = false;
  xSemaphoreTake(lock, portMAX_DELAY);
  Slot* match = nullptr;
  Slot* oldest = nullptr;
  for (auto& slot : slots) {
    if (slot.kind != kind) continue;
    if (slot.stage != Stage::Empty && !slot.source.owner_before(art) && !art.owner_before(slot.source)) {
      match = &slot;
      break;
    }
    if (slot.stage != Stage::Painting && (!oldest || slot.used < oldest->used)) oldest = &slot;
  }
  if (!match && oldest) {
    match = oldest;
    dropped = std::move(match->picture);
    match->picture = nullptr;
    match->source = art;
    match->stage = Stage::Wanted;
    wake = true;
  }
  if (match) {
    match->used = ++uses;
    picture = match->picture;
  }
  xSemaphoreGive(lock);
  if (wake) xTaskNotifyGive(painter);
  return picture;
}

bool takeNewPicture() { return finished.exchange(false); }
#ifdef MEDIADECK_DIAGNOSTICS
uint32_t pictureMs() { return lastMs.load(); }
#endif
