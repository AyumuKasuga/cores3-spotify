#include "Type.h"
#include "Fonts.h"
#include "Markup.h"
#include "Paint.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr int MaxGlyph = 64;
}  // namespace

const Glyph* Font::glyph(uint16_t code) const {
  const auto end = masks.glyphs + masks.count;
  const auto found =
      std::lower_bound(masks.glyphs, end, code, [](const Glyph& glyph, uint16_t value) { return glyph.code < value; });
  return found != end && found->code == code ? found : nullptr;
}

const uint8_t* Font::bitmap(uint16_t code, const Bitmaps*& table) const {
  for (const Bitmaps* candidate : {&wide, &spare}) {
    const auto end = candidate->codes + candidate->count;
    const auto found = std::lower_bound(candidate->codes, end, code);
    if (found == end || *found != code) continue;
    table = candidate;
    return candidate->bits + (found - candidate->codes) * candidate->cell * (candidate->cell / 8);
  }
  return nullptr;
}

int Font::wideAdvance(uint16_t code) const {
  // Unknown characters show as a narrow box. Half-width katakana and jamo fill half of their cell.
  const Bitmaps* table;
  const bool narrow = (code >= 0xFF61 && code <= 0xFFDC) || !bitmap(code, table);
  return narrow ? wideSize / 2 : wideSize;
}

int Font::kerning(uint16_t first, uint16_t second) const {
  const uint32_t pair = uint32_t(first) << 16 | second;
  const auto found = std::lower_bound(std::begin(KernPairs), std::end(KernPairs), pair);
  if (found == std::end(KernPairs) || *found != pair) return 0;
  return lroundf(KernValues[found - KernPairs] * size / 16);
}

bool Font::has(uint16_t code) const {
  const Bitmaps* table;
  return glyph(code) || bitmap(code, table);
}

template <typename Visit>
int Font::walk(const String& value, Visit&& visit) const {
  int pen = 0;
  uint16_t previous = 0;
  for (unsigned at = 0; at < value.length();) {
    const uint16_t code = nextCodepoint(value, at);
    const Glyph* shape = glyph(code);
    if (shape && previous) pen += kerning(previous, code);
    visit(code, shape, pen);
    pen += shape ? shape->advance : wideAdvance(code) * 16;
    previous = shape ? code : 0;
  }
  return pen;
}

int Font::width(const String& value) const {
  return (walk(value, [](uint16_t, const Glyph*, int) {}) + 15) / 16;
}

int Font::advance(int pen, uint16_t& previous, uint16_t code) const {
  const Glyph* shape = glyph(code);
  if (shape && previous) pen += kerning(previous, code);
  previous = shape ? code : 0;
  return pen + (shape ? shape->advance : wideAdvance(code) * 16);
}

unsigned Font::fit(const String& value, int width, uint16_t tail) const {
  unsigned fitting = 0, at = 0;
  int pen = 0;
  uint16_t previous = 0;
  while (pen <= width * 16) {
    uint16_t last = previous;
    if ((tail ? advance(pen, last, tail) : pen) <= width * 16) fitting = at;
    if (at >= value.length()) break;
    pen = advance(pen, previous, nextCodepoint(value, at));
  }
  return fitting;
}

void Font::draw(const String& value, int x, int baseline, uint32_t color) const {
  walk(value, [&](uint16_t code, const Glyph* shape, int pen) {
    if (!shape) {
      drawWide(code, x + (pen + 8) / 16, baseline, color);
      return;
    }
    // Pick the copy of the mask closest to the fractional position.
    const int steps = (pen * masks.phases + 8) >> 4;
    const int column = steps / masks.phases, phase = steps % masks.phases;
    const int bytes = (shape->width * shape->height + 1) / 2;
    ui::mask(masks.bits + shape->offset + phase * bytes, x + column + shape->left, baseline - shape->top, shape->width,
             shape->height, color);
  });
}

void Font::drawWide(uint16_t code, int x, int baseline, uint32_t color) const {
  const Bitmaps* table = nullptr;
  const uint8_t* bits = bitmap(code, table);
  if (!bits) {
    const int box = wideSize / 2 - 2;
    ui::fill(x + 1, baseline - capital, box, 1, color);
    ui::fill(x + 1, baseline - 1, box, 1, color);
    ui::fill(x + 1, baseline - capital + 1, 1, capital - 2, color);
    ui::fill(x + box, baseline - capital + 1, 1, capital - 2, color);
    return;
  }
  const int cell = table->cell, top = baseline - (capital + wideSize) / 2;
  const auto on = [&](int column, int row) {
    return column >= 0 && row >= 0 && column < cell && row < cell &&
           (bits[row * (cell / 8) + column / 8] >> (7 - column % 8) & 1);
  };
  // Fills the notch of a diagonal step in part, which smooths slanted strokes and leaves corners sharp.
  const auto notch = [&](int column, int row) {
    for (const int side : {-1, 1}) {
      for (const int end : {-1, 1}) {
        if (on(column + side, row) && on(column, row + end) && !on(column + side, row + end)) return true;
      }
    }
    return false;
  };
  uint8_t levels[MaxGlyph];
  for (int line = 0; line < wideSize; ++line) {
    for (int column = 0; column < wideSize; ++column) {
      if (cell == wideSize) {
        levels[column] = on(column, line) ? 16 : notch(column, line) ? 6 : 0;
        continue;
      }
      // Sample each pixel 4 x 4 times to shrink the bitmap smoothly.
      int covered = 0;
      for (int sample = 0; sample < 16; ++sample) {
        covered +=
            on((column * 4 + sample % 4) * cell / (wideSize * 4), (line * 4 + sample / 4) * cell / (wideSize * 4));
      }
      levels[column] = covered;
    }
    ui::blendRow(x, top + line, wideSize, levels, color);
  }
}
