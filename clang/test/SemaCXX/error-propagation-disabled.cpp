// RUN: %clang_cc1 -std=c++20 -fsyntax-only -verify %s

#if __has_feature(error_propagation)
#error "error_propagation must be off by default"
#endif

int f(int *p) {
  return p??; // expected-error {{expected expression}}
}
