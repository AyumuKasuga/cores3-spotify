#include "Paint.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ui {
namespace {
uint16_t* target = nullptr;
int clipTop = 0, clipBottom = H;

constexpr uint16_t swapped(uint16_t value) { return uint16_t(value << 8 | value >> 8); }

// Mixes two 565 colors with a weight from 0 to 32 by spreading the channels over 32 bits.
inline uint32_t spread(uint16_t color) { return (color | uint32_t(color) << 16) & 0x07E0F81F; }
inline uint16_t mix(uint16_t under, uint32_t over, uint32_t weight) {
  const uint32_t base = spread(under);
  const uint32_t mixed = ((((over - base) * weight) >> 5) + base) & 0x07E0F81F;
  return uint16_t(mixed | mixed >> 16);
}

inline void blend(uint16_t& pixel, uint32_t over, uint32_t weight) {
  if (weight) pixel = swapped(mix(swapped(pixel), over, weight));
}

struct Ink {
  uint32_t wide;
  uint16_t solid;
  explicit Ink(uint32_t color) : wide(spread(to565(color))), solid(swapped(to565(color))) {}
  void put(uint16_t& pixel, uint32_t weight) const {
    if (weight >= 32) pixel = solid;
    else blend(pixel, wide, weight);
  }
};
}  // namespace

void paintInto(uint16_t* pixels) { target = pixels; }
uint16_t* paintBuffer() { return target; }

void clipRows(int top, int bottom) {
  clipTop = std::max(0, top);
  clipBottom = std::min(H, bottom);
}

void clear(uint32_t color) { std::fill_n(target, W * H, swapped(to565(color))); }

void fill(int x, int y, int width, int height, uint32_t color) {
  const int left = std::max(0, x), right = std::min(W, x + width);
  if (left >= right) return;
  const uint16_t value = swapped(to565(color));
  for (int row = std::max(clipTop, y); row < std::min(clipBottom, y + height); ++row) {
    std::fill(target + row * W + left, target + row * W + right, value);
  }
}

void blendRow(int x, int y, int count, const uint8_t* levels, uint32_t color) {
  if (y < clipTop || y >= clipBottom) return;
  const Ink ink(color);
  uint16_t* row = target + y * W;
  for (int i = std::max(0, -x); i < count && x + i < W; ++i) ink.put(row[x + i], levels[i] * 2);
}

void mask(const uint8_t* bits, int x, int y, int width, int height, uint32_t color, int alpha) {
  const Ink ink(color);
  uint8_t weights[16];
  for (int level = 0; level < 16; ++level) weights[level] = (level * 32 * alpha + 1912) / 3825;
  const int first = std::max(0, -x), last = std::min(width, W - x);
  for (int line = std::max(0, clipTop - y); line < height && y + line < clipBottom; ++line) {
    uint16_t* row = target + (y + line) * W + x;
    for (int column = first, index = line * width + first; column < last; ++column, ++index) {
      const int level = index & 1 ? bits[index >> 1] & 15 : bits[index >> 1] >> 4;
      if (level) ink.put(row[column], weights[level]);
    }
  }
}

void shape(float x, float y, float width, float height, float radius, uint32_t color, int alpha) {
  if (width <= 0 || height <= 0) return;
  radius = std::min(radius, std::min(width, height) / 2);
  const Ink ink(color);
  const float strength = 32 * alpha / 255.0f;
  const float middleX = x + width / 2, middleY = y + height / 2;
  const float halfX = width / 2 - radius, halfY = height / 2 - radius;
  const int left = std::max(0, int(floorf(x))), right = std::min(W, int(ceilf(x + width)));
  for (int line = std::max(clipTop, int(floorf(y))); line < std::min(clipBottom, int(ceilf(y + height))); ++line) {
    const float down = fabsf(line + 0.5f - middleY) - halfY;
    uint16_t* row = target + line * W;
    const auto edge = [&](int column) {
      const float across = fabsf(column + 0.5f - middleX) - halfX;
      const float distance = across > 0 && down > 0 ? sqrtf(across * across + down * down) : std::max(across, down);
      const float coverage = std::clamp(radius + 0.5f - distance, 0.0f, 1.0f);
      ink.put(row[column], lroundf(strength * coverage));
      return coverage >= 1 || (across <= 0 && coverage > 0);
    };
    // Work inward from both ends until the row is evenly covered, then fill the rest.
    int from = left, to = right;
    while (from < to && !edge(from)) ++from;
    ++from;
    while (from < to && !edge(to - 1)) --to;
    --to;
    if (from >= to) continue;
    const uint32_t weight = lroundf(strength * std::clamp(radius + 0.5f - down, 0.0f, 1.0f));
    if (weight >= 32) std::fill(row + from, row + to, ink.solid);
    else
      for (int column = from; column < to; ++column) ink.put(row[column], weight);
  }
}

