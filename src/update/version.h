// SPDX-License-Identifier: GPL-3.0-or-later
// Version strings of releases ("1.2.0", "v1.2.0-beta3").
#pragma once

#include <string>

// <0, 0, >0 like strcmp. Semver order; prerelease parts compare digit runs
// as numbers, so 1.0.0-beta10 is newer than 1.0.0-beta9.
int CompareVersions(const std::string& a, const std::string& b);

// The version without a leading "v".
std::string StripV(std::string v);
