#pragma once

// Build details. scripts/firmware and the release workflow write BuildInfo.h (ignored by Git) with
// the version from Git and the GitHub repository that updates come from. Builds without it report
// "dev" and can't update over Wi-Fi.
#if __has_include("BuildInfo.h")
#include "BuildInfo.h"
#endif

#ifndef MEDIADECK_VERSION
#define MEDIADECK_VERSION "dev"
#endif

// "owner/repo" on GitHub, or empty to turn off updates over Wi-Fi.
#ifndef MEDIADECK_UPDATE_REPO
#define MEDIADECK_UPDATE_REPO ""
#endif
