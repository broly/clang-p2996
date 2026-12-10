// RUN: %clang_cc1 -std=c++20 -ferror-propagation -fsyntax-only -verify %s

#include <try_traits>

struct Bad { bool ok; };
namespace std {
template <> struct try_traits<Bad> {
  static bool has_value(const Bad &b) { return b.ok; }
  template <class R> static int value(R &&) { return 0; }
  template <class R> static const char *residual(R &&) { return "x"; }
};
}
struct NoTraits {};

int f(Bad b) {
  return b??; // expected-error {{cannot propagate the failure of 'Bad' from a function returning 'int'}}
}
int g(NoTraits n) {
  return n??; // expected-error {{type 'NoTraits' does not support the error propagation operator '??'}} \
              // expected-note {{try_traits}}
}
