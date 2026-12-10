// RUN: %clang_cc1 -std=c++20 -ferror-propagation -fsyntax-only -verify -I%S/Inputs %s

#include "error-propagation-std.h"

#if !__has_feature(error_propagation)
#error "error_propagation feature expected"
#endif

std::optional<int> maybe_int(bool b);
std::optional<int> opt_ok(bool b) {
  int v = maybe_int(b)??;
  return v + 1;
}

std::expected<int, long> maybe_exp(bool b);
std::expected<int, long> exp_ok(bool b) {
  return maybe_exp(b)?? * 2;
}

// The success value is usable as a prvalue of the contained type.
std::optional<double> mixed(bool b) {
  double d = maybe_int(b)??;
  return d;
}

// An error type convertible to the function's error type is accepted.
std::expected<int, long> convert_error() {
  std::expected<int, int> e = std::unexpected(1);
  return e??;
}

// With a deduced return type the failure value (std::nullopt) would take part
// in the deduction of every 'return', so '??' asks for an explicit type.
auto deduced_error(bool b) {
  int v = maybe_int(b)??; // expected-error {{cannot be used in a function with a deduced return type}}
  return std::optional<int>(v);
}
auto deduced_error_late(bool b) {
  if (b)
    return std::optional<int>(1);
  int v = maybe_int(b)??; // expected-error {{cannot be used in a function with a deduced return type}}
  return std::optional<int>(v);
}

// And inside lambdas, where it returns from the lambda.
std::optional<int> in_lambda(bool b) {
  auto l = [&]() -> std::optional<int> { return maybe_int(b)?? + 1; };
  return l();
}

// Templates: instantiated per use.
template <class T> std::optional<T> in_template(std::optional<T> o) {
  T v = o??;
  return v;
}
template std::optional<int> in_template(std::optional<int>);


// Errors.
int returns_int(std::optional<int> o) {
  return o??; // expected-error {{cannot propagate the failure of 'std::optional<int>' from a function returning 'int'}}
}

void returns_void(std::optional<int> o) {
  (void)o??; // expected-error {{cannot propagate the failure of 'std::optional<int>' from a function returning 'void'}}
}

std::optional<int> bad_operand(int i) {
  return i??; // expected-error {{type 'int' does not support the error propagation operator '??'}}
  // expected-note@-1 {{supported operands are 'std::optional' and 'std::expected'}}
}

std::optional<int> in_global_init = maybe_int(true)??; // expected-error {{the error propagation operator '??' can only be used inside a function body}}

struct S {
  int x = maybe_int(true)??; // expected-error {{the error propagation operator '??' can only be used inside a function body}}
};

// The conditional operator keeps working.
int cond(bool a, bool b) { return a ? 1 : b ? 2 : 3; }
int cond2(int *p) { return p ? *p : 0; }
