// SPDX-License-Identifier: GPL-3.0-or-later
#include "http.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "system.h"

static std::atomic<bool> g_stop{false};
static std::atomic<int> g_listen_fd{-1};
static Handler g_handler;

void Stop() {
  g_stop = true;
  int fd = g_listen_fd.exchange(-1);
  if (fd >= 0) {
    shutdown(fd, SHUT_RDWR);
    close(fd);
  }
}

unsigned short FindFreePort(unsigned short start) {
  for (unsigned p = start; p < start + 1000u && p <= 65535; p++) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return 0;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons((unsigned short)p);
    bool ok = bind(fd, (sockaddr*)&a, sizeof a) == 0;
    close(fd);
    if (ok) return (unsigned short)p;
  }
  return 0;
}

std::string LanAddress() {
  // Connecting a UDP socket sends nothing; it only picks the outgoing
  // interface, whose address getsockname() then reports.
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) return "";
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(53);
  inet_pton(AF_INET, "8.8.8.8", &a.sin_addr);
  std::string out;
  sockaddr_in me{};
  socklen_t len = sizeof me;
  if (connect(fd, (sockaddr*)&a, sizeof a) == 0 && getsockname(fd, (sockaddr*)&me, &len) == 0 &&
      me.sin_addr.s_addr != htonl(INADDR_ANY)) {
    char buf[INET_ADDRSTRLEN];
    if (inet_ntop(AF_INET, &me.sin_addr, buf, sizeof buf)) out = buf;
  }
  close(fd);
  return out;
}

bool IsLoopback(const std::string& ip) { return ip.empty() || ip.compare(0, 4, "127.") == 0; }

static int Hex(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static std::string UrlDecode(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '+') out += ' ';
    else if (s[i] == '%' && i + 2 < s.size() && Hex(s[i + 1]) >= 0 && Hex(s[i + 2]) >= 0) {
      out += (char)(Hex(s[i + 1]) * 16 + Hex(s[i + 2]));
      i += 2;
    } else {
      out += s[i];
    }
  }
  return out;
}

static void ParseQuery(const std::string& q, std::map<std::string, std::string>& out) {
  size_t pos = 0;
  while (pos < q.size()) {
    size_t amp = q.find('&', pos);
    if (amp == std::string::npos) amp = q.size();
    std::string kv = q.substr(pos, amp - pos);
    size_t eq = kv.find('=');
    if (!kv.empty())
      out[UrlDecode(kv.substr(0, eq))] = eq == std::string::npos ? "" : UrlDecode(kv.substr(eq + 1));
    pos = amp + 1;
  }
}

static bool SendAll(int fd, const void* data, size_t size) {
  const char* p = (const char*)data;
  while (size) {
    ssize_t n = send(fd, p, size, 0);
    if (n <= 0) return false;
    p += n;
    size -= (size_t)n;
  }
  return true;
}

static const char* Reason(int s) {
  switch (s) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 500: return "Internal Server Error";
    default: return "Error";
  }
}

