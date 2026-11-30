// SPDX-License-Identifier: GPL-3.0-or-later
#include "password.h"

#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <mutex>

#include "settings.h"

namespace {

const char* const kCookie = "dsa_session";
// Browsers keep a cookie at most 400 days (Chrome cuts longer ones to that).
const int kCookieDays = 400;

std::mutex g_guess_mu;  // one wrong guess at a time

// 128 random bits as hex.
std::string NewToken() {
  unsigned char b[16];
  arc4random_buf(b, sizeof b);
  std::string o;
  char h[3];
  for (unsigned char c : b) {
    std::snprintf(h, sizeof h, "%02x", c);
    o += h;
  }
  return o;
}

// Compares in the same time wherever the first difference is.
bool SameText(const std::string& a, const std::string& b) {
  unsigned char d = a.size() == b.size() ? 0 : 1;
  for (size_t i = 0; i < a.size(); i++) d |= (unsigned char)(a[i] ^ (i < b.size() ? b[i] : 0));
  return d == 0;
}

// The value of cookie `name` in a Cookie header ("a=1; b=2").
std::string CookieValue(const std::string& header, const std::string& name) {
  for (size_t p = 0; p < header.size();) {
    size_t end = header.find(';', p);
    if (end == std::string::npos) end = header.size();
    size_t s = header.find_first_not_of(' ', p);
    if (s < end && header.compare(s, name.size() + 1, name + "=") == 0)
      return header.substr(s + name.size() + 1, end - s - name.size() - 1);
    p = end + 1;
  }
  return "";
}

std::string JsonText(const std::string& s) {
  std::string o = "\"";
  for (char c : s) {
    if (c == '"' || c == '\\') o += '\\';
    o += c;
  }
  return o + "\"";
}

}  // namespace

std::string WebPassword() { return SettingString("password"); }

bool SetWebPassword(const std::string& pw) {
  if (pw.size() > kMaxPassword) return false;
  for (unsigned char c : pw)
    if (c < 0x20 || c == 0x7f) return false;
  if (pw.empty()) {
    RemoveSetting("password");
    RemoveSetting("passwordToken");
    return true;
  }
  if (pw == WebPassword()) return true;  // the same one: every device stays signed in
  SetSettingJson("passwordToken", JsonText(NewToken()));
  SetSettingJson("password", JsonText(pw));
  return true;
}

bool SignedIn(const Request& req) {
  std::string token = SettingString("passwordToken");
  auto it = req.headers.find("cookie");
  return !token.empty() && it != req.headers.end() && SameText(CookieValue(it->second, kCookie), token);
}

bool CheckWebPassword(const std::string& pw) {
  std::string want = WebPassword();
  if (!want.empty() && SameText(pw, want)) return true;
  std::lock_guard<std::mutex> lock(g_guess_mu);
  sleep(1);
  return false;
}

std::string SignInCookie() {
  return std::string("Set-Cookie: ") + kCookie + "=" + SettingString("passwordToken") +
         "; Max-Age=" + std::to_string(kCookieDays * 86400) + "; Path=/; HttpOnly; SameSite=Strict\r\n";
}

std::string SignOutCookie() {
  return std::string("Set-Cookie: ") + kCookie + "=; Max-Age=0; Path=/; HttpOnly; SameSite=Strict\r\n";
}
