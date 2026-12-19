// A tiny single-threaded coroutine runtime for the examples: Task<T>, a
// epoll-based event loop, timers, non-blocking TCP and when_all. Linux only.
// Every fallible operation returns anyhow::Result<T>, so the examples read as
//   auto conn = tcp_connect(port).co_await??;
// (needs -ferror-propagation -fpostfix-coawait). Example code, not a library.
#pragma once
#include "anyhow.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <coroutine>
#include <cstring>
#include <fcntl.h>
#include <functional>
#include <map>
#include <netinet/in.h>
#include <queue>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace aio {
using anyhow::Error;
using anyhow::Result;
using Clock = std::chrono::steady_clock;

// ---- the event loop --------------------------------------------------------

class IoContext {
  int ep_ = ::epoll_create1(EPOLL_CLOEXEC);
  std::map<int, std::coroutine_handle<>> fd_waiters_;
  struct Timer {
    Clock::time_point at;
    std::coroutine_handle<> h;
    bool operator>(const Timer &o) const { return at > o.at; }
  };
  std::priority_queue<Timer, std::vector<Timer>, std::greater<>> timers_;
  std::queue<std::coroutine_handle<>> ready_;

public:
  static IoContext &get() { static IoContext c; return c; }

  void post(std::coroutine_handle<> h) { ready_.push(h); }
  void at(Clock::time_point t, std::coroutine_handle<> h) { timers_.push({t, h}); }
  void wait_fd(int fd, uint32_t events, std::coroutine_handle<> h) {
    fd_waiters_[fd] = h;
    epoll_event ev{.events = events | EPOLLONESHOT, .data = {.fd = fd}};
    if (::epoll_ctl(ep_, EPOLL_CTL_MOD, fd, &ev) < 0)
      ::epoll_ctl(ep_, EPOLL_CTL_ADD, fd, &ev);
  }
  void forget(int fd) { fd_waiters_.erase(fd); }

  // Runs until done() is true.
  template <class Done> void run(Done done) {
    while (!done()) {
      while (!ready_.empty()) {
        auto h = ready_.front();
        ready_.pop();
        h.resume();
        if (done()) return;
      }
      int timeout = -1;
      if (!timers_.empty()) {
        auto d = std::chrono::duration_cast<std::chrono::milliseconds>(timers_.top().at - Clock::now()).count();
        timeout = d <= 0 ? 0 : int(d) + 1;
      }
      if (ready_.empty() && fd_waiters_.empty() && timers_.empty())
        return;  // nothing can ever happen again
      epoll_event evs[16];
      int n = ::epoll_wait(ep_, evs, 16, ready_.empty() ? timeout : 0);
      for (int i = 0; i < n; ++i)
        if (auto it = fd_waiters_.find(evs[i].data.fd); it != fd_waiters_.end()) {
          auto h = it->second;
          fd_waiters_.erase(it);
          ready_.push(h);
        }
      while (!timers_.empty() && timers_.top().at <= Clock::now()) {
        ready_.push(timers_.top().h);
        timers_.pop();
      }
    }
  }
};
inline IoContext &io() { return IoContext::get(); }

// ---- Task<T>: a lazy coroutine, started by co_await -------------------------

template <class T> class Task;
namespace detail {
template <class U> Task<Result<U>> add_context(Task<Result<U>> t, std::string c);
struct FinalAwaiter {
  bool await_ready() noexcept { return false; }
  template <class P> std::coroutine_handle<> await_suspend(std::coroutine_handle<P> h) noexcept {
    return h.promise().cont ? h.promise().cont : std::noop_coroutine();
  }
  void await_resume() noexcept {}
};
} // namespace detail

template <class T> class Task {
public:
  struct promise_type {
    std::optional<T> value;
    std::coroutine_handle<> cont;
    Task get_return_object() { return Task(std::coroutine_handle<promise_type>::from_promise(*this)); }
    std::suspend_always initial_suspend() noexcept { return {}; }
    detail::FinalAwaiter final_suspend() noexcept { return {}; }
    void return_value(T v) { value.emplace(std::move(v)); }
    void unhandled_exception() { std::terminate(); }
  };
  using handle = std::coroutine_handle<promise_type>;

  Task(Task &&o) noexcept : h_(std::exchange(o.h_, {})) {}
  Task &operator=(Task &&) = delete;
  ~Task() { if (h_) h_.destroy(); }

  struct Awaiter {
    handle h;
    bool await_ready() noexcept { return false; }
    std::coroutine_handle<> await_suspend(std::coroutine_handle<> c) noexcept {
      h.promise().cont = c;
      return h;  // symmetric transfer: start the task
    }
    T await_resume() { return std::move(*h.promise().value); }
  };
  Awaiter operator co_await() && noexcept { return {h_}; }

  // Rust's `.await.context("...")?`, written before the await:
  //   step().context("doing the step").co_await??
  // Only for Task<Result<U>>; the message is added when the task fails.
  auto context(std::string c) && { return detail::add_context(std::move(*this), std::move(c)); }

private:
  explicit Task(handle h) : h_(h) {}
  handle h_;
};

namespace detail {
template <class U> Task<Result<U>> add_context(Task<Result<U>> t, std::string c) {
  auto r = co_await std::move(t);
  if (!r) co_return std::unexpected(r.error().context(std::move(c)));
  co_return r;
}
} // namespace detail

// Fire and forget: starts immediately, destroys itself at the end.
struct Detached {
  struct promise_type {
    Detached get_return_object() { return {}; }
    std::suspend_never initial_suspend() noexcept { return {}; }
    std::suspend_never final_suspend() noexcept { return {}; }
    void return_void() {}
    void unhandled_exception() { std::terminate(); }
  };
};
template <class T> Detached spawn(Task<T> t) { (void)(co_await std::move(t)); }

