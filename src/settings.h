// SPDX-License-Identifier: GPL-3.0-or-later
// Settings kept by the payload, shared by every device that opens the app.
#pragma once

#include <string>

// On the PS5: a flat JSON object of key/value pairs in
// /data/disk-space-analyzer/settings.json. It is read again on every call and
// rewritten on every change, so deleting it brings back the defaults at once.
// A file that cannot be read or is not valid keeps the values last read.
// On a computer: kept for this run only.

// The whole object, as JSON text, without the private keys (the Remote
// Management password and its sign-in token): every device may read this.
std::string SettingsJson();

// The value saved under `key`, or `def` when there is none or it is not a bool.
bool SettingBool(const std::string& key, bool def);
void SetSetting(const std::string& key, bool value);
// The string saved under `key`, unescaped, or "" when there is none or it is not a string.
std::string SettingString(const std::string& key);
// Takes `key` out, so it is back at its default.
void RemoveSetting(const std::string& key);
// Saves `json` (already valid JSON: true, 1.2, "blue") under `key`.
void SetSettingJson(const std::string& key, const std::string& json);
