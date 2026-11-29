// SPDX-License-Identifier: GPL-3.0-or-later
#include "update.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <vector>

#include <curl/curl.h>

#include "http.h"
#include "system.h"

#define UPDATE_REPO "igorwojda/ps5-disk-space-analyzer"
static const char* const kLatestUrl = "https://api.github.com/repos/" UPDATE_REPO "/releases/latest";
// Newest releases first, for the notes of each version since this one.
static const char* const kListUrl = "https://api.github.com/repos/" UPDATE_REPO "/releases?per_page=30";
// This copy's own release, for the checksum of the file it came from.
static const char* const kCurrentUrl = "https://api.github.com/repos/" UPDATE_REPO "/releases/tags/v" APP_VERSION;
static const size_t kMaxNotes = 10;          // versions shown in the update dialog
// Only release files of this project are ever downloaded.
static const char* const kDownloadPrefix = "https://github.com/" UPDATE_REPO "/releases/download/";
static const char* const kAgent = "disk-space-analyzer/" APP_VERSION;

static const time_t kRecheckSec = 60 * 60;    // after a check that worked
static const time_t kRetrySec = 5 * 60;       // after one that failed
// Asked checks (app opened or brought back) wait this long after the last
// one, which keeps us under GitHub's 60 requests an hour.
static const time_t kMinGapSec = 60;
static const size_t kMaxDownload = 64 << 20;  // a payload is ~2 MB
// Where loaders keep payloads they start at boot. Copies of an older release
// found there are replaced by the update, so the new version is the one
// started after a restart.
// Payload Manager (itsPLK): /data/pldmgr/payloads/{repo,local}/<slot>/<file>,
// each slot with a meta.json naming the file, its version and checksum, and
// /data/pldmgr/autoload.txt listing slots to start. DSA_PAYLOADS=dir overrides
// the payloads folder (its autoload.txt is then the one beside it).
static const char* const kPayloadsDir = "/data/pldmgr/payloads";
static const int kMaxDepth = 4;  // folders below kPayloadsDir searched
// Autoloader and etaHEN folders: a file each, started by its name, so a copy
// there keeps its name. Each /mnt/<drive> is also searched, and its own
// ps5_autoloader folder.
static const char* const kBootDirs[] = {"/data/ps5_autoloader", "/data/etaHEN/payloads"};

// ---------------------------------------------------------------- versions

namespace {

// Digit runs compare as numbers, everything else byte by byte.
int NaturalCompare(const std::string& a, const std::string& b) {
  size_t i = 0, j = 0;
  while (i < a.size() && j < b.size()) {
    if (isdigit((unsigned char)a[i]) && isdigit((unsigned char)b[j])) {
      size_t ie = i, je = j;
      while (ie < a.size() && isdigit((unsigned char)a[ie])) ie++;
      while (je < b.size() && isdigit((unsigned char)b[je])) je++;
      std::string x = a.substr(i, ie - i), y = b.substr(j, je - j);
      x.erase(0, std::min(x.find_first_not_of('0'), x.size()));
      y.erase(0, std::min(y.find_first_not_of('0'), y.size()));
      if (x.size() != y.size()) return x.size() < y.size() ? -1 : 1;
      if (int c = x.compare(y)) return c < 0 ? -1 : 1;
      i = ie;
      j = je;
    } else {
      if (a[i] != b[j]) return (unsigned char)a[i] < (unsigned char)b[j] ? -1 : 1;
      i++;
      j++;
    }
  }
  if (i < a.size()) return 1;
  if (j < b.size()) return -1;
  return 0;
}

std::vector<std::string> Split(const std::string& s, char sep) {
  std::vector<std::string> out;
  size_t pos = 0;
  for (;;) {
    size_t at = s.find(sep, pos);
    out.push_back(s.substr(pos, at == std::string::npos ? std::string::npos : at - pos));
    if (at == std::string::npos) break;
    pos = at + 1;
  }
  return out;
}

bool AllDigits(const std::string& s) {
  if (s.empty()) return false;
  for (char c : s)
    if (!isdigit((unsigned char)c)) return false;
  return true;
}

std::string StripV(std::string v) {
  if (!v.empty() && (v[0] == 'v' || v[0] == 'V')) v.erase(0, 1);
  return v;
}

}  // namespace