static void* Connection(void* arg) {
  LogThread("http");
  int fd = (int)(intptr_t)arg;
  timeval tv{15, 0};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#ifdef SO_NOSIGPIPE  // not on Linux, where main() ignores SIGPIPE instead
  int one = 1;
  setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif

  std::string buf;
  char chunk[4096];
  size_t header_end = std::string::npos;
  while (header_end == std::string::npos && buf.size() < 32768) {
    ssize_t n = recv(fd, chunk, sizeof chunk, 0);
    if (n <= 0) break;
    buf.append(chunk, (size_t)n);
    header_end = buf.find("\r\n\r\n");
  }

  Request req;
  Response res;
  sockaddr_in local{};
  socklen_t local_len = sizeof local;
  char ip[INET_ADDRSTRLEN];
  if (getsockname(fd, (sockaddr*)&local, &local_len) == 0 && local.sin_family == AF_INET &&
      inet_ntop(AF_INET, &local.sin_addr, ip, sizeof ip))
    req.local_ip = ip;
  sockaddr_in peer{};
  socklen_t peer_len = sizeof peer;
  if (getpeername(fd, (sockaddr*)&peer, &peer_len) == 0 && peer.sin_family == AF_INET &&
      inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof ip))
    req.peer_ip = ip;
  if (header_end == std::string::npos) {
    close(fd);
    return nullptr;
  }
  std::string head = buf.substr(0, header_end);
  size_t sp1 = head.find(' '), sp2 = head.find(' ', sp1 + 1);
  if (sp1 == std::string::npos || sp2 == std::string::npos) {
    res.status = 400;
  } else {
    req.method = head.substr(0, sp1);
    std::string target = head.substr(sp1 + 1, sp2 - sp1 - 1);
    size_t qm = target.find('?');
    req.path = UrlDecode(target.substr(0, qm));
    if (qm != std::string::npos) ParseQuery(target.substr(qm + 1), req.query);

    size_t content_length = 0;
    std::string lower = head;
    for (auto& c : lower) c = (char)tolower((unsigned char)c);
    for (size_t at = head.find("\r\n"); at != std::string::npos;) {
      size_t start = at + 2, end = head.find("\r\n", start);
      size_t colon = head.find(':', start);
      if (colon != std::string::npos && colon < (end == std::string::npos ? head.size() : end)) {
        size_t v = head.find_first_not_of(" \t", colon + 1);
        size_t vend = end == std::string::npos ? head.size() : end;
        req.headers[lower.substr(start, colon - start)] = v == std::string::npos || v >= vend ? "" : head.substr(v, vend - v);
      }
      at = end;
    }
    size_t cl = lower.find("\r\ncontent-length:");
    if (cl != std::string::npos) content_length = (size_t)std::strtoul(lower.c_str() + cl + 17, nullptr, 10);
    if (content_length > 1 << 20) {
      res.status = 413;
    } else {
      req.body = buf.substr(header_end + 4);
      while (req.body.size() < content_length) {
        ssize_t n = recv(fd, chunk, sizeof chunk, 0);
        if (n <= 0) break;
        req.body.append(chunk, (size_t)n);
      }
      if (req.body.size() < content_length) {
        // The connection dropped or timed out mid-body. Acting on a cut-off
        // body is unsafe: "ids=1,12345" cut to "ids=1,123" names another node.
        res.status = 400;
      } else {
        if (req.method == "POST" && !req.body.empty() && lower.find("x-www-form-urlencoded") != std::string::npos)
          ParseQuery(req.body, req.query);
        g_handler(req, res);
      }
    }
  }

  const void* data = res.data ? res.data : res.body.data();
  size_t size = res.data ? res.size : res.body.size();
  char header[512];
  std::snprintf(header, sizeof header,
                "HTTP/1.1 %d %s\r\n"
                "Content-Type: %s\r\n"
                "Content-Length: %zu\r\n"
                "Cache-Control: %s\r\n",
                res.status, Reason(res.status), res.type.c_str(), size, res.cache.c_str());
  std::string head_out = header + res.headers + "Connection: close\r\n\r\n";
  if (SendAll(fd, head_out.data(), head_out.size()) && req.method != "HEAD") SendAll(fd, data, size);
  shutdown(fd, SHUT_WR);
  close(fd);
  return nullptr;
}

// A listening socket on `port`, or -1.
static int Listen(unsigned short port) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return -1;
  int one = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  a.sin_port = htons(port);
  if (bind(fd, (sockaddr*)&a, sizeof a) != 0 || listen(fd, 32) != 0) {
    int e = errno;
    close(fd);
    errno = e;
    return -1;
  }
  return fd;
}

