// SPDX-License-Identifier: GPL-3.0-or-later
#include "update/json.h"

#include <cstdlib>

namespace {

// Position of the value of "key" (after the colon), or npos.
size_t ValueAt(const std::string& j, const std::string& key, size_t from, size_t* key_at) {
  std::string k = "\"" + key + "\"";
  for (size_t p = j.find(k, from); p != std::string::npos; p = j.find(k, p + 1)) {
    size_t q = j.find_first_not_of(" \t\r\n", p + k.size());
    if (q == std::string::npos || j[q] != ':') continue;
    q = j.find_first_not_of(" \t\r\n", q + 1);
    if (q == std::string::npos) return q;
    if (key_at) *key_at = p;
    return q;
  }
  return std::string::npos;
}

void AppendUtf8(std::string& out, unsigned cp) {
  if (cp < 0x80) {
    out += (char)cp;
  } else if (cp < 0x800) {
    out += (char)(0xC0 | (cp >> 6));
    out += (char)(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += (char)(0xE0 | (cp >> 12));
    out += (char)(0x80 | ((cp >> 6) & 0x3F));
    out += (char)(0x80 | (cp & 0x3F));
  } else {
    out += (char)(0xF0 | (cp >> 18));
    out += (char)(0x80 | ((cp >> 12) & 0x3F));
    out += (char)(0x80 | ((cp >> 6) & 0x3F));
    out += (char)(0x80 | (cp & 0x3F));
  }
}

}  // namespace

std::string JsonString(const std::string& j, const std::string& key, size_t from, size_t* at) {
  size_t search = from;
  for (;;) {
    size_t key_at = 0;
    size_t q = ValueAt(j, key, search, &key_at);
    if (q == std::string::npos) return "";
    if (j[q] != '"') {  // not a string: look for the next one
      search = key_at + 1;
      continue;
    }
    std::string out;
    for (size_t i = q + 1; i < j.size(); i++) {
      if (j[i] == '"') {
        if (at) *at = key_at;
        return out;
      }
      if (j[i] == '\\' && i + 1 < j.size()) {
        char e = j[++i];
        if (e == 'u' && i + 4 < j.size()) {
          unsigned cp = (unsigned)std::strtoul(j.substr(i + 1, 4).c_str(), nullptr, 16);
          i += 4;
          // A pair of \u escapes for one character past U+FFFF.
          if (cp >= 0xD800 && cp < 0xDC00 && i + 6 < j.size() && j[i + 1] == '\\' && j[i + 2] == 'u') {
            unsigned lo = (unsigned)std::strtoul(j.substr(i + 3, 4).c_str(), nullptr, 16);
            if (lo >= 0xDC00 && lo < 0xE000) {
              cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
              i += 6;
            }
          }
          AppendUtf8(out, cp);
        } else {
          out += e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e == 'b' ? '\b' : e == 'f' ? '\f' : e;  // \", \\, \/
        }
      } else {
        out += j[i];
      }
    }
    return "";
  }
}

bool JsonBool(const std::string& j, const std::string& key, bool fallback) {
  size_t q = ValueAt(j, key, 0, nullptr);
  if (q == std::string::npos) return fallback;
  if (j.compare(q, 4, "true") == 0) return true;
  if (j.compare(q, 5, "false") == 0) return false;
  return fallback;
}

std::vector<std::string> JsonObjects(const std::string& j, const std::string& key) {
  std::vector<std::string> out;
  size_t q = ValueAt(j, key, 0, nullptr);
  if (q == std::string::npos || j[q] != '[') return out;
  int depth = 0;  // inside the array: 0 between objects
  size_t start = 0;
  for (size_t i = q + 1; i < j.size(); i++) {
    char c = j[i];
    if (c == '"') {
      for (i++; i < j.size() && j[i] != '"'; i++)
        if (j[i] == '\\') i++;
    } else if (c == '{' || c == '[') {
      if (depth++ == 0) start = i;
    } else if (c == '}' || c == ']') {
      if (depth == 0) break;  // the array's own ]
      if (--depth == 0) out.push_back(j.substr(start, i + 1 - start));
    }
  }
  return out;
}