int CompareVersions(const std::string& a_in, const std::string& b_in) {
  std::string a = StripV(a_in), b = StripV(b_in);
  a = a.substr(0, a.find('+'));  // build metadata does not count
  b = b.substr(0, b.find('+'));
  size_t ad = a.find('-'), bd = b.find('-');
  std::string acore = a.substr(0, ad), bcore = b.substr(0, bd);
  std::string apre = ad == std::string::npos ? "" : a.substr(ad + 1);
  std::string bpre = bd == std::string::npos ? "" : b.substr(bd + 1);

  auto ac = Split(acore, '.'), bc = Split(bcore, '.');
  for (size_t i = 0; i < 3; i++) {
    unsigned long x = i < ac.size() ? std::strtoul(ac[i].c_str(), nullptr, 10) : 0;
    unsigned long y = i < bc.size() ? std::strtoul(bc[i].c_str(), nullptr, 10) : 0;
    if (x != y) return x < y ? -1 : 1;
  }
  // A release is newer than any of its prereleases.
  if (apre.empty() || bpre.empty()) return apre.empty() == bpre.empty() ? 0 : apre.empty() ? 1 : -1;
  auto ap = Split(apre, '.'), bp = Split(bpre, '.');
  for (size_t i = 0; i < ap.size() && i < bp.size(); i++) {
    bool an = AllDigits(ap[i]), bn = AllDigits(bp[i]);
    if (an != bn) return an ? -1 : 1;  // numeric identifiers sort first
    if (int c = NaturalCompare(ap[i], bp[i])) return c;
  }
  if (ap.size() != bp.size()) return ap.size() < bp.size() ? -1 : 1;
  return 0;
}

// ---------------------------------------------------------------- SHA-256

namespace {

// SHA-256 (FIPS 180-4), to compare files with the checksums GitHub lists
// for release files. Built in: the desktop build has no OpenSSL.
const uint32_t kK[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

inline uint32_t Rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

void ShaBlock(uint32_t h[8], const unsigned char* p) {
  uint32_t w[64];
  for (int i = 0; i < 16; i++)
    w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
  for (int i = 16; i < 64; i++) {
    uint32_t s0 = Rotr(w[i - 15], 7) ^ Rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
    uint32_t s1 = Rotr(w[i - 2], 17) ^ Rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t v[8];
  std::memcpy(v, h, sizeof v);
  for (int i = 0; i < 64; i++) {
    uint32_t e = v[4], a = v[0];
    uint32_t t1 = v[7] + (Rotr(e, 6) ^ Rotr(e, 11) ^ Rotr(e, 25)) + ((e & v[5]) ^ (~e & v[6])) + kK[i] + w[i];
    uint32_t t2 = (Rotr(a, 2) ^ Rotr(a, 13) ^ Rotr(a, 22)) + ((a & v[1]) ^ (a & v[2]) ^ (v[1] & v[2]));
    std::memmove(v + 1, v, 7 * sizeof v[0]);
    v[4] += t1;
    v[0] = t1 + t2;
  }
  for (int i = 0; i < 8; i++) h[i] += v[i];
}

// Lowercase hex, as GitHub writes it.
std::string Sha256Hex(const std::string& data) {
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  const unsigned char* p = (const unsigned char*)data.data();
  size_t n = data.size(), i = 0;
  for (; i + 64 <= n; i += 64) ShaBlock(h, p + i);
  unsigned char tail[128] = {0};
  size_t rest = n - i;
  std::memcpy(tail, p + i, rest);
  tail[rest] = 0x80;
  size_t len = rest + 1 + 8 <= 64 ? 64 : 128;
  uint64_t bits = (uint64_t)n * 8;
  for (int k = 0; k < 8; k++) tail[len - 1 - k] = (unsigned char)(bits >> (8 * k));
  ShaBlock(h, tail);
  if (len == 128) ShaBlock(h, tail + 64);
  char out[65];
  for (int k = 0; k < 8; k++) std::snprintf(out + 8 * k, 9, "%08x", h[k]);
  return out;
}

}  // namespace

// ---------------------------------------------------------------- HTTPS GET

namespace {

struct Fetch {
  std::string body;
  std::atomic<uint64_t>* got = nullptr;  // bytes so far, for progress
  std::string error;
};

#if defined(__PROSPERO__)
// The console's own TLS (libSceSsl) refuses payloads, so libcurl with
// OpenSSL does it, checking GitHub's certificate against Mozilla's CA list
// built in (the toolchain's ca-bundle.crt).
extern "C" const unsigned char ca_bundle[];
extern "C" const size_t ca_bundle_len;
#endif

size_t OnData(char* data, size_t size, size_t n, void* user) {
  auto* f = (Fetch*)user;
  f->body.append(data, size * n);
  if (f->got) *f->got = f->body.size();
  return f->body.size() > kMaxDownload ? 0 : size * n;  // 0 aborts
}

bool Get(const std::string& url, Fetch* f) {
  static std::once_flag once;
  std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
  CURL* c = curl_easy_init();
  if (!c) {
    f->error = "could not start the download";
    return false;
  }
  curl_easy_setopt(c, CURLOPT_URL, url.c_str());
  curl_easy_setopt(c, CURLOPT_USERAGENT, kAgent);
  curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);  // github.com sends files on to its download host
  curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
  curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
  curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
  curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
  curl_easy_setopt(c, CURLOPT_TIMEOUT, 300L);
  curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);  // we run on our own thread
  curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, OnData);
  curl_easy_setopt(c, CURLOPT_WRITEDATA, f);
#if defined(__PROSPERO__)
  curl_blob ca{(void*)ca_bundle, ca_bundle_len, CURL_BLOB_NOCOPY};
  curl_easy_setopt(c, CURLOPT_CAINFO_BLOB, &ca);
#endif
  CURLcode rc = curl_easy_perform(c);
  long status = 0;
  curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
  curl_easy_cleanup(c);
  if (f->body.size() > kMaxDownload) f->error = "file too big";
  else if (rc != CURLE_OK) f->error = curl_easy_strerror(rc);
  else if (status != 200) f->error = "HTTP " + std::to_string(status);
  return f->error.empty();
}

