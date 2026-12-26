// The update panel on Settings > Software.
#include "Ui.h"
#include "Updater.h"

namespace ui {
namespace {
uint32_t installConfirmUntil = 0;

void updateButton(const char* name, Local action, bool primary = false) {
  button(26, 184, 268, 40, name, primary ? Ice : Button, primary ? Base : White, action);
}
}  // namespace

void updateOpened() {
  installConfirmUntil = 0;
  const auto phase = updateStatus().phase;
  if (phase == UpdatePhase::Idle || phase == UpdatePhase::Failed) updateCheck();
}

void updatePanel() {
  const UpdateStatus status = updateStatus();
  card(Margin, 138, 296, 96);
  const auto line = [](const String& message, uint32_t color) { text(message, 26, 165, 268, Caption, color); };
  const auto detail = [](const String& message) { text(message, 26, 186, 268, Caption, Dim); };
  switch (status.phase) {
    case UpdatePhase::Unavailable:
      line("This build can't update over Wi-Fi", Muted);
      detail("Build from a GitHub clone to turn updates on");
      break;
    case UpdatePhase::Idle:
      line("Updates come from GitHub releases", Muted);
      updateButton("Check for updates", Local::UpdateCheck);
      break;
    case UpdatePhase::Checking:
      line("Checking for updates", Muted);
      break;
    case UpdatePhase::UpToDate:
      line("Up to date. Latest release: " + status.latest, Green);
      updateButton("Check again", Local::UpdateCheck);
      break;
    case UpdatePhase::Available: {
      line(status.latest + " is available", White);
      const bool asking = int32_t(installConfirmUntil - millis()) > 0;
      updateButton(asking ? "Tap again to install" : "Install update", Local::UpdateInstall, true);
      break;
    }
    case UpdatePhase::Downloading:
      line("Installing " + status.latest, White);
      right(String(status.progress) + "%", 294, 165, Caption, Muted);
      progressBar(26, 184, 268, status.progress / 100.0f, 6, Ice);
      text("Keep the power connected", 26, 212, 268, Caption, Dim);
      break;
    case UpdatePhase::Restarting:
      line("Installed. Restarting", Green);
      break;
    case UpdatePhase::Failed:
      line(status.error, Gold);
      updateButton("Try again", status.latest.isEmpty() ? Local::UpdateCheck : Local::UpdateInstall);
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
