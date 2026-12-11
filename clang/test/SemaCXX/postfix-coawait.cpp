// RUN: %clang_cc1 -std=c++20 -fpostfix-coawait -fsyntax-only -verify %s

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
} // namespace std

struct Never {
  bool await_ready() noexcept;
  void await_suspend(std::coroutine_handle<>) noexcept;
  void await_resume() noexcept;
};
template <class T> struct Awaitable {
  bool await_ready();
  void await_suspend(std::coroutine_handle<>);
  T await_resume();
};
struct Task {
  struct promise_type {
    Task get_return_object();
    Never initial_suspend() noexcept;
    Never final_suspend() noexcept;
    void return_void();
    void unhandled_exception();
  };
};
struct S { int v; Awaitable<S> next(); };

Awaitable<int> num();
Awaitable<S> make();

Task t(S s) {
  int a = num().co_await;
  int b = co_await num();     // the prefix form is unchanged
  int c = make().co_await.v;  // postfix binds tighter than member access
  S d = make().co_await.next().co_await; // chains without parentheses
  (void)(a + b + c + d.v);
  (void)(s.next().co_await.v);
  co_return;
}

template <class A> Task tmpl(A a) {
  auto r = a.co_await;
  (void)r;
  co_return;
}
template Task tmpl(Awaitable<int>);

// The result of the operand is awaited like for the prefix form.
Task notAwaitable(int i) {
  i.co_await; // expected-error {{member reference base type 'int' is not a structure or union}}
  co_return;
}

// Not a postfix form: '->' and a missing operand.
Task bad(Awaitable<int> *p) {
  auto x = p->co_await; // expected-error {{expected unqualified-id}}
  co_return;
}