// ---------------------------------------------------------------- release JSON

// Value of the first "key": "..." at or after `from`. Enough for GitHub's
// release JSON: no nesting is needed, only a few string fields.
std::string JsonString(const std::string& j, const std::string& key, size_t from = 0, size_t* at = nullptr) {
  std::string k = "\"" + key + "\"";
  for (size_t p = j.find(k, from); p != std::string::npos; p = j.find(k, p + 1)) {
    size_t q = j.find_first_not_of(" \t\r\n", p + k.size());
    if (q == std::string::npos || j[q] != ':') continue;
    q = j.find_first_not_of(" \t\r\n", q + 1);
    if (q == std::string::npos || j[q] != '"') continue;
    std::string out;
    for (size_t i = q + 1; i < j.size(); i++) {
      if (j[i] == '"') {
        if (at) *at = p;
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
        } else {
          out += e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e == 'b' ? '\b' : e == 'f' ? '\f' : e;  // \", \\, \/
        }
      } else {
        out += j[i];
      }
    }
    return "";
  }
  return "";
}

// Last "key": number before `before`.
uint64_t JsonNumberBefore(const std::string& j, const std::string& key, size_t before) {
  std::string k = "\"" + key + "\"";
  size_t p = j.rfind(k, before);
  if (p == std::string::npos) return 0;
  size_t q = j.find_first_not_of(" \t\r\n:", p + k.size());
  return q == std::string::npos ? 0 : std::strtoull(j.c_str() + q, nullptr, 10);
}

// ---------------------------------------------------------------- state

struct State {
  std::mutex mu;
  // idle (never checked), none, available, error, downloading, installing,
  // restarting, failed. A check runs beside it (`checking`), so a known
  // update stays installable while the next check runs.
  std::string state = "idle";
  bool checking = false;
  time_t checked = 0;
  std::string latest, url;
  uint64_t size = 0;
  std::string digest;  // SHA-256 of the .elf at `url`, empty when GitHub has none
  std::atomic<uint64_t> got{0};
  std::string error;
  std::vector<ReleaseNote> notes;  // versions after this one, up to `notes_for`
  std::string notes_for;           // the latest version the notes were read for
};
State g;

bool Spawn(void* (*fn)(void*)) {
  pthread_t t;
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
  pthread_attr_setstacksize(&attr, 1024 * 1024);
  bool ok = pthread_create(&t, &attr, fn, nullptr) == 0;
  pthread_attr_destroy(&attr);
  return ok;
}

