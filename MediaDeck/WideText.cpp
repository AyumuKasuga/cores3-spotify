#include "WideText.h"

#include <algorithm>

namespace {
constexpr int MaxGlyph = 64;
}

bool WideText::baseHas(uint16_t code) const {
  uint16_t index;
  return base && (code == ' ' || base->getUnicodeIndex(code, &index));
}

const SmoothGlyph* WideText::smoothGlyph(uint16_t code) const {
  const auto end = smooth.glyphs + smooth.count;
  const auto found = std::lower_bound(smooth.glyphs, end, code,
                                      [](const SmoothGlyph& glyph, uint16_t value) { return glyph.code < value; });
  return found != end && found->code == code ? found : nullptr;
}

const uint8_t* WideText::bitmap(uint16_t code, const Bitmaps*& table) const {
  for (const Bitmaps* candidate : {&bitmaps, &spare}) {
    const auto end = candidate->codes + candidate->count;
    const auto found = std::lower_bound(candidate->codes, end, code);
    if (found == end || *found != code) continue;
    table = candidate;
    return candidate->bits + (found - candidate->codes) * candidate->cell * (candidate->cell / 8);
  }
  return nullptr;
}

int WideText::bitmapAdvance(uint16_t code) const {
  // Half-width katakana and jamo fill half of their cell.
  return code >= 0xFF61 && code <= 0xFFDC ? fit.size / 2 : fit.size;
}

bool WideText::has(uint16_t code) const {
  const Bitmaps* table;
  return baseHas(code) || smoothGlyph(code) || bitmap(code, table);
}

void WideText::getDefaultMetric(lgfx::FontMetrics* out) const {
  metrics->getDefaultMetric(out);
  out->x_offset = 0;
  out->y_offset = 0;
}

bool WideText::updateFontMetric(lgfx::FontMetrics* out, uint16_t code) const {
  if (baseHas(code)) return base->updateFontMetric(out, code);
  if (const auto glyph = smoothGlyph(code)) {
    out->width = glyph->width;
    out->x_advance = glyph->advance;
    out->x_offset = glyph->left;
    return true;
  }
  // Unknown characters show as a narrow box.
  const Bitmaps* table;
  const bool known = bitmap(code, table);
  out->width = out->x_advance = known ? bitmapAdvance(code) : fit.size / 2;
  out->x_offset = 0;
  return known;
}

size_t WideText::drawChar(lgfx::LGFXBase* gfx, int32_t x, int32_t y, uint16_t code, const lgfx::TextStyle* style,
                          lgfx::FontMetrics* current, int32_t& filled) const {
  const int32_t baseline = y + current->baseline;
  if (baseHas(code)) {
    lgfx::FontMetrics own;
    base->getDefaultMetric(&own);
    return base->drawChar(gfx, x, baseline - own.baseline, code, style, &own, filled);
  }

  const uint32_t color = style->fore_rgb888;
  // Blends one row of 0 to 16 coverage levels into the canvas.
  const auto blend = [&](int left, int top, int width, const uint8_t* levels) {
    RGBColor row[MaxGlyph];
    gfx->readRectRGB(left, top, width, 1, row);
    for (int i = 0; i < width; ++i) {
      const auto mix = [level = levels[i]](int from, int to) { return (from * (16 - level) + to * level) / 16; };
      row[i].set(mix(row[i].R8(), color >> 16 & 255), mix(row[i].G8(), color >> 8 & 255),
                 mix(row[i].B8(), color & 255));
    }
    gfx->pushImage(left, top, width, 1, row);
  };
  uint8_t levels[MaxGlyph];

  if (const auto glyph = smoothGlyph(code)) {
    const uint8_t* mask = smooth.mask + glyph->offset;
    const int width = std::min<int>(glyph->width, MaxGlyph);
    for (int line = 0; line < glyph->height; ++line) {
      for (int column = 0; column < width; ++column) {
        const int index = line * glyph->width + column;
        const int level = index & 1 ? mask[index / 2] & 15 : mask[index / 2] >> 4;
        levels[column] = level + (level > 7);
      }
      blend(x + glyph->left, baseline - glyph->top + line, width, levels);
    }
    return glyph->advance;
  }

  gfx->setColor(lgfx::color888(color >> 16 & 255, color >> 8 & 255, color & 255));
  const Bitmaps* table = nullptr;
  const uint8_t* bits = bitmap(code, table);
  if (!bits) {
    const int width = fit.size / 2;
    gfx->drawRect(x + 1, baseline - width - 2, width - 2, width + 2);
    return width;
  }
  const int cell = table->cell, size = fit.size, top = baseline + fit.below - size;
  const auto on = [&](int column, int row) { return bits[row * (cell / 8) + column / 8] >> (7 - column % 8) & 1; };
  gfx->startWrite();
  for (int line = 0; line < size; ++line) {
    if (cell == size) {
      for (int column = 0; column < size; ++column) {
        const int start = column;
        while (column < size && on(column, line)) ++column;
        if (column > start) gfx->writeFastHLine(x + start, top + line, column - start);
      }
      continue;
    }
    // Sample each pixel 4 x 4 times to shrink the bitmap smoothly.
    for (int column = 0; column < size; ++column) {
      levels[column] = 0;
      for (int sample = 0; sample < 16; ++sample) {
        levels[column] += on((column * 4 + sample % 4) * cell / (size * 4), (line * 4 + sample / 4) * cell / (size * 4));
      }
    }
    blend(x, top + line, size, levels);
  }
  gfx->endWrite();
  return bitmapAdvance(code);
}
