// SPDX-License-Identifier: GPL-3.0-or-later
#include "settings.h"

#include <sys/stat.h>

#include <cerrno>
#include <cstdio>
#include <map>
#include <mutex>

#include "system.h"
#include "update/json.h"

namespace {

#if defined(__PROSPERO__)
const char* const kDir = "/data/disk-space-analyzer";
const char* const kFile = "/data/disk-space-analyzer/settings.json";
const char* const kTmp = "/data/disk-space-analyzer/settings.json.tmp";
#else
const char* const kDir = nullptr;
const char* const kFile = nullptr;  // computer: for this run only
const char* const kTmp = nullptr;
#endif

// Kept in the file, never sent to a page by SettingsJson().
bool IsPrivate(const std::string& key) { return key == "password" || key == "passwordToken"; }

std::mutex g_mu;
// key -> the value as JSON text (true, 12, "text"), written back as it was read.
std::map<std::string, std::string> g_values;

void SkipSpace(const std::string& s, size_t& i) {
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++;
}

// A JSON string starting at s[i] ('"'), as written, quotes included.
bool ReadString(const std::string& s, size_t& i, std::string& out) {
  size_t start = i++;
  while (i < s.size() && s[i] != '"') i += s[i] == '\\' ? 2 : 1;
  if (i >= s.size()) return false;
  out = s.substr(start, ++i - start);
  return true;
}

// Reads {"key": value, ...}. Values are strings, numbers, true, false or null.
bool Parse(const std::string& s, std::map<std::string, std::string>& out) {
  size_t i = 0;
  SkipSpace(s, i);
  if (i >= s.size() || s[i++] != '{') return false;
  SkipSpace(s, i);
  if (i < s.size() && s[i] == '}') return true;
  while (i < s.size()) {
    std::string key, value;
    if (s[i] != '"' || !ReadString(s, i, key)) return false;
    SkipSpace(s, i);
    if (i >= s.size() || s[i++] != ':') return false;
    SkipSpace(s, i);
    if (i < s.size() && s[i] == '"') {
      if (!ReadString(s, i, value)) return false;
    } else {
      size_t start = i;
      while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ' ' && s[i] != '\n' && s[i] != '\r' &&
             s[i] != '\t')
        i++;
      value = s.substr(start, i - start);
      if (value.empty()) return false;
    }
    out[key.substr(1, key.size() - 2)] = value;
    SkipSpace(s, i);
    if (i >= s.size()) return false;
    if (s[i] == '}') return true;
    if (s[i++] != ',') return false;
    SkipSpace(s, i);
  }
  return false;
}

// Writes a new file next to the old one, then swaps it in, so a crash never leaves half a file.
// Caller holds g_mu.
void Save() {
  if (!kFile) return;
  // The first write can come before LogOpen made the folder (the install ID, at start).
  mkdir(kDir, 0755);
  FILE* f = std::fopen(kTmp, "w");
  if (!f) {
    Log("settings: cannot write %s", kTmp);
    return;
  }
  std::fputs("{", f);
  bool first = true;
  for (const auto& kv : g_values) {
    std::fprintf(f, "%s\n  \"%s\": %s", first ? "" : ",", kv.first.c_str(), kv.second.c_str());
    first = false;
  }
  std::fputs(g_values.empty() ? "}\n" : "\n}\n", f);
  bool ok = std::fflush(f) == 0;
  ok = std::fclose(f) == 0 && ok;
  if (!ok || std::rename(kTmp, kFile) != 0) {
    Log("settings: cannot save %s", kFile);
    std::remove(kTmp);
  }
}

// Reads the file into g_values. Only a missing file means every setting is at its default:
// a file that cannot be read or is not valid leaves g_values at the last good read, so a
// passing fault (no free file handle, a half-edited file) never turns the Remote Management
// password off and the next save never wipes the other settings.
// Caller holds g_mu.
void Load() {
  if (!kFile) return;  // computer: g_values is all there is
  FILE* f = std::fopen(kFile, "rb");
  if (!f) {
    if (errno == ENOENT) {
      g_values.clear();
    } else {
      Log("settings: cannot read %s (errno %d), keeping the last values", kFile, errno);
    }
    return;
  }
  std::string text;
  char buf[4096];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
  bool read_ok = !std::ferror(f);
  std::fclose(f);
  std::map<std::string, std::string> values;
  if (!read_ok || !Parse(text, values)) {
    Log("settings: %s is not valid, keeping the last values", kFile);
    return;
  }
  g_values = std::move(values);
}

}  // namespace

std::string SettingsJson() {
  std::lock_guard<std::mutex> lock(g_mu);
  Load();
  std::string o = "{";
  for (const auto& kv : g_values)
    if (!IsPrivate(kv.first)) o += (o.size() > 1 ? ",\"" : "\"") + kv.first + "\":" + kv.second;
  return o + "}";
}

bool SettingBool(const std::string& key, bool def) {
  std::lock_guard<std::mutex> lock(g_mu);
  Load();
  auto it = g_values.find(key);
  if (it == g_values.end()) return def;
  if (it->second == "true") return true;
  if (it->second == "false") return false;
  return def;
}

std::string SettingString(const std::string& key) {
  std::lock_guard<std::mutex> lock(g_mu);
  Load();
  auto it = g_values.find(key);
  if (it == g_values.end() || it->second.empty() || it->second[0] != '"') return "";
  return JsonString("{\"v\":" + it->second + "}", "v");
}

void RemoveSetting(const std::string& key) {
  std::lock_guard<std::mutex> lock(g_mu);
  Load();
  if (g_values.erase(key)) Save();
}

void SetSettingJson(const std::string& key, const std::string& json) {
  std::lock_guard<std::mutex> lock(g_mu);
  Load();  // keeps edits made to the file by hand
  g_values[key] = json;
  Save();
}

void SetSetting(const std::string& key, bool value) { SetSettingJson(key, value ? "true" : "false"); }
