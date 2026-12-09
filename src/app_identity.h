// SPDX-License-Identifier: GPL-3.0-or-later
// The two IDs that tell runs and installs apart in a log (and, later, in
// analytics): the one place that makes and holds them.
#pragma once

#include <cstdint>
#include <string>

// One per install: made on the first start that finds none, saved as
// "appInstallId" in settings.json (/data/disk-space-analyzer/ on the PS5; a
// computer keeps settings for one run only), the same on every later start.
// Deleting the settings makes a new one: that is a new install.
const char* AppInstallId();
// True when this run made the install ID (none saved, or the saved one was not valid).
bool AppInstallIdIsNew();

// One per run: made at start, kept in memory only.
const char* AppLaunchId();

// "appInstallId <id>, appLaunchId <id>" for the start line and a log export's
// header.
std::string AppIdentityLine();

// ---- the parts below are for app_identity.cpp and its test

// A UUID version 8: 48-bit Unix time in milliseconds, then version 8, 12
// random bits, variant 10 and 62 random bits, as 36 lower-case characters
// (0193a5f2-7c41-8d2e-9b4a-3f6e1c2d8a90). The random bits come from the
// system's cryptographic source. "" when that source fails.
std::string MakeUuidV8(uint64_t unix_ms);
// MakeUuidV8 at the current time.
std::string MakeUuidV8();

// True for the format above: 36 lower-case hex characters with hyphens,
// version digit 8, variant digit 8, 9, a or b.
bool IsUuidV8(const std::string& s);

// The saved install ID when it is valid; otherwise a new one, saved. Reads the
// settings on every call (AppInstallId keeps the first answer).
std::string LoadOrMakeInstallId(bool* made);