// A release and its .elf, read from GitHub.
struct Release {
  std::string latest, url;
  uint64_t size = 0;
  std::string digest;  // SHA-256 of the .elf (hex), empty when GitHub has none
};

// One release's JSON: its tag and its .elf.
void ParseRelease(const std::string& j, Release* r) {
  r->latest = StripV(JsonString(j, "tag_name"));
  size_t at = 0;
  for (size_t from = 0;; from = at + 1) {
    std::string u = JsonString(j, "browser_download_url", from, &at);
    if (u.empty()) break;
    if (u.size() > 4 && u.compare(u.size() - 4, 4, ".elf") == 0) {
      r->url = u;
      r->size = JsonNumberBefore(j, "size", at);
      // An asset's "digest" comes before its "browser_download_url", after
      // the previous asset's. It is null for files uploaded before GitHub
      // kept checksums: then the next asset's must not be taken.
      size_t dat = std::string::npos;
      std::string d = JsonString(j, "digest", from, &dat);
      if (dat < at && d.compare(0, 7, "sha256:") == 0) r->digest = d.substr(7);
      break;
    }
  }
}

bool FetchRelease(const char* api_url, Release* r, std::string* err) {
  Fetch f;
  if (!Get(api_url, &f)) {
    *err = f.error;
    return false;
  }
  ParseRelease(f.body, r);
  if (r->latest.empty()) {
    *err = "no release found";
    return false;
  }
  return true;
}

// The releases in GitHub's list, newest first: each one's fields, its assets
// and "body" included, come after its "tag_name" and before the next one's.
std::vector<std::string> SplitReleases(const std::string& j) {
  std::vector<size_t> tags;
  for (size_t p = j.find("\"tag_name\""); p != std::string::npos; p = j.find("\"tag_name\"", p + 1)) tags.push_back(p);
  std::vector<std::string> out;
  for (size_t i = 0; i < tags.size(); i++) {
    size_t end = i + 1 < tags.size() ? tags[i + 1] : j.size();
    out.push_back(j.substr(tags[i], end - tags[i]));
  }
  return out;
}

// Releases older than `newer` whose .elf has a checksum on GitHub.
bool FetchOlder(const std::string& newer, std::vector<Release>* out, std::string* err) {
  Fetch f;
  if (!Get(kListUrl, &f)) {
    *err = f.error;
    return false;
  }
  for (const std::string& one : SplitReleases(f.body)) {
    Release r;
    ParseRelease(one, &r);
    if (!r.latest.empty() && CompareVersions(r.latest, newer) < 0 && !r.digest.empty() && r.size)
      out->push_back(r);
  }
  return true;
}

bool FetchLatest(Release* r, std::string* err) { return FetchRelease(kLatestUrl, r, err); }

// The notes of every release after this copy, up to `latest`, newest first.
bool FetchNotes(const std::string& latest, std::vector<ReleaseNote>* out, std::string* err) {
  Fetch f;
  if (!Get(kListUrl, &f)) {
    *err = f.error;
    return false;
  }
  for (const std::string& one : SplitReleases(f.body)) {
    if (out->size() >= kMaxNotes) break;
    std::string v = StripV(JsonString(one, "tag_name"));
    if (CompareVersions(v, APP_VERSION) <= 0 || CompareVersions(v, latest) > 0) continue;
    std::string body = JsonString(one, "body");
    body.erase(std::remove(body.begin(), body.end(), '\r'), body.end());
    out->push_back({v, body});
  }
  std::sort(out->begin(), out->end(),
            [](const ReleaseNote& a, const ReleaseNote& b) { return CompareVersions(a.version, b.version) > 0; });
  return true;
}

// Newer than this copy, with an .elf of this project to install.
bool Installable(const Release& r) {
  if (CompareVersions(r.latest, APP_VERSION) <= 0) return false;
  if (r.url.compare(0, std::strlen(kDownloadPrefix), kDownloadPrefix) != 0) {
    Log("update %s has no .elf file to install (%s)", r.latest.c_str(), r.url.c_str());
    return false;
  }
  return true;
}

