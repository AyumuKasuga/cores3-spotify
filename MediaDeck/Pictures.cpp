#include "Pictures.h"
#include "LocalArt.h"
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
std::shared_ptr<const Picture> plain;
std::atomic<bool> finished{false};
#ifdef MEDIADECK_DIAGNOSTICS
std::atomic<uint32_t> lastMs{0};
#endif

// 8-bit RGB pixels in PSRAM while a picture is being made.
struct Pixels {
  int width, height;
  uint8_t* data;
  Pixels(int width, int height)
      : width(width),
        height(height),
        data(static_cast<uint8_t*>(heap_caps_malloc(width * height * 3, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT))) {}
  Pixels(const Pixels&) = delete;
  Pixels& operator=(const Pixels&) = delete;
  ~Pixels() { free(data); }
  uint8_t* row(int y) const { return data + y * width * 3; }
};

// Which source pixels make up one output pixel. The weights add up to 256.
struct Taps {
  static constexpr int Most = 10;
  int first = 0, count = 0;
  uint16_t weights[Most];
};

// Averages everything an output pixel covers, or interpolates when the picture is enlarged.
Taps tapsFor(int output, float step, float origin, int limit) {
  const float center = origin + (output + 0.5f) * step, reach = std::max(step, 1.0f) / 2;
  const int first = std::clamp(int(floorf(center - reach)), 0, limit - 1);
  const int last = std::clamp(int(ceilf(center + reach)) - 1, first, std::min(limit - 1, first + Taps::Most - 1));
  Taps taps;
  taps.first = first;
  int left = 256;
  for (int at = first; at <= last; ++at) {
    const float covered = std::max(0.0f, std::min(at + 1.0f, center + reach) - std::max(float(at), center - reach));
    const int weight = at == last ? left : std::min(left, int(lroundf(256 * covered / (reach * 2))));
    taps.weights[taps.count++] = weight;
    left -= weight;
  }
  return taps;
}

// Scales the decoded image to fill the output, cropping what doesn't fit.
bool resize(M5Canvas& from, const Pixels& to, float cropDown) {
  const int width = from.width(), height = from.height();
  const float step = std::min(float(width) / to.width, float(height) / to.height);
  float left = (width - to.width * step) / 2, top = (height - to.height * step) * cropDown;
  if (step == 1) {
    // The usual 640 px cover halves to exactly the right size, so its pixels are copied as they are.
    left = floorf(left);
    top = floorf(top);
    for (int y = 0; y < to.height; ++y) {
      from.readRectRGB(left, top + y, to.width, 1, reinterpret_cast<RGBColor*>(to.row(y)));
    }
    return true;
  }
  std::unique_ptr<RGBColor[]> source(new (std::nothrow) RGBColor[width]);
  std::unique_ptr<Taps[]> across(new (std::nothrow) Taps[to.width]);
  std::unique_ptr<uint32_t[]> sums(new (std::nothrow) uint32_t[to.width * 3]);
  if (!source || !across || !sums) return false;
  for (int x = 0; x < to.width; ++x) across[x] = tapsFor(x, step, left, width);
  for (int y = 0; y < to.height; ++y) {
    const Taps down = tapsFor(y, step, top, height);
    std::fill_n(sums.get(), to.width * 3, 0);
    for (int line = 0; line < down.count; ++line) {
      from.readRectRGB(0, down.first + line, width, 1, source.get());
      for (int x = 0; x < to.width; ++x) {
        uint32_t red = 0, green = 0, blue = 0;
        const Taps& taps = across[x];
        for (int tap = 0; tap < taps.count; ++tap) {
          const RGBColor& pixel = source[taps.first + tap];
          red += pixel.r * taps.weights[tap];
          green += pixel.g * taps.weights[tap];
          blue += pixel.b * taps.weights[tap];
        }
        sums[x * 3] += red * down.weights[line];
        sums[x * 3 + 1] += green * down.weights[line];
        sums[x * 3 + 2] += blue * down.weights[line];
      }
    }
    uint8_t* out = to.row(y);
    for (int i = 0; i < to.width * 3; ++i) out[i] = (sums[i] + 32768) >> 16;
  }
  return true;
}

