// SPDX-License-Identifier: GPL-3.0-or-later
#include "update/payload_manager.h"

#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cctype>
#include <cstdlib>
#include <cstring>

#include "system.h"
#include "update/json.h"
#include "update/version.h"

namespace pldmgr {

const char* const kCatalogId = "ps5-disk-space-analyzer";

namespace {

const int kQuickSec = 10;     // info, status
const int kCatalogSec = 90;   // status with refresh=1 downloads the catalog
const int kUpdateSec = 300;   // update downloads the payload
const size_t kMaxReply = 1 << 20;

struct Reply {
  int status = 0;  // 0: no answer
  std::string body;
};

// One request to the API: "GET", "info". False when Payload Manager did not
// answer (not running, or too slow).
bool Request(const char* method, const std::string& path, int timeout_sec, Reply* r) {
  std::string host = "127.0.0.1", port = "8084";
  if (const char* env = std::getenv("DSA_PLDMGR")) {
    std::string v = env;
    size_t colon = v.rfind(':');
    host = v.substr(0, colon);
    if (colon != std::string::npos) port = v.substr(colon + 1);
  }
  addrinfo hints{}, *res = nullptr;
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) return false;
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    freeaddrinfo(res);
    return false;
  }
  timeval tv{timeout_sec, 0};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  timeval stv{kQuickSec, 0};
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &stv, sizeof stv);
  bool ok = connect(fd, res->ai_addr, res->ai_addrlen) == 0;
  freeaddrinfo(res);
  if (!ok) {
    close(fd);
    return false;
  }
  std::string req = std::string(method) + " /api/v1/" + path + " HTTP/1.1\r\nHost: " + host + ":" + port +
                    "\r\nX-PLDMGR-Request: 1\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
  if (send(fd, req.data(), req.size(), 0) != (ssize_t)req.size()) {
    close(fd);
    return false;
  }
  std::string raw;
  char buf[4096];
  for (;;) {
    ssize_t n = recv(fd, buf, sizeof buf, 0);
    if (n <= 0) break;
    raw.append(buf, (size_t)n);
    if (raw.size() > kMaxReply) break;
  }
  close(fd);

  size_t head_end = raw.find("\r\n\r\n");
  if (raw.compare(0, 5, "HTTP/") != 0 || head_end == std::string::npos) return false;
  size_t sp = raw.find(' ');
  r->status = std::atoi(raw.c_str() + sp + 1);
  std::string head = raw.substr(0, head_end);
  for (char& c : head) c = (char)std::tolower((unsigned char)c);
  std::string body = raw.substr(head_end + 4);
  if (head.find("transfer-encoding: chunked") != std::string::npos) {
    std::string out;
    for (size_t p = 0; p < body.size();) {
      size_t eol = body.find("\r\n", p);
      if (eol == std::string::npos) break;
      size_t len = std::strtoul(body.c_str() + p, nullptr, 16);
      if (!len) break;
      out.append(body, eol + 2, len);
      p = eol + 2 + len + 2;
    }
    body = out;
  }
  r->body = std::move(body);
  return r->status > 0;
}

std::string UrlEncode(const std::string& s) {
  static const char* hex = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : s) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += (char)c;
    } else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 15];
    }
  }
  return out;
}

// What a failed call tells the user.
std::string ErrorText(const Reply& r) {
  std::string code = JsonString(r.body, "error"), msg = JsonString(r.body, "message");
  if (code == "busy") return "Payload Manager is installing something else. Try again in a moment.";
  if (code == "api_disabled") return "Payload Manager's API is turned off. Turn it on in Payload Manager's settings.";
  if (code == "download_failed") return "Payload Manager could not download the update. Is the console online?";
  if (code == "not_installed") return "Payload Manager no longer has this app installed.";
  if (code == "local_slot" || code == "source_removed" || code == "not_in_catalog")
    return "Payload Manager can no longer update this app (" + code + "). Update it in Payload Manager.";
  if (code == "launch_failed") return "Payload Manager could not start the new version.";
  if (!msg.empty()) return "Payload Manager: " + msg;
  return "Payload Manager answered " + std::to_string(r.status);
}

}  // namespace

bool FindCopy(bool refresh, Copy* out, Reach* reach) {
  Reach ignored;
  if (!reach) reach = &ignored;
  *reach = Reach::kDown;
  Reply info;
  if (!Request("GET", "info", kQuickSec, &info)) {
    Log("update: Payload Manager did not answer (not running?), no updates");
    return false;
  }
  if (info.status != 200 || !JsonBool(info.body, "ok")) {
    Log("update: Payload Manager has no API (%d), no updates", info.status);
    *reach = Reach::kNoApi;
    return false;
  }
  // /info answers even with the API off, saying so.
  if (!JsonBool(info.body, "enabled", true)) {
    Log("update: Payload Manager's API is turned off, no updates");
    *reach = Reach::kOff;
    return false;
  }
  Reply st;
  std::string path = std::string("status?id=") + kCatalogId + (refresh ? "&refresh=1" : "");
  if (!Request("GET", path, refresh ? kCatalogSec : kQuickSec, &st) || st.status != 200 || !JsonBool(st.body, "ok")) {
    Log("update: Payload Manager status failed (%d), no updates", st.status);
    return false;
  }
  *reach = Reach::kAnswered;
  // Of the copies it can update, the one with the newest catalog version.
  bool found = false;
  for (const std::string& s : JsonObjects(st.body, "slots")) {
    if (JsonString(s, "kind") != "repo" || !JsonBool(s, "updatable")) continue;
    std::string latest = StripV(JsonString(s, "latest_version"));
    if (found && CompareVersions(latest, out->latest) <= 0) continue;
    out->slot = JsonString(s, "slot");
    out->latest = latest;
    found = !out->slot.empty();
  }
  if (!found) Log("update: Payload Manager did not install this app from a catalog, no updates");
  return found;
}

bool Update(std::string* slot, std::string* version, std::string* err) {
  Reply r;
  Log("update: asking Payload Manager to update %s", slot->c_str());
  if (!Request("POST", "update?slot=" + UrlEncode(*slot), kUpdateSec, &r)) {
    *err = "Payload Manager did not answer. Check in Payload Manager whether the update was installed.";
    return false;
  }
  if (r.status != 200 || !JsonBool(r.body, "ok")) {
    *err = ErrorText(r);
    return false;
  }
  std::string s = JsonString(r.body, "slot");
  if (!s.empty()) *slot = s;
  *version = StripV(JsonString(r.body, "version"));
  Log("update: Payload Manager %s v%s", JsonBool(r.body, "updated") ? "installed" : "already had", version->c_str());
  return true;
}

bool Launch(const std::string& slot, std::string* err) {
  Reply r;
  if (!Request("POST", "launch?slot=" + UrlEncode(slot), kQuickSec * 3, &r)) {
    *err = "Payload Manager did not answer";
    return false;
  }
  if (r.status != 200 || !JsonBool(r.body, "ok")) {
    *err = ErrorText(r);
    return false;
  }
  return true;
}

}  // namespace pldmgr
