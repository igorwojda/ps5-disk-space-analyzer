// SPDX-License-Identifier: GPL-3.0-or-later
#include "https.h"

#include <mutex>

#include <curl/curl.h>

#include "build_info.h"

#if defined(__PROSPERO__)
extern "C" const unsigned char ca_bundle[];
extern "C" const size_t ca_bundle_len;
#endif

namespace {


struct Sink {
  const HttpsRequest* req;
  HttpsResponse* res;
};

size_t OnData(char* data, size_t size, size_t n, void* user) {
  auto* s = (Sink*)user;
  s->res->body.append(data, size * n);
  if (s->req->got) *s->req->got = s->res->body.size();
  return s->res->body.size() > s->req->max_bytes ? 0 : size * n;  // 0 aborts
}

}  // namespace

bool HttpsGet(const std::string& url, const HttpsRequest& req, HttpsResponse* res) {
  static std::once_flag once;
  std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
  *res = HttpsResponse{};
  CURL* c = curl_easy_init();
  if (!c) {
    res->error = "could not start the download";
    return false;
  }
  Sink sink{&req, res};
  curl_easy_setopt(c, CURLOPT_URL, url.c_str());
  const std::string agent = std::string("disk-space-analyzer/") + AppVersion();
  curl_easy_setopt(c, CURLOPT_USERAGENT, agent.c_str());
  curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);  // github.com sends files on to its download host
  curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
  curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
  curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
  curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, req.connect_timeout);
  curl_easy_setopt(c, CURLOPT_TIMEOUT, req.timeout);
  curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);  // callers run on their own thread
  curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, OnData);
  curl_easy_setopt(c, CURLOPT_WRITEDATA, &sink);
#if defined(__PROSPERO__)
  curl_blob ca{(void*)ca_bundle, ca_bundle_len, CURL_BLOB_NOCOPY};
  curl_easy_setopt(c, CURLOPT_CAINFO_BLOB, &ca);
#endif
  CURLcode rc = curl_easy_perform(c);
  curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &res->status);
  curl_easy_cleanup(c);
  if (res->body.size() > req.max_bytes) res->error = "file too big";
  else if (rc != CURLE_OK) res->error = curl_easy_strerror(rc);
  else if (res->status != 200) res->error = "HTTP " + std::to_string(res->status);
  return res->error.empty();
}