// Softly blurs a quarter-size copy, which looks the same as blurring the full picture.
void soften(const Pixels& from, const Pixels& small) {
  for (int y = 0; y < small.height; ++y) {
    for (int x = 0; x < small.width * 3; ++x) {
      int sum = 0;
      for (int line = 0; line < 4; ++line) {
        const uint8_t* source = from.row(y * 4 + line) + x / 3 * 12 + x % 3;
        sum += source[0] + source[3] + source[6] + source[9];
      }
      small.row(y)[x] = sum >> 4;
    }
  }
  constexpr int reach = 3, passes = 3;
  uint8_t line[ui::W / 4];
  const auto pass = [&](uint8_t* start, int count, int stride) {
    for (int i = 0; i < count; ++i) line[i] = start[i * stride];
    const auto at = [&](int i) { return line[std::clamp(i, 0, count - 1)]; };
    int sum = 0;
    for (int i = -reach; i <= reach; ++i) sum += at(i);
    for (int i = 0; i < count; ++i) {
      start[i * stride] = sum / (reach * 2 + 1);
      sum += at(i + reach + 1) - at(i - reach);
    }
  };
  for (int round = 0; round < passes; ++round) {
    for (int y = 0; y < small.height; ++y)
      for (int c = 0; c < 3; ++c) pass(small.row(y) + c, small.width, 3);
    for (int x = 0; x < small.width * 3; ++x) pass(small.data + x, small.height, small.width * 3);
  }
}

float ease(float part) {
  part = std::clamp(part, 0.0f, 1.0f);
  return part * part * (3 - 2 * part);
}

// How much of the artwork shows on each row: least behind the text and controls.
float visible(int y) {
  static constexpr int rows[] = {0, 34, 60, 76, 108, 150, 184, ui::H - 1};
  static constexpr float levels[] = {.26f, .38f, .80f, .74f, .40f, .30f, .22f, .16f};
  int segment = 0;
  while (y > rows[segment + 1]) ++segment;
  const float part = float(y - rows[segment]) / (rows[segment + 1] - rows[segment]);
  return levels[segment] + (levels[segment + 1] - levels[segment]) * ease(part);
}

// Backdrops melt into a dark blur below the middle, so that lettering on a cover doesn't compete with
// the track's title.
void shade(const Pixels& pixels, const Pixels& blurred) {
  for (int y = 0; y < pixels.height; ++y) {
    const int soft = lroundf(256 * ease((y - 56) / 40.0f)), strength = lroundf(256 * visible(y));
    const int lineY = std::clamp(y * 2 - 3, 0, (blurred.height - 1) * 8), partY = lineY & 7;
    const uint8_t* above = blurred.row(lineY >> 3);
    const uint8_t* below = blurred.row(std::min(blurred.height - 1, (lineY >> 3) + 1));
    uint8_t* out = pixels.row(y);
    for (int x = 0; x < pixels.width; ++x) {
      const int columnX = std::clamp(x * 2 - 3, 0, (blurred.width - 1) * 8), partX = columnX & 7;
      const int left = (columnX >> 3) * 3, right = std::min(blurred.width - 1, (columnX >> 3) + 1) * 3;
      for (int c = 0; c < 3; ++c, ++out) {
        int art = *out;
        if (soft) {
          const int blur = ((above[left + c] * (8 - partX) + above[right + c] * partX) * (8 - partY) +
                            (below[left + c] * (8 - partX) + below[right + c] * partX) * partY) >>
                           6;
          art = (art * (256 - soft) + blur * soft) >> 8;
        }
        *out = (art * strength + int(ui::Base >> (16 - c * 8) & 255) * (256 - strength)) >> 8;
      }
    }
  }
}

// The backdrop of receivers without artwork: a soft glow from the top.
void glow(const Pixels& pixels) {
  constexpr uint32_t top = 0x232E4F;
  for (int y = 0; y < pixels.height; ++y) {
    uint8_t* out = pixels.row(y);
    for (int x = 0; x < pixels.width; ++x) {
      const float across = (x - pixels.width / 2) / float(pixels.width);
      const int strength = lroundf(256 * (1 - ease(y / 170.0f + across * across)));
      for (int shift = 16; shift >= 0; shift -= 8) {
        *out++ = (int(top >> shift & 255) * strength + int(ui::Base >> shift & 255) * (256 - strength)) >> 8;
      }
    }
  }
}

