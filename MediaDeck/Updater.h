#pragma once

// Updates over Wi-Fi. The CoreS3 only ever downloads: it asks GitHub for the latest release of
// the repository it was built from, and installs it after a tap on the touchscreen. The firmware
// must carry an ECDSA P-256 signature from the release key, whose public half is built in.
#include <Arduino.h>

enum class UpdatePhase { Unavailable, Idle, Checking, UpToDate, Available, Downloading, Restarting, Failed };

struct UpdateStatus {
  UpdatePhase phase = UpdatePhase::Unavailable;
  String latest, error;
  int progress = 0;  // Percent while downloading.
};

void startUpdater();
UpdateStatus updateStatus();
bool updateCheck();
bool updateInstall();
// Confirms a newly installed build once it has run for a while, which cancels the automatic
// rollback. Call it regularly from the display loop.
void updateKeepHealthy();
#ifdef MEDIADECK_DIAGNOSTICS
// Offers a build from a computer on the LAN (USB UPDATEFROM), for testing installs before a release.
void updateOfferLocal(const String& baseUrl);
#endif
