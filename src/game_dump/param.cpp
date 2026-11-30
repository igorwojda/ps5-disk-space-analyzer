// SPDX-License-Identifier: GPL-3.0-or-later
#include "game_dump/param.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "games.h"

namespace {

void AppendUtf8(std::string& o, uint32_t c) {
  if (c < 0x80) {
    o += (char)c;
  } else if (c < 0x800) {
    o += (char)(0xC0 | (c >> 6));
    o += (char)(0x80 | (c & 0x3F));
  } else if (c < 0x10000) {
    o += (char)(0xE0 | (c >> 12));
    o += (char)(0x80 | ((c >> 6) & 0x3F));
    o += (char)(0x80 | (c & 0x3F));
  } else {
    o += (char)(0xF0 | (c >> 18));
    o += (char)(0x80 | ((c >> 12) & 0x3F));
    o += (char)(0x80 | ((c >> 6) & 0x3F));
    o += (char)(0x80 | (c & 0x3F));
  }
}

bool Hex4(const std::string& s, size_t i, uint32_t* out) {
  if (i + 4 > s.size()) return false;
  uint32_t v = 0;
  for (size_t k = i; k < i + 4; k++) {
    char c = s[k];
    v <<= 4;
    if (c >= '0' && c <= '9') v |= c - '0';
    else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
    else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
    else return false;
  }
  *out = v;
  return true;
}

// The JSON string starting at s[i] (after optional whitespace), unescaped.
std::string JsonString(const std::string& s, size_t i) {
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) i++;
  std::string o;
  if (i >= s.size() || s[i] != '"') return o;
  for (i++; i < s.size() && s[i] != '"'; i++) {
    if (s[i] != '\\') {
      o += s[i];
      continue;
    }
    if (++i >= s.size()) break;
    switch (s[i]) {
      case 'n': o += '\n'; break;
      case 't': o += '\t'; break;
      case 'r': o += '\r'; break;
      case 'b': o += '\b'; break;
      case 'f': o += '\f'; break;
      case 'u': {
        uint32_t c;
        if (!Hex4(s, i + 1, &c)) return o;
        i += 4;
        uint32_t lo;
        if (c >= 0xD800 && c < 0xDC00 && i + 2 < s.size() && s[i + 1] == '\\' && s[i + 2] == 'u' &&
            Hex4(s, i + 3, &lo) && lo >= 0xDC00 && lo < 0xE000) {
          c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
          i += 6;
        }
        AppendUtf8(o, c);
        break;
      }
      default: o += s[i];  // \" \\ \/
    }
  }
  return o;
}

// Position just after `"key":`, searching from `from`, or npos.
size_t FindKey(const std::string& s, const std::string& key, size_t from) {
  std::string q = "\"" + key + "\"";
  for (size_t p = s.find(q, from); p != std::string::npos; p = s.find(q, p + 1)) {
    size_t i = p + q.size();
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) i++;
    if (i < s.size() && s[i] == ':') return i + 1;
  }
  return std::string::npos;
}

std::string Trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
  return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

uint32_t Le32(const std::string& s, size_t i) {
  return (uint32_t)(uint8_t)s[i] | (uint32_t)(uint8_t)s[i + 1] << 8 | (uint32_t)(uint8_t)s[i + 2] << 16 |
         (uint32_t)(uint8_t)s[i + 3] << 24;
}
uint16_t Le16(const std::string& s, size_t i) {
  return (uint16_t)((uint8_t)s[i] | (uint8_t)s[i + 1] << 8);
}

}  // namespace

std::string TitleIdFromContentId(const std::string& content_id) {
  std::string id = content_id.size() >= 16 ? content_id.substr(7, 9) : "";
  return IsTitleId(id) ? id : "";
}

std::string TitleFromParamJson(const std::string& s) {
  size_t lp = FindKey(s, "localizedParameters", 0);
  if (lp != std::string::npos) {
    size_t dl = FindKey(s, "defaultLanguage", lp);
    std::string lang = dl == std::string::npos ? "" : JsonString(s, dl);
    for (const std::string& l : {lang, std::string("en-US")}) {
      if (l.empty()) continue;
      size_t k = FindKey(s, l, lp);
      if (k == std::string::npos) continue;
      size_t t = FindKey(s, "titleName", k);
      std::string title = t == std::string::npos ? "" : Trim(JsonString(s, t));
      if (!title.empty()) return title;
    }
  }
  size_t t = FindKey(s, "titleName", lp == std::string::npos ? 0 : lp);
  return t == std::string::npos ? "" : Trim(JsonString(s, t));
}

std::string AppKindFromParamJson(const std::string& s) {
  size_t d = FindKey(s, "deeplinkUri", 0);
  std::string uri = d == std::string::npos ? "" : Trim(JsonString(s, d));
  for (const char* local : {"http://127.0.0.1", "http://localhost"})
    if (uri.compare(0, std::strlen(local), local) == 0) return "webapp";
  size_t c = FindKey(s, "applicationCategoryType", 0);
  if (c == std::string::npos) return "game";
  return std::strtol(s.c_str() + c, nullptr, 10) != 0 ? "app" : "game";
}

namespace {

// PARAM.SFO: header (magic "\0PSF", version, key table, data table, count),
// then 16-byte entries (key offset u16, format u16, length, max length, data offset).
// The UTF-8 string `key`, or "".
std::string SfoString(const std::string& s, const std::string& key) {
  if (s.size() < 20 || s.compare(0, 4, std::string("\0PSF", 4)) != 0) return "";
  uint32_t keys = Le32(s, 8), data = Le32(s, 12), count = Le32(s, 16);
  std::string want = key + std::string(1, '\0');
  for (uint32_t e = 0; e < count; e++) {
    size_t at = 20 + (size_t)e * 16;
    if (at + 16 > s.size()) break;
    size_t k = (size_t)keys + Le16(s, at);
    if (k >= s.size() || s.compare(k, want.size(), want) != 0) continue;
    if (Le16(s, at + 2) != 0x0204) return "";  // not a UTF-8 string
    size_t off = (size_t)data + Le32(s, at + 12), len = Le32(s, at + 4);
    if (off >= s.size()) return "";
    std::string v = s.substr(off, std::min(len, s.size() - off));
    size_t z = v.find('\0');
    return Trim(z == std::string::npos ? v : v.substr(0, z));
  }
  return "";
}

}  // namespace

std::string TitleFromParamSfo(const std::string& s) { return SfoString(s, "TITLE"); }

std::string TitleIdFromParamSfo(const std::string& s) {
  std::string id = SfoString(s, "TITLE_ID");
  return IsTitleId(id) ? id : TitleIdFromContentId(SfoString(s, "CONTENT_ID"));
}

std::string TitleIdFromParamJson(const std::string& s) {
  size_t t = FindKey(s, "titleId", 0);
  std::string id = t == std::string::npos ? "" : Trim(JsonString(s, t));
  if (IsTitleId(id)) return id;
  size_t c = FindKey(s, "contentId", 0);
  return c == std::string::npos ? "" : TitleIdFromContentId(Trim(JsonString(s, c)));
}
