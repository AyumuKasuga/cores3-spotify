#include "check.h"
#include "Fonts.h"
#include "WideFonts.h"

#include <iterator>

namespace {
const Font Body(16.5f, 12, {BodyGlyphs, std::size(BodyGlyphs), BodyMask, BodyPhases},
                {WideLabelCodes, std::size(WideLabelCodes), WideLabelBits, 16}, 16);

// The slow way: drop characters from the end until the rest fits.
unsigned fitByTrying(const String& text, int width, const char* tail) {
  for (unsigned end = text.length();; --end) {
    if (end < text.length() && (uint8_t(text[end]) & 0xC0) == 0x80) continue;
    if (!end || Body.width(text.substring(0, end) + tail) <= width) return end;
  }
}
}  // namespace

TEST(fitting_text_matches_measuring_every_length) {
  for (const char* text : {"", "Ta", "Symphony No. 9 in D Minor: IV. Finale", "AVAVAV To. Yo, We. \"Ta\" LT Ty",
                           "Группа крови на рукаве", "夜に駆ける (Racing into the Night) 요아소비"}) {
    for (int width = 0; width <= 320; ++width) {
      CHECK(Body.fit(text, width) == fitByTrying(text, width, ""));
      CHECK(Body.fit(text, width, 0x2026) == fitByTrying(text, width, "…"));
    }
  }
}