void* CheckThread(void*) {
  Release r;
  std::string err;
  bool ok = FetchLatest(&r, &err);
  bool newer = ok && Installable(r);

  // What changed since this copy: read once for each newer version found.
  // Without them the update is still shown, and the next check tries again.
  if (newer) {
    bool known;
    {
      std::lock_guard<std::mutex> lock(g.mu);
      known = g.notes_for == r.latest;
    }
    std::vector<ReleaseNote> notes;
    std::string nerr;
    if (!known && FetchNotes(r.latest, &notes, &nerr)) {
      std::lock_guard<std::mutex> lock(g.mu);
      g.notes = std::move(notes);
      g.notes_for = r.latest;
    } else if (!known) {
      Log("update notes: %s", nerr.c_str());
    }
  }

  std::lock_guard<std::mutex> lock(g.mu);
  g.checking = false;
  g.checked = std::time(nullptr);
  // An install started meanwhile owns the state now.
  bool busy = g.state == "downloading" || g.state == "installing" || g.state == "restarting";
  if (!ok) {
    Log("update check failed: %s", err.c_str());
    // A failed check does not hide an update already found.
    if (!busy && g.state != "available") {
      g.state = "error";
      g.error = err;
    }
    return nullptr;
  }
  Log("update check: latest %s, running %s%s", r.latest.c_str(), APP_VERSION, newer ? ": update available" : "");
  if (busy) return nullptr;
  g.latest = r.latest;
  g.url = r.url;
  g.size = r.size;
  g.digest = r.digest;
  g.error.clear();
  g.state = newer ? "available" : "none";
  return nullptr;
}

// Sends the payload to the ELF loader, which starts it.
bool SendToLoader(const std::string& elf, std::string* err) {
  std::string host = "127.0.0.1", port = "9021";
  if (const char* env = std::getenv("DSA_LOADER")) {
    std::string v = env;
    size_t colon = v.rfind(':');
    host = v.substr(0, colon);
    if (colon != std::string::npos) port = v.substr(colon + 1);
  }
  addrinfo hints{}, *res = nullptr;
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
    *err = "Unknown ELF loader address " + host + ":" + port;
    return false;
  }
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  timeval tv{15, 0};
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
  bool ok = fd >= 0 && connect(fd, res->ai_addr, res->ai_addrlen) == 0;
  freeaddrinfo(res);
  if (!ok) {
    if (fd >= 0) close(fd);
    *err = "The ELF loader is not reachable on port " + port + ". Is it running?";
    return false;
  }
  const char* p = elf.data();
  size_t left = elf.size();
  while (left) {
    ssize_t n = send(fd, p, left, 0);
    if (n <= 0) break;
    p += n;
    left -= (size_t)n;
  }
  shutdown(fd, SHUT_WR);
  close(fd);
  if (left) {
    *err = "Sending the update to the ELF loader failed";
    return false;
  }
  return true;
}

// ---------------------------------------------------------------- copies on disk

bool ReadFile(const std::string& path, std::string* out) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return false;
  char buf[64 * 1024];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out->append(buf, n);
  bool ok = !std::ferror(f);
  std::fclose(f);
  return ok;
}

// A file that is an older release of this app: where, and which version.
struct Copy {
  std::string path, version;
};

// Files under `dir` (and its folders, down to `max_depth`) that are exactly
// one of `olds`: same size, then same SHA-256.
void FindCopies(const std::string& dir, const std::vector<Release>& olds, int depth, int max_depth,
                std::vector<Copy>* out) {
  DIR* d = opendir(dir.c_str());
  if (!d) return;
  while (struct dirent* e = readdir(d)) {
    std::string name = e->d_name;
    if (name == "." || name == "..") continue;
    std::string path = dir + "/" + name;
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) continue;  // links are not followed
    if (S_ISDIR(st.st_mode)) {
      if (depth < max_depth) FindCopies(path, olds, depth + 1, max_depth, out);
      continue;
    }
    if (!S_ISREG(st.st_mode)) continue;
    std::string digest;
    for (const Release& r : olds) {
      if (r.size != (uint64_t)st.st_size) continue;
      if (digest.empty()) {
        std::string data;
        if (!ReadFile(path, &data)) break;
        digest = Sha256Hex(data);
      }
      if (digest == r.digest) {
        out->push_back({path, r.latest});
        break;
      }
    }
  }
  closedir(d);
}