// Drives the loop until the task is done and returns its result.
template <class T> T block_on(Task<T> t) {
  std::optional<T> out;
  [](Task<T> t, std::optional<T> &out) -> Detached { out = co_await std::move(t); }(std::move(t), out);
  io().run([&] { return out.has_value(); });
  return std::move(*out);
}

// ---- timers and fds ---------------------------------------------------------

struct Sleep {
  Clock::time_point until;
  bool await_ready() const noexcept { return until <= Clock::now(); }
  void await_suspend(std::coroutine_handle<> h) const { io().at(until, h); }
  void await_resume() const noexcept {}
};
inline Sleep sleep_for(std::chrono::milliseconds d) { return {Clock::now() + d}; }

struct FdReady {
  int fd;
  uint32_t events;
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) const { io().wait_fd(fd, events, h); }
  void await_resume() const noexcept {}
};

// Wait until every task is done; results come back in order.
template <class T> Task<std::vector<T>> when_all(std::vector<Task<T>> tasks) {
  const size_t n = tasks.size();
  std::vector<std::optional<T>> slots(n);
  size_t left = n;
  std::coroutine_handle<> waiter;
  auto run_one = [](Task<T> t, std::optional<T> &slot, size_t &left,
                    std::coroutine_handle<> &waiter) -> Detached {
    slot = co_await std::move(t);
    if (--left == 0 && waiter)
      io().post(waiter);
  };
  for (size_t i = 0; i < n; ++i)
    run_one(std::move(tasks[i]), slots[i], left, waiter);
  struct Join {
    size_t &left;
    std::coroutine_handle<> &waiter;
    bool await_ready() const noexcept { return left == 0; }
    void await_suspend(std::coroutine_handle<> h) const noexcept { waiter = h; }
    void await_resume() const noexcept {}
  };
  co_await Join{left, waiter};
  std::vector<T> out;
  for (auto &s : slots)
    out.push_back(std::move(*s));
  co_return out;
}

// ---- sockets ----------------------------------------------------------------

struct OsError {
  std::string op;
  int err;
  std::string what() const { return std::format("{}: {} (os error {})", op, std::strerror(err), err); }
};
inline std::unexpected<Error> os_error(std::string op) { return std::unexpected(Error(OsError{std::move(op), errno})); }

class Socket {
  int fd_ = -1;
public:
  Socket() = default;
  explicit Socket(int fd) : fd_(fd) {}
  Socket(Socket &&o) noexcept : fd_(std::exchange(o.fd_, -1)) {}
  Socket &operator=(Socket &&o) noexcept { std::swap(fd_, o.fd_); return *this; }
  ~Socket() { if (fd_ >= 0) { io().forget(fd_); ::close(fd_); } }
  int fd() const { return fd_; }

  Task<Result<size_t>> read_some(char *buf, size_t n) {
    for (;;) {
      ssize_t r = ::read(fd_, buf, n);
      if (r >= 0) co_return size_t(r);
      if (errno != EAGAIN) co_return os_error("read");
      co_await FdReady{fd_, EPOLLIN};
    }
  }
  Task<Result<void>> write_all(std::string_view s) {
    while (!s.empty()) {
      ssize_t r = ::send(fd_, s.data(), s.size(), MSG_NOSIGNAL);
      if (r > 0) { s.remove_prefix(size_t(r)); continue; }
      if (r < 0 && errno != EAGAIN) co_return os_error("write");
      co_await FdReady{fd_, EPOLLOUT};
    }
    co_return {};
  }
  // Reads until the peer closes the connection.
  Task<Result<std::string>> read_to_end() {
    std::string out;
    char buf[4096];
    for (;;) {
      size_t n = read_some(buf, sizeof buf).co_await??;
      if (n == 0) co_return out;
      out.append(buf, n);
    }
  }
};

inline Result<Socket> make_socket() {
  int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (fd < 0) return os_error("socket");
  return Socket(fd);
}
inline sockaddr_in loopback(uint16_t port) {
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  return a;
}

inline Task<Result<Socket>> tcp_connect(uint16_t port) {
  Socket s = make_socket()??;
  sockaddr_in a = loopback(port);
  if (::connect(s.fd(), reinterpret_cast<sockaddr *>(&a), sizeof a) < 0 && errno != EINPROGRESS)
    co_return os_error("connect");
  co_await FdReady{s.fd(), EPOLLOUT};
  int err = 0;
  socklen_t len = sizeof err;
  ::getsockopt(s.fd(), SOL_SOCKET, SO_ERROR, &err, &len);
  if (err) { errno = err; co_return os_error("connect"); }
  co_return std::move(s);
}

class Listener {
  Socket s_;
  uint16_t port_ = 0;
public:
  static Result<Listener> bind_any() {
    Listener l;
    l.s_ = make_socket()??;
    int one = 1;
    ::setsockopt(l.s_.fd(), SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a = loopback(0);
    if (::bind(l.s_.fd(), reinterpret_cast<sockaddr *>(&a), sizeof a) < 0) return os_error("bind");
    if (::listen(l.s_.fd(), 128) < 0) return os_error("listen");
    socklen_t len = sizeof a;
    ::getsockname(l.s_.fd(), reinterpret_cast<sockaddr *>(&a), &len);
    l.port_ = ntohs(a.sin_port);
    return l;
  }
  uint16_t port() const { return port_; }
  Task<Result<Socket>> accept() {
    for (;;) {
      int fd = ::accept4(s_.fd(), nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
      if (fd >= 0) co_return Socket(fd);
      if (errno != EAGAIN) co_return os_error("accept");
      co_await FdReady{s_.fd(), EPOLLIN};
    }
  }
};
} // namespace aio
