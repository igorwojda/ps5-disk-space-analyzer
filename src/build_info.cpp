// SPDX-License-Identifier: GPL-3.0-or-later
// The only file that includes the generated build_info_values.h: the build id
// changes with every edit, and only this file recompiles for it.
#include "build_info.h"

#include "build_info_values.h"

const char* AppVersion() { return APP_VERSION; }

const char* AppBuildId() { return APP_BUILD_ID; }
