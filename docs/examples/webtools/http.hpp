// Minimal HTTP/1.1 over aio.hpp: a client (`get`) and a server (`serve`).
// GET only, Connection: close, Content-Length bodies.
#pragma once
#include "aio.hpp"
#include "json.hpp"

#include <functional>

namespace http {
using anyhow::context;
using anyhow::Error;
using anyhow::Result;
using anyhow::with_context;
using aio::Task;

struct Response {
  int status = 200;
  std::string body;
};
struct Request {
  std::string method, target;
  std::string path() const { return target.substr(0, target.find('?')); }
  std::string query(std::string_view key) const {
    auto q = target.find('?');
    if (q == std::string::npos) return {};
    std::string_view rest = std::string_view(target).substr(q + 1);
    while (!rest.empty()) {
      auto amp = rest.find('&');
      auto kv = rest.substr(0, amp);
      if (kv.substr(0, key.size() + 1) == std::string(key) + "=") return std::string(kv.substr(key.size() + 1));
      rest = amp == std::string_view::npos ? std::string_view() : rest.substr(amp + 1);
    }
    return {};
  }
};
// A non-2xx answer. Handlers can recover it with `err.downcast_ref<Status>()`.
struct Status {
  int code;
  std::string text;
  std::string what() const { return std::format("HTTP {} {}", code, text); }
};

inline const char *reason(int code) {
  switch (code) {
  case 200: return "OK";
  case 401: return "Unauthorized";
  case 403: return "Forbidden";
  case 404: return "Not Found";
  case 502: return "Bad Gateway";
  case 503: return "Service Unavailable";
  default: return "Error";
  }
}

// ---- client -----------------------------------------------------------------

inline Task<Result<Response>> get(uint16_t port, std::string target) {
  aio::Socket conn = (aio::tcp_connect(port).co_await | with_context([&] { return std::format("connecting to 127.0.0.1:{}", port); }))??;
  conn.write_all(std::format("GET {} HTTP/1.1\r\nHost: 127.0.0.1:{}\r\nConnection: close\r\n\r\n", target, port)).co_await??;
  std::string raw = conn.read_to_end().co_await??;
  auto head_end = (raw.find("\r\n\r\n") != std::string::npos ? std::optional<size_t>(raw.find("\r\n\r\n")) : std::nullopt);
  size_t split = (head_end | context("malformed HTTP response"))??;
  int status = 0;
  if (std::sscanf(raw.c_str(), "HTTP/1.1 %d", &status) != 1)
    co_return anyhow::bail("bad status line");
  Response r{status, raw.substr(split + 4)};
  if (status / 100 != 2)
    co_return std::unexpected(Error(Status{status, r.body}));
  co_return r;
}

// GET and parse the body as JSON.
inline Task<Result<json::Value>> get_json(uint16_t port, std::string target) {
  Response r = (get(port, target).co_await | with_context([&] { return std::format("GET :{}{}", port, target); }))??;
  co_return (json::parse(r.body) | with_context([&] { return std::format("parsing the reply of :{}{}", port, target); }));
}

// ---- server -----------------------------------------------------------------

using Handler = std::function<Task<Response>(Request)>;

inline Task<Result<Request>> read_request(aio::Socket &c) {
  std::string raw;
  char buf[2048];
  while (raw.find("\r\n\r\n") == std::string::npos) {
    size_t n = c.read_some(buf, sizeof buf).co_await??;
    if (n == 0) co_return anyhow::bail("connection closed before the request ended");
    raw.append(buf, n);
  }
  Request req;
  auto line = raw.substr(0, raw.find("\r\n"));
  auto sp1 = line.find(' '), sp2 = line.rfind(' ');
  if (sp1 == std::string::npos || sp1 == sp2) co_return anyhow::bail("bad request line '{}'", line);
  req.method = line.substr(0, sp1);
  req.target = line.substr(sp1 + 1, sp2 - sp1 - 1);
  co_return req;
}

inline Task<aio::Result<void>> serve_one(aio::Socket c, Handler h) {
  Request req = read_request(c).co_await??;
  Response r = co_await h(std::move(req));
  c.write_all(std::format("HTTP/1.1 {} {}\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{}",
                          r.status, reason(r.status), r.body.size(), r.body)).co_await??;
  co_return {};
}

// Accepts connections forever; each connection runs as its own coroutine.
inline Task<Result<void>> serve(aio::Listener &l, Handler h) {
  for (;;) {
    aio::Socket c = l.accept().co_await??;
    aio::spawn(serve_one(std::move(c), h));
  }
}
} // namespace http
