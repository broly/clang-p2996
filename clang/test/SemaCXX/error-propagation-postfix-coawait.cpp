// RUN: %clang_cc1 -std=c++20 -ferror-propagation -fpostfix-coawait -fsyntax-only -verify -I%S/Inputs %s
// expected-no-diagnostics

#include "error-propagation-std.h"

namespace std {
template <class Ret, class... Args> struct coroutine_traits {
  using promise_type = typename Ret::promise_type;
};
template <class P = void> struct coroutine_handle;
template <> struct coroutine_handle<void> {
  static coroutine_handle from_address(void *) noexcept;
};
template <class P> struct coroutine_handle {
  static coroutine_handle from_address(void *) noexcept;
  operator coroutine_handle<>() const noexcept;
};
struct suspend_never {
  bool await_ready() noexcept { return true; }
  void await_suspend(coroutine_handle<>) noexcept {}
  void await_resume() noexcept {}
};
} // namespace std

template <class T> struct Fetch {
  bool await_ready();
  void await_suspend(std::coroutine_handle<>);
  std::expected<T, long> await_resume();
};
struct Task {
  struct promise_type {
    Task get_return_object();
    std::suspend_never initial_suspend() noexcept;
    std::suspend_never final_suspend() noexcept;
    void return_value(std::expected<int, long>);
    void unhandled_exception();
  };
};
struct Conn { Fetch<int> read(); };
Fetch<Conn> open();

// 'co_await x??' would be 'co_await (x??)'; the postfix form reads left to right.
Task chain() {
  Conn c = open().co_await??;
  int v = c.read().co_await??;
  co_return v;
}
