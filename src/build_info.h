// SPDX-License-Identifier: GPL-3.0-or-later
// The version and build id of this build (scripts/build_id.py).
#pragma once

// A release: X.Y.Z (make RELEASE=1, the Release workflow). Any other build:
// X.Y.Z-dev+<build id> on CI or X.Y.Z-local+<build id> on a developer's
// machine, the patch after the last release.
const char* AppVersion();

// A release build (AppVersion is X.Y.Z), not a development or test one. Toasts
// only a developer wants (the app started) show in the others only.
bool AppIsRelease();

// 7 hex digits made from the sources this build was made of: the same code gives
// the same id whoever builds it. "unknown" when built outside git.
const char* AppBuildId();

// When a development build was made, UTC ISO 8601 ("2026-12-09T12:11:22Z"); ""
// in a release. The same build id keeps its first time (scripts/build_id.py).
const char* AppBuildTime();
