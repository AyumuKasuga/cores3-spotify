#pragma once

// Type for the interface. A Font draws each character from an antialiased mask (Fonts.h), or from an
// Asian bitmap (WideFonts.h) when it has no mask. Text is placed by its baseline, with fractional
// advances and kerning so that small sizes keep even spacing.
#include <Arduino.h>

#include <cstddef>
#include <cstdint>

struct Glyph {
  uint32_t offset;
  uint16_t code, advance;  // The advance is in 1/16 px.
  uint8_t width, height;
  int8_t left, top;  // `top` is the distance above the baseline.
};

class Font {
 public:
  struct Masks {
    const Glyph* glyphs;
    size_t count;
    const uint8_t* bits;
    int phases;  // Copies of each mask, shifted by equal fractions of a pixel.
  };
  struct Bitmaps {
    const uint16_t* codes;
    size_t count;
    const uint8_t* bits;
    int cell;
  };

  // `wide` bitmaps are drawn at `wideSize`, scaled down if they are larger, and centered on the
  // capitals. `spare` holds characters that `wide` lacks.
  Font(float size, int capital, Masks masks, Bitmaps wide, int wideSize, Bitmaps spare = {})
      : capital(capital), size(size), masks(masks), wide(wide), spare(spare), wideSize(wideSize) {}

  const int capital;  // Height of capital letters.

  bool has(uint16_t code) const;
  int width(const String& value) const;
  // How many bytes from the start fit in a width, in whole characters and with `tail` after them.
  unsigned fit(const String& value, int width, uint16_t tail = 0) const;
  void draw(const String& value, int x, int baseline, uint32_t color) const;

 private:
  float size;
  Masks masks;
  Bitmaps wide, spare;
  int wideSize;

  const Glyph* glyph(uint16_t code) const;
  const uint8_t* bitmap(uint16_t code, const Bitmaps*& table) const;
  int wideAdvance(uint16_t code) const;
  int kerning(uint16_t first, uint16_t second) const;
  // Moves the pen past a character. `previous` is the one before it, or 0 if that has no mask.
  int advance(int pen, uint16_t& previous, uint16_t code) const;
  void drawWide(uint16_t code, int x, int baseline, uint32_t color) const;
  // Walks through the characters and returns the end position in 1/16 px.
  template <typename Visit>
  int walk(const String& value, Visit&& visit) const;
};