void circle(float x, float y, float radius, uint32_t color, int alpha) {
  shape(x - radius, y - radius, radius * 2, radius * 2, radius, color, alpha);
}

void ring(float x, float y, float radius, float thickness, float from, float to, uint32_t color) {
  if (to <= from) return;
  const Ink ink(color);
  const float outer = radius + thickness / 2, inner = radius - thickness / 2;
  const auto capAt = [&](float angle) {
    const float turn = angle * float(M_PI) / 180;
    return std::pair<float, float>(x + sinf(turn) * radius, y - cosf(turn) * radius);
  };
  const auto start = capAt(from), end = capAt(to);
  for (int line = std::max(clipTop, int(floorf(y - outer))); line < std::min(clipBottom, int(ceilf(y + outer)));
       ++line) {
    for (int column = std::max(0, int(floorf(x - outer))); column < std::min(W, int(ceilf(x + outer))); ++column) {
      const float dx = column + 0.5f - x, dy = line + 0.5f - y;
      const float distance = sqrtf(dx * dx + dy * dy);
      if (distance < inner - 1 || distance > outer + 1) continue;
      float angle = atan2f(dx, -dy) * 180 / float(M_PI);
      if (angle < 0) angle += 360;
      // Outside the arc, only the round ends count.
      float away = fabsf(distance - radius);
      if (angle < from || angle > to) {
        away = std::min(hypotf(column + 0.5f - start.first, line + 0.5f - start.second),
                        hypotf(column + 0.5f - end.first, line + 0.5f - end.second));
      }
      ink.put(target[line * W + column], lroundf(32 * std::clamp(thickness / 2 + 0.5f - away, 0.0f, 1.0f)));
    }
  }
}

void icon(Icon icon, int centerX, int centerY, uint32_t color, int alpha) {
  const IconMask& entry = IconMasks[size_t(icon)];
  mask(IconBits + entry.offset, centerX - entry.size / 2, centerY - entry.size / 2, entry.size, entry.size, color,
       alpha);
}

void picture(const uint16_t* pixels, int width, int height, int x, int y, int radius, int alpha) {
  const uint32_t strength = (alpha * 32 + 127) / 255;
  const int first = std::max(0, -x), last = std::min(width, W - x);
  if (first >= last) return;
  for (int line = std::max(0, clipTop - y); line < height && y + line < clipBottom; ++line) {
    const uint16_t* from = pixels + line * width;
    uint16_t* row = target + (y + line) * W + x;
    const float down = radius - std::min(line, height - 1 - line) - 0.5f;
    const int corner = down > 0 ? radius : 0;
    const auto put = [&](int column, uint32_t weight) {
      if (weight >= 32) row[column] = from[column];
      else blend(row[column], spread(swapped(from[column])), weight);
    };
    for (int column = first; column < last; ++column) {
      const int inset = std::min(column, width - 1 - column);
      if (inset < corner) {
        const float across = radius - inset - 0.5f;
        const float coverage = std::clamp(radius + 0.5f - sqrtf(across * across + down * down), 0.0f, 1.0f);
        put(column, lroundf(strength * coverage));
      } else if (strength >= 32) {
        const int end = std::min(last, width - corner);
        memcpy(row + column, from + column, (end - column) * 2);
        column = end - 1;
      } else {
        put(column, strength);
      }
    }
  }
}
}  // namespace ui
