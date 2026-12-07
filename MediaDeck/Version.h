#pragma once

// The build's version. scripts/firmware and the release workflow set MEDIADECK_VERSION from Git;
// other builds report "dev", which never matches a release.
#ifndef MEDIADECK_VERSION
#define MEDIADECK_VERSION "dev"
#endif
