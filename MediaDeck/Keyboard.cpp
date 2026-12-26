// The on-screen keyboard shared by Search and Wi-Fi passwords. It follows the layout of a phone
// keyboard: Shift and Delete sit beside the third row. Two symbol pages cover every printable ASCII
// character.
#include "Ui.h"

#include <cstring>

namespace ui {
namespace {
constexpr const char* Letters[] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
constexpr const char* Symbols[] = {"1234567890", "-/:;()$&@\"", ".,?!'"};
constexpr const char* MoreSymbols[] = {"[]{}#%^*+=", "_\\|~<>`", ".,?!'"};
constexpr int KeyTop = 50, KeyHeight = 42, RowPitch = 47, KeyPitch = 31, KeyGap = 3, KeyRadius = 7;
constexpr int SideWidth = 44;

// Touch areas meet halfway between keys, so a tap in a gap still types.
void key(int x, int row, int width, uint32_t color, Local action, int value) {
  const int y = KeyTop + row * RowPitch;
  shape(x, y, width, KeyHeight, KeyRadius, color);
  localHit(x - 2, y - 2, width + KeyGap + 1, RowPitch, action, value, {x, y, width, KeyHeight, KeyRadius});
}

void namedKey(int x, int row, int width, const char* name, uint32_t color, uint32_t ink, Local action, int value = 0) {
  key(x, row, width, color, action, value);
  center(name, x + width / 2, middle(Caption, KeyTop + row * RowPitch + KeyHeight / 2), Caption, ink);
}
}  // namespace

void drawKeyboard(const Keyboard& board, const char* actionLabel, Local press, Local submit, bool actionEnabled) {
  const char* const* rows = !board.numbers ? Letters : board.shift ? MoreSymbols : Symbols;
  for (int row = 0; row < 3; ++row) {
    const int count = strlen(rows[row]);
    // The five punctuation keys use the room that the letters would take.
    const int pitch = count == 5 ? 43 : KeyPitch, width = pitch - KeyGap;
    const int left = (W - count * pitch + KeyGap) / 2;
    for (int i = 0; i < count; ++i) {
      char value = rows[row][i];
      if (!board.numbers && board.shift) value = toupper(value);
      const int x = left + i * pitch;
      key(x, row, width, Button, press, uint8_t(value));
      center(String(value), x + width / 2, middle(Body, KeyTop + row * RowPitch + KeyHeight / 2), Body, White);
    }
  }
  constexpr int sideMiddle = KeyTop + 2 * RowPitch + KeyHeight / 2, right = W - 6 - SideWidth;
  if (board.numbers) {
    namedKey(6, 2, SideWidth, board.shift ? "123" : "#+=", Panel, White, press, KeyShift);
  } else {
    key(6, 2, SideWidth, board.shift ? White : Panel, press, KeyShift);
    icon(board.shift ? Icon::ShiftFilled : Icon::Shift, 6 + SideWidth / 2, sideMiddle, board.shift ? Base : White);
  }
  key(right, 2, SideWidth, Panel, press, KeyDelete);
  icon(Icon::Delete, right + SideWidth / 2, sideMiddle, White);

  namedKey(6, 3, 60, board.numbers ? "ABC" : "123", Panel, White, press, KeyMode);
  namedKey(69, 3, 164, "space", Button, White, press, ' ');
  if (actionEnabled) {
    namedKey(236, 3, 78, actionLabel, Ice, Base, submit);
  } else {
    shape(236, KeyTop + 3 * RowPitch, 78, KeyHeight, KeyRadius, Panel);
    center(actionLabel, 275, middle(Caption, KeyTop + 3 * RowPitch + KeyHeight / 2), Caption, Dim);
  }
}

// Text being typed keeps its end in view, followed by a cursor.
void inputText(const String& value, const String& hint, int x, int y, int width) {
  const int baseline = middle(Body, y);
  if (value.isEmpty()) {
    shape(x, y - 9, 2, 18, 1, Ice);
    text(hint, x + 6, baseline, width - 6, Body, Dim);
    return;
  }
  String shown = value;
  while (textWidth(shown, Body) > width - 5) {
    unsigned first = 1;
    while (first < shown.length() && (uint8_t(shown[first]) & 0xC0) == 0x80) ++first;
    shown.remove(0, first);
  }
  text(shown, x, baseline, width, Body, White);
  shape(x + textWidth(shown, Body) + 2, y - 9, 2, 18, 1, Ice);
}

void pressKey(Keyboard& board, String& text, int code, unsigned maximum) {
  if (code == KeyMode) {
    board.numbers = !board.numbers;
    board.shift = false;
  } else if (code == KeyShift) {
    board.shift = !board.shift;
  } else if (code == KeyDelete) {
    clipLast(text);
  } else if (code >= ' ' && code < 127 && text.length() < maximum) {
    text += char(code);
  }
}
}  // namespace ui