// Writes `data` beside `path`, then renames it over, so a failure midway
// leaves the old file whole.
bool WriteOver(const std::string& path, const std::string& data, std::string* err) {
  struct stat st;
  mode_t mode = stat(path.c_str(), &st) == 0 ? (st.st_mode & 07777) : 0644;
  std::string tmp = path + ".update";
  FILE* f = std::fopen(tmp.c_str(), "wb");
  bool ok = f && std::fwrite(data.data(), 1, data.size(), f) == data.size() && std::fflush(f) == 0 &&
            fsync(fileno(f)) == 0;
  int e = errno;
  if (f && std::fclose(f) != 0 && ok) {
    ok = false;
    e = errno;
  }
  if (ok && (chmod(tmp.c_str(), mode) != 0 || std::rename(tmp.c_str(), path.c_str()) != 0)) {
    ok = false;
    e = errno;
  }
  if (!ok) {
    unlink(tmp.c_str());
    *err = std::strerror(e);
  }
  return ok;
}

std::string JsonEsc(const std::string& v) {
  std::string out;
  for (char c : v) {
    if (c == '"' || c == '\\') out += '\\';
    if ((unsigned char)c < 0x20) continue;  // none of ours has any
    out += c;
  }
  return out;
}

// Sets the string value of the first "key" in `text` to `value`. False, and
// nothing changed, when it has no such string field.
bool JsonSetString(std::string* text, const std::string& key, const std::string& value) {
  std::string k = "\"" + key + "\"";
  for (size_t p = text->find(k); p != std::string::npos; p = text->find(k, p + 1)) {
    size_t q = text->find_first_not_of(" \t\r\n", p + k.size());
    if (q == std::string::npos || (*text)[q] != ':') continue;
    q = text->find_first_not_of(" \t\r\n", q + 1);
    if (q == std::string::npos || (*text)[q] != '"') return false;
    size_t e = q + 1;
    while (e < text->size() && (*text)[e] != '"') e += (*text)[e] == '\\' ? 2 : 1;
    if (e >= text->size()) return false;
    text->replace(q + 1, e - q - 1, JsonEsc(value));
    return true;
  }
  return false;
}

// `name` with the version `from` at its end changed to `to`:
// ps5-disk-space-analyzer_v1.0.0.elf -> ps5-disk-space-analyzer_v1.0.1.elf.
// Empty when the name does not end in that version.
std::string RenamedFor(const std::string& name, const std::string& from, const std::string& to) {
  std::string tail = from + ".elf";
  if (name.size() < tail.size() + 2 || name.compare(name.size() - tail.size(), tail.size(), tail) != 0) return "";
  size_t at = name.size() - tail.size();
  size_t sep = at - 1;
  if ((name[sep] == 'v' || name[sep] == 'V') && sep > 0) sep--;
  char c = name[sep];
  if (c != '-' && c != '_' && c != '.' && c != ' ') return "";
  return name.substr(0, at) + to + ".elf";
}

// The new release, as written into Payload Manager's slots.
struct NewRelease {
  std::string version, url, digest;
};