// Converts to the display's 16-bit colors. Ordered dithering hides the steps that dark gradients
// would otherwise show.
void pack(const Pixels& pixels, uint16_t* out) {
  static constexpr uint8_t order[8][8] = {{0, 32, 8, 40, 2, 34, 10, 42},  {48, 16, 56, 24, 50, 18, 58, 26},
                                          {12, 44, 4, 36, 14, 46, 6, 38}, {60, 28, 52, 20, 62, 30, 54, 22},
                                          {3, 35, 11, 43, 1, 33, 9, 41},  {51, 19, 59, 27, 49, 17, 57, 25},
                                          {15, 47, 7, 39, 13, 45, 5, 37}, {63, 31, 55, 23, 61, 29, 53, 21}};
  const uint8_t* in = pixels.data;
  for (int y = 0; y < pixels.height; ++y) {
    for (int x = 0; x < pixels.width; ++x, in += 3) {
      const int threshold = order[y & 7][x & 7];
      const int red = std::min(255, in[0] + (threshold >> 3)), green = std::min(255, in[1] + (threshold >> 4));
      const int blue = std::min(255, in[2] + (threshold >> 3));
      *out++ = __builtin_bswap16((red >> 3) << 11 | (green >> 2) << 5 | blue >> 3);
    }
  }
}

std::shared_ptr<const Picture> packed(const Pixels& pixels) {
  auto picture = std::make_shared<Picture>();
  picture->width = pixels.width;
  picture->height = pixels.height;
  picture->pixels =
      static_cast<uint16_t*>(heap_caps_malloc(pixels.width * pixels.height * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!picture->pixels) return {};
  pack(pixels, picture->pixels);
  return picture;
}

std::shared_ptr<const Picture> paint(const Artwork& image, PictureKind kind) {
  const bool backdrop = kind == PictureKind::Backdrop;
  const int width = backdrop ? ui::W : kind == PictureKind::Cover ? 96 : 34;
  const int height = backdrop ? ui::H : width;
  Pixels pixels(width, height);
  if (!pixels.data) return {};
  {
    // The decoder halves images well but skips pixels at other scales, so it only halves here.
    int halvings = 0;
    while (halvings < 3 && int(image.width >> (halvings + 1)) >= width &&
           int(image.height >> (halvings + 1)) >= height) {
      ++halvings;
    }
    const float scale = 1.0f / (1 << halvings);
    M5Canvas decoded;
    decoded.setColorDepth(24);
    decoded.setPsram(true);
    if (!decoded.createSprite(std::max(1u, image.width >> halvings), std::max(1u, image.height >> halvings))) return {};
    decoded.fillScreen(ui::Panel);
    const bool drawn = image.png ? decoded.drawPng(image.bytes, image.size, 0, 0, 0, 0, 0, 0, scale, scale) :
                                   decoded.drawJpg(image.bytes, image.size, 0, 0, 0, 0, 0, 0, scale, scale);
    decoded.releasePngMemory();
    if (!drawn || !resize(decoded, pixels, backdrop ? .39f : .5f)) return {};
  }
  if (backdrop) {
    Pixels blurred(width / 4, height / 4);
    if (!blurred.data) return {};
    soften(pixels, blurred);
    shade(pixels, blurred);
  }
  return packed(pixels);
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
  {
    Pixels pixels(ui::W, ui::H);
    if (pixels.data) {
      glow(pixels);
      plain = packed(pixels);
    }
  }
  for (size_t i = 0; i < std::size(slots); ++i) {
    slots[i].kind = i < Backdrops          ? PictureKind::Backdrop :
                    i < Backdrops + Covers ? PictureKind::Cover :
                                             PictureKind::Row;
  }
  lock = xSemaphoreCreateMutex();
  // The stack is in PSRAM because TLS needs the internal RAM. The display loop runs on the other
  // core, so decoding doesn't slow it down.
  if (lock && xTaskCreatePinnedToCoreWithCaps(pictureTask, "pictures", 10240, nullptr, tskIDLE_PRIORITY, &painter, 0,
                                              MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS)
    return;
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

std::shared_ptr<const Picture> pictureFor(const Player& player, PictureKind kind) {
  return pictureFor(player.art ? player.art : artworkFor(player.artKey), kind);
}

const Picture* plainBackdrop() { return plain.get(); }

bool takeNewPicture() { return finished.exchange(false); }
#ifdef MEDIADECK_DIAGNOSTICS
uint32_t pictureMs() { return lastMs.load(); }
#endif
