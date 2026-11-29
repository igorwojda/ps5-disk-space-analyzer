// SPDX-License-Identifier: GPL-3.0-or-later
// Just enough JSON reading for GitHub's release notes and Payload Manager's
// answers: a few flat fields, found by key.
#pragma once

#include <string>
#include <vector>

// Value of the first "key": "..." at or after `from`, unescaped. `at` gets
// where the key starts. Empty when there is none.
std::string JsonString(const std::string& j, const std::string& key, size_t from = 0, size_t* at = nullptr);

// The first "key": true / false; `fallback` when the key is missing.
bool JsonBool(const std::string& j, const std::string& key, bool fallback = false);

// Each {...} of the array under "key", as text (strings inside are skipped
// over, so braces in them do not count).
std::vector<std::string> JsonObjects(const std::string& j, const std::string& key);