// A Payload Manager slot whose file was just replaced: its meta.json still
// gives the old version, checksum and download, and Payload Manager shows that
// version and offers an update to what is already there. Set them for the new
// file, and move the file's name to the new version where it carries the old
// one. Only fields the slot has change; the rest stays as Payload Manager
// wrote it. A slot without meta.json (Payload Manager before 0.6, which starts
// files by name) is left alone. Best effort: the new bytes are in place
// already, and a slot left as it was is only out of date.
void UpdateSlot(const Copy& c, const NewRelease& n, const std::string& autoload) {
  size_t slash = c.path.rfind('/');
  std::string dir = c.path.substr(0, slash), name = c.path.substr(slash + 1);
  std::string meta_path = dir + "/meta.json", meta;
  if (!ReadFile(meta_path, &meta) || meta.empty()) return;
  if (JsonString(meta, "filename") != name) {
    Log("update: %s does not name %s, left as it is", meta_path.c_str(), name.c_str());
    return;
  }
  std::string text = meta;
  std::string old_v = JsonString(text, "version");
  JsonSetString(&text, "version", (!old_v.empty() && (old_v[0] == 'v' || old_v[0] == 'V') ? "v" : "") + n.version);
  JsonSetString(&text, "checksum", n.digest);
  JsonSetString(&text, "url", n.url);
  JsonSetString(&text, "source_direct", n.url);

  // A boot list that names the file (not the slot) would lose it.
  std::string to = RenamedFor(name, c.version, n.version), moved;
  struct stat st;
  if (to.empty()) {
  } else if (autoload.find(name) != std::string::npos) {
    Log("update: %s keeps its name: autoload.txt names it", c.path.c_str());
  } else if (lstat((dir + "/" + to).c_str(), &st) == 0) {
    Log("update: %s keeps its name: %s exists", c.path.c_str(), to.c_str());
  } else if (std::rename(c.path.c_str(), (dir + "/" + to).c_str()) != 0) {
    Log("update: could not rename %s: %s", c.path.c_str(), std::strerror(errno));
  } else {
    moved = dir + "/" + to;
    JsonSetString(&text, "filename", to);
    std::string pp = JsonString(text, "payload_path");
    if (pp.size() > name.size() && pp.compare(pp.size() - name.size() - 1, name.size() + 1, "/" + name) == 0)
      JsonSetString(&text, "payload_path", pp.substr(0, pp.size() - name.size()) + to);
  }
  if (text == meta) return;
  std::string err;
  if (WriteOver(meta_path, text, &err)) {
    Log("update: %s now says v%s%s", meta_path.c_str(), n.version.c_str(),
        moved.empty() ? "" : (", file renamed to " + to).c_str());
  } else {
    // A slot naming a missing file would not start: put the name back.
    if (!moved.empty()) std::rename(moved.c_str(), c.path.c_str());
    Log("update: could not write %s: %s", meta_path.c_str(), err.c_str());
  }
}

// Replaces the copies of older releases that loaders start at boot with
// `elf`, the new version. Only files that are exactly one of this project's
// release files (same SHA-256 as GitHub lists for it) are touched: never a
// build of one's own, another payload, or a newer copy. Nothing is replaced
// when GitHub cannot say.
void ReplaceCopiesOnDisk(const std::string& elf, const NewRelease& n) {
#if defined(__PROSPERO__)
  std::string root;
  bool have_root = true;
#else
  const char* r = std::getenv("DSA_CONSOLE_ROOT");
  std::string root = r ? r : "";
  bool have_root = !root.empty();
#endif
  const char* env = std::getenv("DSA_PAYLOADS");
  std::string pm = env && *env ? env : have_root ? root + kPayloadsDir : "";
  if (pm.empty()) return;  // a computer with nothing to search

  std::vector<Release> olds;
  std::string err;
  if (!FetchOlder(n.version, &olds, &err)) {
    Log("update: release list not read (%s), looking for v%s only", err.c_str(), APP_VERSION);
    Release cur;
    std::string cerr;
    if (FetchRelease(kCurrentUrl, &cur, &cerr) && !cur.digest.empty() && cur.size) olds.push_back(cur);
  }
  if (olds.empty()) {
    Log("update: copies on disk left as they are: no release checksums");
    return;
  }

  std::vector<Copy> in_pm, elsewhere;
  FindCopies(pm, olds, 0, kMaxDepth, &in_pm);
  if (have_root) {
    for (const char* d : kBootDirs) FindCopies(root + d, olds, 0, 0, &elsewhere);
    if (DIR* d = opendir((root + "/mnt").c_str())) {
      while (struct dirent* e = readdir(d)) {
        std::string m = e->d_name;
        if (m == "." || m == "..") continue;
        std::string drive = root + "/mnt/" + m;
        FindCopies(drive, olds, 0, 0, &elsewhere);
        FindCopies(drive + "/ps5_autoloader", olds, 0, 0, &elsewhere);
      }
      closedir(d);
    }
  }
  if (in_pm.empty() && elsewhere.empty()) Log("update: no copy of an older version to replace");

  std::string autoload;
  size_t slash = pm.rfind('/');
  if (slash != std::string::npos) ReadFile(pm.substr(0, slash) + "/autoload.txt", &autoload);
  for (const Copy& c : in_pm) {
    if (!WriteOver(c.path, elf, &err)) {
      Log("update: could not replace %s: %s", c.path.c_str(), err.c_str());
      continue;
    }
    Log("update: replaced %s (v%s) with v%s", c.path.c_str(), c.version.c_str(), n.version.c_str());
    UpdateSlot(c, n, autoload);
  }
  for (const Copy& c : elsewhere) {
    if (WriteOver(c.path, elf, &err))
      Log("update: replaced %s (v%s) with v%s", c.path.c_str(), c.version.c_str(), n.version.c_str());
    else
      Log("update: could not replace %s: %s", c.path.c_str(), err.c_str());
  }
}