static int64_t ClockMs(clockid_t id) {
  timespec ts{};
  clock_gettime(id, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

// Rest mode keeps the payload but leaves its listening socket dead: accept()
// waits forever and the page says the app is not running. So the loop wakes
// every kSliceMs, and opens a new socket on the same port when either clock
// jumped (the console slept; on the PS5 the monotonic clock stops in rest) or
// the socket kept failing for kBrokenMs.
static const int kSliceMs = 200;
static const int64_t kResumeGapMs = 10000, kBrokenMs = 5000, kRetryMs = 5000;

int Serve(unsigned short port, Handler handler, std::function<void()> on_resume) {
  g_handler = std::move(handler);
  int fd = Listen(port);
  if (fd < 0) {
    Log("bind/listen on %u failed: %s", port, std::strerror(errno));
    return -1;
  }
  g_listen_fd = fd;
  Log("listening on port %u", port);
  int64_t mono_prev = ClockMs(CLOCK_MONOTONIC), real_prev = ClockMs(CLOCK_REALTIME);
  int64_t err_since = 0;
  unsigned fails = 0;
  // Close the socket; the next pass opens a new one.
  auto drop = [&](int l) {
    int cur = l;
    if (g_listen_fd.compare_exchange_strong(cur, -1)) {
      shutdown(l, SHUT_RDWR);
      close(l);
    }
    err_since = 0;
  };
  while (!g_stop) {
    int64_t mono = ClockMs(CLOCK_MONOTONIC), real = ClockMs(CLOCK_REALTIME);
    int64_t dm = mono - mono_prev, dr = real - real_prev;
    mono_prev = mono;
    real_prev = real;
    fd = g_listen_fd;
    if ((dm > kResumeGapMs || dr > dm + kResumeGapMs) && fd >= 0) {
      Log("resumed (clock gap %lld ms); reopening port %u", (long long)(dr > dm ? dr : dm), port);
      drop(fd);
      fd = -1;
      if (on_resume) on_resume();
    }
    if (fd < 0) {
      fd = Listen(port);
      if (fd < 0) {
        if (fails++ % 12 == 0) Log("bind/listen on %u failed: %s; retrying", port, std::strerror(errno));
        for (int64_t until = ClockMs(CLOCK_MONOTONIC) + kRetryMs; !g_stop && ClockMs(CLOCK_MONOTONIC) < until;)
          usleep(kSliceMs * 1000);
        mono_prev = ClockMs(CLOCK_MONOTONIC);
        real_prev = ClockMs(CLOCK_REALTIME);
        continue;
      }
      g_listen_fd = fd;
      if (g_stop) {  // Stop() ran meanwhile
        drop(fd);
        break;
      }
      Log("listening on port %u again", port);
      fails = 0;
    }

    pollfd pf{fd, POLLIN, 0};
    int r = poll(&pf, 1, kSliceMs);
    if (g_stop) break;
    if (r == 0) {
      err_since = 0;
      continue;
    }
    if (r < 0 || (pf.revents & (POLLERR | POLLHUP | POLLNVAL))) {
      if (r < 0 && errno == EINTR) continue;
      if (!err_since) err_since = ClockMs(CLOCK_MONOTONIC);
      else if (ClockMs(CLOCK_MONOTONIC) - err_since >= kBrokenMs) {
        Log("listener on port %u failing; reopening", port);
        drop(fd);
        continue;
      }
      usleep(50000);
      continue;
    }
    int c = accept(fd, nullptr, nullptr);
    if (c < 0) {
      if (g_stop) break;
      int e = errno;
      if (e == EINTR || e == ECONNABORTED || e == EAGAIN || e == EWOULDBLOCK) continue;
      if (e != EMFILE && e != ENFILE && e != ENOBUFS && e != ENOMEM) {  // those: busy, not broken
        if (!err_since) err_since = ClockMs(CLOCK_MONOTONIC);
        else if (ClockMs(CLOCK_MONOTONIC) - err_since >= kBrokenMs) {
          Log("accept on port %u failing: %s; reopening", port, std::strerror(e));
          drop(fd);
          continue;
        }
      }
      usleep(50000);
      continue;
    }
    err_since = 0;
    pthread_t t;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 512 * 1024);
    if (pthread_create(&t, &attr, Connection, (void*)(intptr_t)c) != 0) close(c);
    pthread_attr_destroy(&attr);
  }
  return 0;
}
