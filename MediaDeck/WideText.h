#pragma once

// Text beyond Latin-1. M5GFX fonts hold one table each, so WideText draws every character with the
// first of its tables that has it: a base font, antialiased extras, then Asian bitmaps.
#include <lgfx/v1/LGFXBase.hpp>

#include <cstddef>
#include <cstdint>

// An antialiased glyph in ExtraFonts.h. `top` is its distance above the baseline.
struct SmoothGlyph {
  uint32_t offset;
  uint16_t code;
  uint8_t width, height, advance;
  int8_t left, top;
};

class WideText : public lgfx::IFont {
 public:
  struct Smooth {
    const SmoothGlyph* glyphs;
    size_t count;
    const uint8_t* mask;
  };
  struct Bitmaps {
    const uint16_t* codes;
    size_t count;
    const uint8_t* bits;
    int cell;
  };
  // How to place bitmaps: their size on screen and how far they reach below the baseline, so that
  // they look centered beside capital letters.
  struct Fit {
    int size, below;
  };
  // `metrics` sets the line height and baseline. Without `base`, all characters come from the tables.
  // Bitmaps of another size are scaled down. `spare` holds characters that `bitmaps` lacks.
  WideText(const lgfx::IFont* metrics, const lgfx::VLWfont* base, Smooth smooth, Bitmaps bitmaps, Fit fit,
           Bitmaps spare = {})
      : metrics(metrics), base(base), smooth(smooth), bitmaps(bitmaps), spare(spare), fit(fit) {}

  bool has(uint16_t code) const;
  void getDefaultMetric(lgfx::FontMetrics* out) const override;
  bool updateFontMetric(lgfx::FontMetrics* out, uint16_t code) const override;
  size_t drawChar(lgfx::LGFXBase* gfx, int32_t x, int32_t y, uint16_t code, const lgfx::TextStyle* style,
                  lgfx::FontMetrics* current, int32_t& filled) const override;

 private:
  const lgfx::IFont* metrics;
  const lgfx::VLWfont* base;
  Smooth smooth;
  Bitmaps bitmaps, spare;
  Fit fit;

  bool baseHas(uint16_t code) const;
  const SmoothGlyph* smoothGlyph(uint16_t code) const;
  // The bitmap of a character and the table it came from, or nullptr.
  const uint8_t* bitmap(uint16_t code, const Bitmaps*& table) const;
  int bitmapAdvance(uint16_t code) const;
};