void* InstallThread(void*) {
  // Always install the newest release, even when a newer one came out after
  // the update was found. If GitHub cannot be asked, the one found is used.
  std::string err;
  Release r;
  if (FetchLatest(&r, &err)) {
    if (!Installable(r)) err = "No newer version to install (latest is " + r.latest + ")";
  } else {
    Log("update: could not re-check the latest release (%s), installing the one found", err.c_str());
    err.clear();
    std::lock_guard<std::mutex> lock(g.mu);
    r.latest = g.latest;
    r.url = g.url;
    r.size = g.size;
    r.digest = g.digest;
  }
  std::string url = r.url, latest = r.latest, digest = r.digest;
  uint64_t size = r.size;
  Fetch f;
  if (err.empty()) {
    {
      std::lock_guard<std::mutex> lock(g.mu);
      g.latest = latest;
      g.url = url;
      g.size = size;
      g.digest = digest;
    }
    Log("update: downloading %s", url.c_str());
    f.got = &g.got;
    if (!Get(url, &f)) err = "Download failed: " + f.error;
    else if (size && f.body.size() != size) err = "Download incomplete (" + std::to_string(f.body.size()) + " of " + std::to_string(size) + " bytes)";
    else if (f.body.size() < 4 || f.body.compare(0, 4, "\x7f" "ELF") != 0) err = "The downloaded file is not a payload";
    else if (!digest.empty() && Sha256Hex(f.body) != digest) err = "The download does not match its checksum on GitHub";
  }

  if (err.empty()) {
    {
      std::lock_guard<std::mutex> lock(g.mu);
      g.state = "installing";
    }
    // Before the hand-over: once the loader has the new copy, this one stops.
    ReplaceCopiesOnDisk(f.body, {latest, url, digest.empty() ? Sha256Hex(f.body) : digest});
    Log("update: sending %zu bytes to the ELF loader", f.body.size());
    if (SendToLoader(f.body, &err)) {
      {
        std::lock_guard<std::mutex> lock(g.mu);
        g.state = "restarting";
      }
      // Step aside at once rather than wait to be stopped: the new copy finds
      // an older one by thread name, which can miss (the kernel may list the
      // process under a worker thread's name), and would then take the next
      // port instead of ours. Stopping only after the loader has the bytes
      // keeps this copy running when the hand-over fails.
      Log("update: %s sent to the loader, stopping this copy", latest.c_str());
      Stop();
      return nullptr;
    }
  }
  std::lock_guard<std::mutex> lock(g.mu);
  Log("update failed: %s", err.c_str());
  g.state = "failed";
  g.error = err;
  return nullptr;
}

}  // namespace

UpdateStatus GetUpdateStatus(bool check) {
  std::lock_guard<std::mutex> lock(g.mu);
  time_t now = std::time(nullptr);
  time_t age = now - g.checked;
  bool idle = g.state == "idle" || g.state == "none" || g.state == "available" ||
              g.state == "error" || g.state == "failed";
  bool due = g.state == "idle" || (check && age >= kMinGapSec) ||
             ((g.state == "none" || g.state == "available") && age >= kRecheckSec) ||
             (g.state == "error" && age >= kRetrySec);
  if (idle && due && !g.checking) {
    g.checking = Spawn(CheckThread);
  }
  UpdateStatus s;
  s.state = g.state == "idle" ? "checking" : g.state;
  s.checking = g.checking;
  s.current = APP_VERSION;
  s.latest = g.latest;
  s.size = g.size;
  s.got = g.got;
  s.error = g.error;
  if (g.notes_for == g.latest) s.notes = g.notes;
  return s;
}

bool StartUpdate(std::string* err) {
  std::lock_guard<std::mutex> lock(g.mu);
  if (g.state != "available" && g.state != "failed") {
    *err = g.state == "downloading" || g.state == "installing" || g.state == "restarting"
               ? "An update is already being installed"
               : "No update available";
    return false;
  }
  g.state = "downloading";
  g.got = 0;
  g.error.clear();
  if (!Spawn(InstallThread)) {
    g.state = "failed";
    *err = g.error = "Could not start the update";
    return false;
  }
  return true;
}
