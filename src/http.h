// SPDX-License-Identifier: GPL-3.0-or-later
// Minimal HTTP/1.1 server: one thread per connection, Connection: close.
// Enough for a single-page UI and a small JSON API.
#pragma once

#include <functional>
#include <map>
#include <string>

struct Request {
  std::string method;
  std::string path;                          // without the query string
  std::map<std::string, std::string> query;  // decoded
  std::map<std::string, std::string> headers;  // names in lower case
  std::string body;
  std::string local_ip;  // our address on the connection the request came in on
  std::string peer_ip;   // the client's address
};

struct Response {
  int status = 200;
  std::string type = "application/json";
  std::string body;
  const void* data = nullptr;  // static data instead of body
  size_t size = 0;
  std::string cache = "no-store";  // Cache-Control
  std::string headers;             // more header lines, each ending in \r\n
};

using Handler = std::function<void(const Request&, Response&)>;

// First free port among the 1000 from `port` (capped at 65535), or 0.
unsigned short FindFreePort(unsigned short port);

// IPv4 address of the LAN interface (the one with the default route), or "".
std::string LanAddress();

// True for 127.x.x.x and an empty string.
bool IsLoopback(const std::string& ip);

// Blocks serving requests until Stop() is called. After the console wakes
// from rest mode it opens the port again and calls on_resume.
int Serve(unsigned short port, Handler handler, std::function<void()> on_resume = nullptr);
void Stop();
