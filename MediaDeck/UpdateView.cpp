// The update panel on Settings > Software.
#include "Ui.h"
#include "Updater.h"

namespace ui {
namespace {
uint32_t installConfirmUntil = 0;

void button(const char* name, Local action, bool primary = false) {
  canvas.fillSmoothRoundRect(24, 192, 272, 32, 9, primary ? Ice : Button);
  center(name, 160, 200, &fonts::DejaVu12, primary ? Base : Ice);
  localHit(20, 186, 280, 44, action);
}
}  // namespace

void updateOpened() {
  installConfirmUntil = 0;
  const auto phase = updateStatus().phase;
  if (phase == UpdatePhase::Idle || phase == UpdatePhase::Failed) updateCheck();
}

void updatePanel() {
  const UpdateStatus status = updateStatus();
  canvas.fillSmoothRoundRect(12, 150, 296, 84, 12, Panel);
  const auto line = [](const String& message, uint32_t color) { text(message, 24, 162, 272, &fonts::DejaVu12, color); };
  switch (status.phase) {
    case UpdatePhase::Unavailable:
      line("This build can't update over Wi-Fi.", Muted);
      text("Build it from a GitHub clone to turn updates on.", 24, 184, 272, &fonts::DejaVu9, Dim);
      break;
    case UpdatePhase::Idle:
      line("Updates come from this project's GitHub releases.", Muted);
      button("Check for updates", Local::UpdateCheck);
      break;
    case UpdatePhase::Checking:
      line("Checking for updates...", Muted);
      break;
    case UpdatePhase::UpToDate:
      line("Up to date. The latest release is " + status.latest + ".", Green);
      button("Check again", Local::UpdateCheck);
      break;
    case UpdatePhase::Available: {
      line(status.latest + " is available.", White);
      const bool asking = int32_t(installConfirmUntil - millis()) > 0;
      button(asking ? "Tap again to install and restart" : "Install update", Local::UpdateInstall, true);
      break;
    }
    case UpdatePhase::Downloading: {
      line("Installing " + status.latest + "...", White);
      text("Keep the power connected.", 24, 180, 272, &fonts::DejaVu9, Dim);
      const int width = 248 * status.progress / 100;
      canvas.fillSmoothRoundRect(36, 196, 248, 10, 5, Button);
      if (width > 10) canvas.fillSmoothRoundRect(36, 196, width, 10, 5, Ice);
      center(String(status.progress) + "%", 160, 212, &fonts::DejaVu9, Muted);
      break;
    }
    case UpdatePhase::Restarting:
      line("Installed. Restarting...", Green);
      break;
    case UpdatePhase::Failed:
      line(status.error, Gold);
      button("Try again", status.latest.isEmpty() ? Local::UpdateCheck : Local::UpdateInstall);
      break;
  }
}

void updateAction(Local action) {
  if (action == Local::UpdateCheck) {
    updateCheck();
  } else if (action == Local::UpdateInstall) {
    // Installing restarts the CoreS3, so it takes a second tap.
    if (updateStatus().phase == UpdatePhase::Failed || int32_t(installConfirmUntil - millis()) > 0) {
      installConfirmUntil = 0;
      updateInstall();
    } else {
      installConfirmUntil = millis() + 4000;
    }
  }
}
}  // namespace ui
