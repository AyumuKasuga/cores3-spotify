// The on-screen keyboard shared by Search and Wi-Fi passwords. Letters have a sticky Shift;
// two symbol pages cover every printable ASCII character.
#include "Ui.h"

#include <cstring>

namespace ui {
namespace {
constexpr const char* Letters[] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
constexpr const char* Symbols[] = {"1234567890", "-/:;()$&@\"", ".,?!'"};
constexpr const char* MoreSymbols[] = {"[]{}#%^*+=", "_\\|~<>`", ".,?!'"};
constexpr int KeyTop = 61, KeyPitch = 31, RowPitch = 42;

void key(int x, int width, const String& name, int value, Local action, bool highlighted = false) {
  canvas.fillSmoothRoundRect(x, 190, width, 43, 7, highlighted ? Ice : Button);
  center(name, x + width / 2, 203, &fonts::DejaVu12, highlighted ? Base : White);
  localHit(x - 2, 189, width + 4, 48, action, value);
}

void shiftArrow(int x, int y, uint32_t color) {
  stroke(x, y - 8, x - 7, y, color, 1.2f);
  stroke(x, y - 8, x + 7, y, color, 1.2f);
  stroke(x - 7, y, x - 3, y, color, 1.2f);
  stroke(x + 7, y, x + 3, y, color, 1.2f);
  stroke(x - 3, y, x - 3, y + 7, color, 1.2f);
  stroke(x + 3, y, x + 3, y + 7, color, 1.2f);
  stroke(x - 3, y + 7, x + 3, y + 7, color, 1.2f);
}
}  // namespace

void drawKeyboard(const Keyboard& board, const char* actionLabel, Local press, Local submit, bool actionEnabled) {
  const char* const* rows = !board.numbers ? Letters : board.shift ? MoreSymbols : Symbols;
  for (int row = 0; row < 3; ++row) {
    const int count = strlen(rows[row]);
    for (int i = 0; i < count; ++i) {
      const int x = (W - count * KeyPitch) / 2 + i * KeyPitch;
      const int y = KeyTop + row * RowPitch;
      char value = rows[row][i];
      if (!board.numbers && board.shift) value = toupper(value);
      canvas.fillSmoothRoundRect(x, y, 29, 38, 6, Button);
      center(String(value), x + 14, y + 9, label(), White);
      localHit(x, y, KeyPitch, RowPitch - 1, press, uint8_t(value));
    }
  }
  key(7, 46, board.numbers ? "ABC" : "123", KeyMode, press);
  if (board.numbers) {
    key(57, 42, board.shift ? "123" : "#+=", KeyShift, press);
  } else {
    canvas.fillSmoothRoundRect(57, 190, 42, 43, 7, board.shift ? Ice : Button);
    shiftArrow(78, 210, board.shift ? Base : White);
    localHit(55, 189, 46, 48, press, KeyShift);
  }
  key(103, 88, "Space", ' ', press);
  key(195, 52, "Delete", KeyDelete, press);
  canvas.fillSmoothRoundRect(251, 190, 62, 43, 7, actionEnabled ? Ice : Panel);
  center(actionLabel, 282, 203, &fonts::DejaVu12, actionEnabled ? Base : Dim);
  if (actionEnabled) localHit(249, 189, 71, 48, submit);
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
