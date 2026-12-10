// RUN: %clang_cc1 -std=c++20 -ferror-propagation -fsyntax-only -verify %s
// expected-no-diagnostics

#include <try_traits>
#include "Inputs/error-propagation-std.h"

struct Err { int code; };
template <class T> struct Result {
  bool ok; T v; Err e;
};

namespace std {
template <class T> struct try_traits<Result<T>> {
  static bool has_value(const Result<T> &r) { return r.ok; }
  template <class R> static decltype(auto) value(R &&r) {
    return static_cast<R &&>(r).v;
  }
  template <class R> static Err residual(R &&r) { return r.e; }
};
// Opt-in pointer support: null is the failure.
template <class T> struct try_traits<T *> {
  static bool has_value(T *const &p) { return p != nullptr; }
  template <class R> static T &value(R &&p) { return *p; }
  template <class R> static decltype(nullptr) residual(R &&) { return nullptr; }
};
} // namespace std

static_assert(std::propagates_to<Result<int>, Err>);
static_assert(!std::propagates_to<Result<int>, int *>);
static_assert(!std::propagates_to<int, int>);

Result<int> make(int);
int *find();

Err f(Result<int> r) {
  int x = r??;
  return Err{x};
}
// The residual of Result is Err; Result<int> is not constructible from it, so
// only functions returning Err (or something Err converts to) qualify.
int *g() {
  int v = find()??;
  return v ? find() : nullptr;
}
int h(Result<int> r) = delete;
template <class T> Err t(Result<T> r) { return Err{(int)(r??)}; }
void use() { t(make(1)); }
// A specialization beats the built-in support.
std::optional<int> o();
