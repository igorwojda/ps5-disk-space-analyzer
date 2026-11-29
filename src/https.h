// SPDX-License-Identifier: GPL-3.0-or-later
// HTTPS GET for the update check and game names.
//
// The console's own TLS (libSceSsl) refuses payloads, so libcurl with
// OpenSSL does it, checking certificates against Mozilla's CA list built in
// (the toolchain's ca-bundle.crt). Blocks: call it from a worker thread.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

struct HttpsRequest {
  size_t max_bytes = 64 << 20;           // a bigger answer is an error
  long connect_timeout = 15;             // seconds
  long timeout = 300;                    // seconds, the whole transfer
  std::atomic<uint64_t>* got = nullptr;  // bytes so far, for progress
};

struct HttpsResponse {
  long status = 0;    // HTTP status, 0 when no answer came
  std::string body;
  std::string error;  // "" when the answer was 200
};

// True when the server answered 200. https only, redirects followed.
bool HttpsGet(const std::string& url, const HttpsRequest& req, HttpsResponse* res);
