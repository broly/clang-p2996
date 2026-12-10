// RUN: %clang_cc1 -std=c++20 -ferror-propagation -fsyntax-only -verify -I%S/Inputs %s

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
  static coroutine_handle from_promise(P &) noexcept;
  operator coroutine_handle<>() const noexcept;
};
struct suspend_never {
  bool await_ready() noexcept { return true; }
  void await_suspend(coroutine_handle<>) noexcept {}
  void await_resume() noexcept {}
};
} // namespace std

// A task that completes with an expected: the promise takes the value.
template <class T, class E> struct Task {
  struct promise_type {
    Task get_return_object();
    std::suspend_never initial_suspend() noexcept;
    std::suspend_never final_suspend() noexcept;
    void return_value(std::expected<T, E>);
    void unhandled_exception();
  };
  Task() = default;
  Task(std::unexpected<E>); // so that a plain function can return a failure
};

// A task whose promise is found through std::coroutine_traits, with no
// 'promise_type' member in the type itself.
struct TraitsTask {};
namespace std {
template <class... Args> struct coroutine_traits<TraitsTask, Args...> {
  struct promise_type {
    TraitsTask get_return_object();
    suspend_never initial_suspend() noexcept;
    suspend_never final_suspend() noexcept;
    void return_value(expected<int, long>);
    void unhandled_exception();
  };
};
} // namespace std

// A task that only supports 'co_return;'.
struct VoidTask {
  struct promise_type {
    VoidTask get_return_object();
    std::suspend_never initial_suspend() noexcept;
    std::suspend_never final_suspend() noexcept;
    void return_void();
    void unhandled_exception();
  };
};

std::expected<int, long> fallible(bool);
std::optional<int> maybe(bool);
std::suspend_never later();

// '??' before the first co_* keyword: the failure is a 'co_return'.
Task<int, long> before(bool b) {
  int v = fallible(b)??;
  co_return v;
}

// After a co_await, and as the operand of one.
Task<int, long> after(bool b) {
  co_await later();
  int v = fallible(b)?? + 1;
  co_return v;
}

// In a coroutine the failure goes through the promise, so any expected the
// promise accepts is fine, even if the function's own type is not an expected.
Task<int, long> converted(bool b) {
  std::expected<int, int> e = std::unexpected(1);
  co_return e??; // OK: expected<int, int> -> expected<int, long>
}

// The promise decides: this one has no return_value, so the failure value
// cannot be delivered.
VoidTask no_value(bool b) {
  int v = fallible(b)??; // expected-error {{no member named 'return_value' in 'VoidTask::promise_type'}}
  co_return;
}

// Whether the function is a coroutine does not depend on its return type nor
// on where the first co_* keyword is: '??' comes first here, and the type has
// no 'promise_type' member.
TraitsTask traits(bool b) {
  int v = fallible(b)??;
  co_return v;
}

// A function that returns a task but is not a coroutine keeps using 'return',
// as does a lambda inside a coroutine that is not a coroutine itself.
Task<int, long> not_a_coroutine(bool b) {
  int v = fallible(b)??;
  return Task<int, long>();
}
Task<int, long> lambda_in_coroutine(bool b) {
  auto l = [&]() -> std::expected<int, long> { return fallible(b)?? + 1; };
  co_await later();
  co_return l();
}

// Postfix '??' binds tighter than 'co_await', unlike '.await?' in Rust:
// 'co_await x??' is 'co_await (x??)', so the awaited expression is the operand.
struct ExpAwaitable {
  bool await_ready() noexcept { return true; }
  void await_suspend(std::coroutine_handle<>) noexcept {}
  std::expected<int, long> await_resume() noexcept;
};
ExpAwaitable awaitable();
Task<int, long> awaited(bool) {
  int v = (co_await awaitable())??;
  co_return v;
}
Task<int, long> awaited_unparenthesized(bool) {
  int v = co_await awaitable()??; // expected-error {{type 'ExpAwaitable' does not support the error propagation operator '??'}}
  // expected-note@-1 {{supported operands are 'std::optional', 'std::expected' and types with a 'std::try_traits' specialization (include <try_traits>)}}
  co_return v;
}

// A plain function is not a coroutine and keeps using 'return'.
std::optional<int> plain(bool b) {
  int v = maybe(b)??;
  return v;
}
