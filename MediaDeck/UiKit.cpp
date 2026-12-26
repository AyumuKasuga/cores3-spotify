#include "Ui.h"
#include "DeckFonts.h"
#include "ExtraFonts.h"
#include "Markup.h"
#include "WideFonts.h"

#include <algorithm>
#include <cmath>

namespace ui {
M5Canvas canvas(&M5.Display), backdrop(&M5.Display), thumbnail(&M5.Display);
bool backdropReady = false, thumbnailReady = false, smooth = false;
std::vector<Hit> hits;

namespace {
lgfx::PointerWrapper titleData(DeckTitle, sizeof(DeckTitle)), labelData(DeckLabel, sizeof(DeckLabel));
lgfx::PointerWrapper compactTitleData(DeckCompactTitle, sizeof(DeckCompactTitle));
lgfx::VLWfont titleFont, compactTitleFont, labelFont;

template <size_t N>
constexpr WideText::Smooth extras(const SmoothGlyph (&glyphs)[N], const uint8_t* mask) { return {glyphs, N, mask}; }
constexpr WideText::Bitmaps titleBitmaps{WideTitleCodes, std::size(WideTitleCodes), WideTitleBits, 24};
constexpr WideText::Bitmaps labelBitmaps{WideLabelCodes, std::size(WideLabelCodes), WideLabelBits, 16};
const WideText wideTitle(&titleFont, &titleFont, extras(ExtraTitleGlyphs, ExtraTitleMask), titleBitmaps, {24, 2});
const WideText wideCompactTitle(&compactTitleFont, &compactTitleFont,
                                extras(ExtraCompactTitleGlyphs, ExtraCompactTitleMask), titleBitmaps, {24, 2});
const WideText wideLabel(&labelFont, &labelFont, extras(ExtraLabelGlyphs, ExtraLabelMask), labelBitmaps, {16, 2});
const WideText wideSmall(&fonts::DejaVu12, nullptr, extras(ExtraSmallGlyphs, ExtraSmallMask), labelBitmaps, {16, 3});
const WideText wideTiny(&fonts::DejaVu9, nullptr, extras(ExtraTinyGlyphs, ExtraTinyMask), titleBitmaps, {12, 3},
                        labelBitmaps);

// The DejaVu fonts hold only ASCII, so other text uses a similar font with more characters. Titles
// with a character that only the label size has use that size throughout.
const lgfx::IFont* fontFor(const String& value, const lgfx::IFont* font) {
  if (isAscii(value)) return font;
  if (font == &fonts::DejaVu12) return &wideSmall;
  if (font == &fonts::DejaVu9) return &wideTiny;
  if (font == &wideTitle || font == &wideCompactTitle) {
    const auto title = static_cast<const WideText*>(font);
    for (unsigned at = 0; at < value.length();) {
      const uint32_t code = nextCodepoint(value, at);
      if (!title->has(code) && wideLabel.has(code)) return &wideLabel;
    }
  }
  return font;
}

String firstLine(const String& title, int width) {
  String line = title;
  while (line.length() && canvas.textWidth(line) > width) clipLast(line);
  line.remove(lineBreak(title, line.length()));
  return line;
}
}  // namespace

void loadUi() {
  canvas.setColorDepth(16);
  canvas.setPsram(true);
  canvas.createSprite(W, H);
  backdrop.setColorDepth(16);
  backdrop.setPsram(true);
  backdropReady = backdrop.createSprite(W, H) != nullptr;
  thumbnail.setColorDepth(16);
  thumbnail.setPsram(true);
  thumbnailReady = thumbnail.createSprite(86, 86) != nullptr;
  smooth = titleFont.loadFont(&titleData) && compactTitleFont.loadFont(&compactTitleData) &&
           labelFont.loadFont(&labelData);
  hits.reserve(24);
}

const lgfx::IFont* label() { return smooth ? static_cast<const lgfx::IFont*>(&wideLabel) : &fonts::DejaVu12; }
const lgfx::IFont* headline() { return smooth ? static_cast<const lgfx::IFont*>(&wideTitle) : &fonts::DejaVu24; }

void clipLast(String& text) {
  unsigned last = text.length();
  if (!last) return;
  do { --last; } while (last && (uint8_t(text[last]) & 0xC0) == 0x80);
  text.remove(last);
}

int textWidth(const String& value, const lgfx::IFont* font) {
  const String shown = displayText(value);
  return canvas.textWidth(shown, fontFor(shown, font));
}

String fitText(const String& value, int width, const lgfx::IFont* font) {
  String shown = displayText(value);
  font = fontFor(shown, font);
  if (canvas.textWidth(shown, font) <= width) return shown;
  while (shown.length() && canvas.textWidth(shown + "...", font) > width) clipLast(shown);
  return shown + "...";
}

void text(const String& value, int x, int y, int width, const lgfx::IFont* font, uint32_t color) {
  const String shown = fitText(value, width, font);
  canvas.setFont(fontFor(displayText(value), font));
  canvas.setTextColor(color);
  canvas.drawString(shown, x, y);
}

int titleLines(const String& value) {
  constexpr int width = 289;
  const String title = displayText(value);
  const lgfx::IFont* font = fontFor(title, headline());
  canvas.setFont(font);
  if (canvas.textWidth(title) <= width) {
    text(title, 15, 92, width, font, White);
    return 125;
  }

  String first = firstLine(title, width);
  String rest = title.substring(first.length());
  rest.trim();
  if (font == &wideTitle && canvas.textWidth(rest) > width) {
    font = &wideCompactTitle;
    canvas.setFont(font);
    first = firstLine(title, width);
    rest = title.substring(first.length());
    rest.trim();
  }
  text(first, 15, 75, width, font, White);
  text(rest, 15, 105, width, font, White);
  return 135;
}

void center(const String& value, int x, int y, const lgfx::IFont* font, uint32_t color) {
  text(value, x - textWidth(value, font) / 2, y, 300, font, color);
}

void right(const String& value, int x, int y, const lgfx::IFont* font, uint32_t color) {
  text(value, x - textWidth(value, font), y, 300, font, color);
}

void stroke(int x1, int y1, int x2, int y2, uint32_t color, float r) {
  canvas.drawWideLine(x1, y1, x2, y2, r, color);
}

void icon(Icon shape, int x, int y, uint32_t color, bool large) {
  switch (shape) {
    case Icon::Play:
    case Icon::Forward:
    case Icon::Back: {
      const int direction = shape == Icon::Back ? -1 : 1;
      const int height = large ? 11 : 7;
      const int back = large ? 7 : 5;
      const int front = large ? 11 : 7;
      for (int row = -height; row <= height; ++row) {
        stroke(x - direction * back, y + row, x + direction * (front - abs(row) * (back + front) / height),
               y + row, color, 0.55f);
      }
      if (shape != Icon::Play) stroke(x + direction * 9, y - 6, x + direction * 9, y + 6, color);
      break;
    }
    case Icon::Pause:
      if (large) {
        stroke(x - 5, y - 8, x - 5, y + 8, color, 2.4f);
        stroke(x + 5, y - 8, x + 5, y + 8, color, 2.4f);
      } else {
        stroke(x - 3, y - 5, x - 3, y + 5, color, 1.65f);
        stroke(x + 3, y - 5, x + 3, y + 5, color, 1.65f);
      }
      break;
    case Icon::Sound:
    case Icon::Silent:
      canvas.fillTriangle(x - 5, y - 3, x, y - 6, x, y + 6, color);
      canvas.fillTriangle(x - 5, y + 3, x - 5, y - 3, x, y + 6, color);
      canvas.fillRect(x - 8, y - 3, 4, 7, color);
      if (shape == Icon::Silent) {
        stroke(x + 3, y - 3, x + 8, y + 2, color);
        stroke(x + 8, y - 3, x + 3, y + 2, color);
      } else {
        stroke(x + 4, y - 3, x + 5, y, color);
        stroke(x + 5, y, x + 4, y + 3, color);
        stroke(x + 7, y - 5, x + 9, y, color);
        stroke(x + 9, y, x + 7, y + 5, color);
      }
      break;
    case Icon::Heart:
      stroke(x, y + 8, x - 8, y, color);
      stroke(x, y + 8, x + 8, y, color);
      stroke(x - 8, y, x - 8, y - 4, color);
      stroke(x + 8, y, x + 8, y - 4, color);
      stroke(x - 8, y - 4, x - 4, y - 7, color);
      stroke(x + 8, y - 4, x + 4, y - 7, color);
      stroke(x - 4, y - 7, x, y - 3, color);
      stroke(x + 4, y - 7, x, y - 3, color);
      break;
    case Icon::Note:
      canvas.fillSmoothCircle(x - 3, y + 5, 3, color);
      stroke(x, y + 4, x, y - 8, color);
      stroke(x, y - 8, x + 6, y - 5, color);
      break;

  }
}

String timeText(int seconds) {
  char buffer[20];
  if (seconds >= 3600) snprintf(buffer, sizeof(buffer), "%d:%02d:%02d", seconds / 3600,
                                seconds / 60 % 60, seconds % 60);
  else snprintf(buffer, sizeof(buffer), "%d:%02d", seconds / 60, seconds % 60);
  return buffer;
}

void localHit(int x, int y, int w, int h, Local local, int value) {
  hits.push_back({x, y, w, h, nullptr, Play, value, local});
}

void tint(RGBColor& pixel, int alpha) {
  const auto mix = [alpha](int art, int tint) { return (art * (255 - alpha) + tint * alpha) / 255; };
  pixel.R8(mix(pixel.R8(), (Base >> 16) & 255));
  pixel.G8(mix(pixel.G8(), (Base >> 8) & 255));
  pixel.B8(mix(pixel.B8(), Base & 255));
}

void glass(int x, int y, int width, int height, int radius) {
  RGBColor pixels[W];
  const float corner = radius - 0.5f;
  for (int row = 0; row < height; ++row) {
    const float dy = std::max(0.0f, corner - std::min(row, height - 1 - row));
    const float edge = corner - sqrtf(std::max(0.0f, corner * corner - dy * dy));
    const int inset = int(edge);
    const int count = width - 2 * inset;
    canvas.readRectRGB(x + inset, y + row, count, 1, pixels);
    for (int col = 0; col < count; ++col) {
      const float coverage = col == 0 || col == count - 1 ? 1 - (edge - inset) : 1;
      tint(pixels[col], lroundf(152 * coverage));
    }
    canvas.pushImage(x + inset, y + row, count, 1, pixels);
  }
}

void arc(float cx, float cy, float radius, float from, float to, float width, uint32_t color) {
  constexpr int Steps = 10;
  float previousX = 0, previousY = 0;
  for (int i = 0; i <= Steps; ++i) {
    const float angle = (from + (to - from) * i / Steps) * PI / 180;
    const float x = cx + radius * cosf(angle), y = cy - radius * sinf(angle);
    if (i) canvas.drawWideLine(previousX, previousY, x, y, width / 2, color);
    previousX = x;
    previousY = y;
  }
}

void searchGlyph(int x, int y, uint32_t color) {
  canvas.fillSmoothCircle(x - 2, y - 2, 7, color);
  canvas.fillSmoothCircle(x - 2, y - 2, 5, Button);
  stroke(x + 3, y + 3, x + 9, y + 9, color, 1.4f);
}

void microphone(int x, int y, uint32_t color) {
  canvas.fillSmoothRoundRect(x - 4, y - 10, 8, 15, 4, color);
  stroke(x - 8, y, x - 8, y + 4, color);
  stroke(x + 8, y, x + 8, y + 4, color);
  stroke(x - 8, y + 4, x - 4, y + 8, color);
  stroke(x + 8, y + 4, x + 4, y + 8, color);
  stroke(x - 4, y + 8, x + 4, y + 8, color);
  stroke(x, y + 8, x, y + 12, color);
}

void signalBars(int x, int bottom, int rssi, uint32_t color) {
  const int level = !rssi ? 0 : rssi >= -55 ? 4 : rssi >= -65 ? 3 : rssi >= -75 ? 2 : 1;
  for (int bar = 0; bar < 4; ++bar) {
    const int height = 5 + bar * 3;
    canvas.fillSmoothRoundRect(x + bar * 4, bottom - height, 3, height, 1, bar < level ? color : 0x465068);
  }
}

void backButton() {
  canvas.fillSmoothRoundRect(12, 8, 41, 32, 10, Button);
  stroke(35, 18, 30, 24, Ice, 1.1f);
  stroke(30, 24, 35, 30, Ice, 1.1f);
}

}  // namespace ui
