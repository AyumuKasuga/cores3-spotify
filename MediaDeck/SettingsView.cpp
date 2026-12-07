#include "Ui.h"

#include <algorithm>
#include <cmath>

#include <Preferences.h>

namespace ui {
namespace {
constexpr int MinimumBrightness = 5, DefaultBrightness = 57, MaximumBrightness = 100;
constexpr int BrightnessLeft = 36, BrightnessRight = 284, BrightnessY = 130;
constexpr int BrightnessHitTop = 100, BrightnessHitBottom = 156;
Preferences displayPreferences;
bool brightnessSaveFailed = false;
int savedBrightness = DefaultBrightness;

void applyBrightness() {
  M5.Display.setBrightness((brightness * 255 + 50) / 100);
}

bool setBrightness(int value) {
  if (value == brightness) return false;
  brightness = value;
  applyBrightness();
  return true;
}
}  // namespace

int brightness = DefaultBrightness;
bool adjustingBrightness = false;

void loadSettings() {
  if (displayPreferences.begin("mediadeck-ui", false)) {
    savedBrightness = displayPreferences.getUChar("brightness", DefaultBrightness);
    brightness = std::clamp(savedBrightness, MinimumBrightness, MaximumBrightness);
  }
  applyBrightness();
}

bool slideBrightness(int x) {
  const int width = BrightnessRight - BrightnessLeft;
  const int offset = std::clamp(x - BrightnessLeft, 0, width);
  return setBrightness(MinimumBrightness +
                       (offset * (MaximumBrightness - MinimumBrightness) + width / 2) / width);
}

void saveBrightness() {
  brightnessSaveFailed = brightness != savedBrightness &&
                         displayPreferences.putUChar("brightness", brightness) != sizeof(uint8_t);
  if (!brightnessSaveFailed) savedBrightness = brightness;
}

bool brightnessHit(int x, int y) {
  return x >= 12 && x < 308 && y >= BrightnessHitTop && y < BrightnessHitBottom;
}

void settingsView() {
  canvas.fillSmoothRoundRect(12, 8, 41, 32, 10, Button);
  stroke(35, 18, 30, 24, Ice, 1.1f);
  stroke(30, 24, 35, 30, Ice, 1.1f);
  localHit(0, 0, 60, 48, Local::CloseSettings);
  text("Settings", 66, 12, 228, headline(), White);

  canvas.fillSmoothRoundRect(12, 59, 296, 147, 15, Panel);
  text("Brightness", 27, 73, 180, label(), White);
  right(String(brightness) + "%", 291, 73, label(), Ice);
  const int thumb = BrightnessLeft + (BrightnessRight - BrightnessLeft) *
                    (brightness - MinimumBrightness) / (MaximumBrightness - MinimumBrightness);
  stroke(BrightnessLeft, BrightnessY, BrightnessRight, BrightnessY, Button, 4);
  if (thumb > BrightnessLeft) stroke(BrightnessLeft, BrightnessY, thumb, BrightnessY, Ice, 4);
  canvas.fillSmoothCircle(thumb, BrightnessY, 10, White);
  localHit(12, BrightnessHitTop, 296, BrightnessHitBottom - BrightnessHitTop, Local::BrightnessSlider);

  constexpr const char* names[] = {"Dim", "Default", "Max"};
  constexpr int presets[] = {20, DefaultBrightness, MaximumBrightness};
  for (int i = 0; i < 3; ++i) {
    const int x = 24 + i * 92;
    const bool active = brightness == presets[i];
    canvas.fillSmoothRoundRect(x, 159, 88, 34, 9, active ? Ice : Button);
    center(names[i], x + 44, 168, &fonts::DejaVu12, active ? Base : White);
    localHit(x, 156, 88, 47, Local::BrightnessPreset, presets[i]);
  }
  if (brightnessSaveFailed) center("Brightness could not be saved", 160, 219, &fonts::DejaVu12, Gold);
}

void settingsAction(Local action, int index, int x) {
  if (action == Local::OpenSettings) {
    showingSettings = true;
  } else if (action == Local::CloseSettings) {
    saveBrightness();
    showingSettings = false;
  } else if (action == Local::BrightnessPreset || action == Local::BrightnessSlider) {
    if (action == Local::BrightnessPreset) setBrightness(index);
    else slideBrightness(x);
    saveBrightness();
  }
}

}  // namespace ui
