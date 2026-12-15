// SPDX-License-Identifier: GPL-3.0-or-later
// The only file that includes the generated build_info_values.h: the build id
// changes with every edit, and only this file recompiles for it.
#include "build_info.h"

#include "build_info_values.h"

#include <cstring>

const char* AppVersion() { return APP_VERSION; }

const char* AppBuildId() { return APP_BUILD_ID; }

// A development build's version is X.Y.Z-dev+<build id> (CI) or
// X.Y.Z-local+<build id> (built locally): any prerelease or build metadata.
bool AppIsRelease() { return std::strpbrk(APP_VERSION, "-+") == nullptr; }

const char* AppBuildTime() { return BUILD_TIME; }
