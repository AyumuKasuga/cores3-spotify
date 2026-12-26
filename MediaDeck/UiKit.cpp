#include "Ui.h"
#include "Fonts.h"
#include "Markup.h"
#include "WideFonts.h"

#include <algorithm>

namespace ui {
std::vector<Hit> hits;

namespace {
template <size_t N>
constexpr Font::Masks masks(const Glyph (&glyphs)[N], const uint8_t* bits, int phases) { return {glyphs, N, bits, phases}; }
constexpr Font::Bitmaps wideTitle{WideTitleCodes, std::size(WideTitleCodes), WideTitleBits, 24};
constexpr Font::Bitmaps wideLabel{WideLabelCodes, std::size(WideLabelCodes), WideLabelBits, 16};
}  // namespace

const Font Title(27.5f, 20, masks(TitleGlyphs, TitleMask, TitlePhases), wideTitle, 24);
const Font Heading(22, 16, masks(HeadingGlyphs, HeadingMask, HeadingPhases), wideTitle, 24);
const Font Body(16.5f, 12, masks(BodyGlyphs, BodyMask, BodyPhases), wideLabel, 16);
const Font Caption(12.83f, 9, masks(CaptionGlyphs, CaptionMask, CaptionPhases), wideTitle, 13, wideLabel);

namespace {
// Text with a character that only the Body size has uses that size throughout.
const Font& fontFor(const String& shown, const Font& font) {
  if (&font != &Title && &font != &Heading) return font;
  for (unsigned at = 0; at < shown.length();) {
    const uint32_t code = nextCodepoint(shown, at);
    if (!font.has(code) && Body.has(code)) return Body;
  }
  return font;
}

// Leaves out decorative symbols that no font has. Letters of other scripts still show as boxes, so
// that nothing meaningful disappears.
String clean(const String& value) {
  const String shown = displayText(value);
  if (isAscii(shown)) return shown;
  String output;
  for (unsigned at = 0; at < shown.length();) {
    const unsigned start = at;
    const uint32_t code = nextCodepoint(shown, at);
    const bool symbol = (code >= 0x2B0 && code < 0x300) || (code >= 0x2000 && code < 0x2E80) || (code >= 0xE000 && code < 0xF900);
    if (!symbol || Body.has(code)) output += shown.substring(start, at);
  }
  output.trim();
  return output.isEmpty() ? shown : output;
}

String shorten(String shown, int width, const Font& font) {
  if (font.width(shown) <= width) return shown;
  while (shown.length() && font.width(shown + "…") > width) clipLast(shown);
  shown.trim();
  return shown + "…";
}

String firstLine(const String& title, int width, const Font& font) {
  String line = title;
  while (line.length() && font.width(line) > width) clipLast(line);
  line.remove(lineBreak(title, line.length()));
  return line;
}
}  // namespace

void clipLast(String& text) {
  unsigned last = text.length();
  if (!last) return;
  do { --last; } while (last && (uint8_t(text[last]) & 0xC0) == 0x80);
  text.remove(last);
}

int textWidth(const String& value, const Font& font) {
  const String shown = clean(value);
  return fontFor(shown, font).width(shown);
}

String fitText(const String& value, int width, const Font& font) {
  const String shown = clean(value);
  return shorten(shown, width, fontFor(shown, font));
}

void text(const String& value, int x, int baseline, int width, const Font& font, uint32_t color) {
  const String shown = clean(value);
  const Font& used = fontFor(shown, font);
  used.draw(shorten(shown, width, used), x, baseline, color);
}

void center(const String& value, int x, int baseline, const Font& font, uint32_t color, int width) {
  text(value, x - std::min(width, textWidth(value, font)) / 2, baseline, width, font, color);
}

void right(const String& value, int x, int baseline, const Font& font, uint32_t color, int width) {
  text(value, x - std::min(width, textWidth(value, font)), baseline, width, font, color);
}

void titleLines(const String& value, int baseline, int width) {
  const String title = clean(value);
  const Font* font = &fontFor(title, Title);
  if (font->width(title) <= width) {
    font->draw(title, 14, baseline, White);
    return;
  }
  String first = firstLine(title, width, *font), rest = title.substring(first.length());
  rest.trim();
  if (font == &Title && font->width(rest) > width) {
    font = &Heading;
    first = firstLine(title, width, *font);
    rest = title.substring(first.length());
    rest.trim();
  }
  first.trim();
  font->draw(first, 14, baseline - (font == &Title ? 30 : 26), White);
  font->draw(shorten(rest, width, *font), 14, baseline, White);
}

String timeText(int seconds) {
  char buffer[20];
  if (seconds >= 3600) snprintf(buffer, sizeof(buffer), "%d:%02d:%02d", seconds / 3600,
                                seconds / 60 % 60, seconds % 60);
  else snprintf(buffer, sizeof(buffer), "%d:%02d", seconds / 60, seconds % 60);
  return buffer;
}

String waitText(uint32_t ms) { return timeText((ms + 999) / 1000); }

void localHit(int x, int y, int w, int h, Local local, int value, Look look) {
  hits.push_back({x, y, w, h, nullptr, Play, value, local, look});
}

void card(int x, int y, int width, int height, uint32_t color) { shape(x, y, width, height, 10, color); }

void button(int x, int y, int width, int height, const char* label, uint32_t color, uint32_t ink,
            Local action, int value, int reach) {
  const int radius = std::min(height / 2, 16);
  shape(x, y, width, height, radius, color);
  const Font& font = height >= 40 ? Body : Caption;
  center(label, x + width / 2, middle(font, y + height / 2), font, ink, width - 8);
  localHit(x - reach, y - reach, width + reach * 2, height + reach * 2, action, value, {x, y, width, height, radius});
}

void backButton(Local action, int value) {
  icon(Icon::Back, 21, HeaderMiddle, Ice);
  localHit(0, 0, 46, HeaderBottom, action, value, round(22, HeaderMiddle, 18));
}

void pageHeader(const String& title, Local back, int value) {
  backButton(back, value);
  text(title, 44, middle(Heading, HeaderMiddle), 180, Heading, White);
}

void pager(bool back, bool more, Local action, int step) {
  constexpr int top = 209, height = 28, width = 78;
  const auto draw = [&](int x, const char* label, Icon arrow, int arrowX, int labelX, int value) {
    shape(x, top, width, height, height / 2, Panel);
    icon(arrow, arrowX, top + height / 2, Ice);
    center(label, labelX, middle(Caption, top + height / 2), Caption, Ice);
    localHit(x - 12, top - 4, width + 24, H - top + 4, action, value, {x, top, width, height, height / 2});
  };
  if (back) draw(Margin, "Back", Icon::Backward, Margin + 16, Margin + 45, -step);
  if (more) draw(W - Margin - width, "More", Icon::Forward, W - Margin - 16, W - Margin - 45, step);
}

void notice(Icon shape, const String& heading, const String& detail) {
  circle(160, 86, 26, Panel);
  icon(shape, 160, 86, Ice);
  center(heading, 160, 142, Heading, White);
  center(detail, 160, 166, Caption, Muted);
}

void statusPill(const String& message, uint32_t color) {
  const int width = std::min(296, textWidth(message, Caption) + 20);
  shape(Margin, 45, width, 22, 11, Base, 184);
  text(message, Margin + 10, middle(Caption, 56), width - 20, Caption, color);
}

void progressBar(float x, float middle, float width, float fraction, float thickness, uint32_t color) {
  const float top = middle - thickness / 2;
  shape(x, top, width, thickness, thickness / 2, White, 56);
  if (fraction > 0) shape(x, top, std::max(thickness, width * fraction), thickness, thickness / 2, color);
}

void signalBars(int x, int bottom, int rssi, uint32_t color) {
  const int level = !rssi ? 0 : rssi >= -55 ? 4 : rssi >= -65 ? 3 : rssi >= -75 ? 2 : 1;
  for (int bar = 0; bar < 4; ++bar) {
    const int height = 5 + bar * 3;
    shape(x + bar * 4, bottom - height, 3, height, 1, bar < level ? color : White, bar < level ? 255 : 64);
  }
}
}  // namespace ui
