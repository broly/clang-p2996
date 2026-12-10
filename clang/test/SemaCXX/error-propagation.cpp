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
  // expected-note@-1 {{supported operands are 'std::optional', 'std::expected' and types with a 'std::try_traits' specialization (include <try_traits>)}}
}

std::optional<int> in_global_init = maybe_int(true)??; // expected-error {{the error propagation operator '??' can only be used inside a function body}}

struct S {
  int x = maybe_int(true)??; // expected-error {{the error propagation operator '??' can only be used inside a function body}}
};

// Rust-style patterns ------------------------------------------------------

// Result<(), E>: an expected<void, E> operand used as a statement.
std::expected<void, int> maybe_void(bool);
std::expected<int, int> void_statement(bool b) {
  maybe_void(b)??;
  (b ? maybe_void(b) : maybe_void(!b))??;
  return 1;
}

// Chains and nesting: 'a()??.b()??' and '(x??)??' for optional<optional<T>>.
struct Inner { std::optional<int> get() const; };
std::optional<Inner> maybe_inner(bool);
std::optional<int> chain(bool b) { return maybe_inner(b)??.get()??; }
std::optional<std::optional<int>> maybe_nested(bool);
std::optional<int> nested(bool b) { return (maybe_nested(b)??)??; }

// Short circuit, conditional operator, loops, conditions and switch.
std::optional<int> shapes(bool c, std::optional<int> o) {
  bool r = c && maybe_int(c)?? > 0;
  int a = c ? maybe_int(c)?? : 2;
  int b = c ? 2 : maybe_int(c)??;
  int d = (o??) ? 1 : 2;
  for (int i = 0; i < maybe_int(c)??; ++i) {}
  while (auto v = maybe_int(c)??) { break; }
  if (maybe_int(c)?? > 0) {}
  switch (maybe_int(c)??) { case 0: break; }
  return r + a + b + d;
}

// 'a ? b : c' with no '??' is untouched even next to '?' tokens.
int ternary_chain(int *p, int *q) { return p ? q ? 1 : 2 : 3; }

// A converting error type, a type-erased one, and a failing conversion.
struct IoError { int code; };
struct MyError { MyError(IoError); };
std::expected<int, IoError> io(bool);
std::expected<int, MyError> from_io(bool b) { return io(b)??; }
struct NoConv {};
std::expected<int, NoConv> no_conv(bool b) {
  return io(b)??; // expected-error {{cannot propagate the failure of 'std::expected<int, IoError>' from a function returning 'std::expected<int, NoConv>'}}
}

// A different Try family is not converted, as in Rust (Option into Result).
std::expected<int, int> opt_in_expected(std::optional<int> o) {
  return o??; // expected-error {{cannot propagate the failure of 'std::optional<int>' from a function returning 'std::expected<int, int>'}}
}

// 'main' returns int: nothing to propagate into.
int main() {
  return maybe_int(true)??; // expected-error {{cannot propagate the failure of 'std::optional<int>' from a function returning 'int'}}
}

// constexpr: the success path is a constant expression; the failure path is
// not yet, because the evaluator cannot leave a statement expression with a
// 'return' (a known FIXME of ExprConstant.cpp).
constexpr std::expected<int, int> cg(int v) {
  if (v > 0)
    return v;
  return std::unexpected(-1);
}
constexpr std::expected<int, int> cf(int v) { return cg(v)?? + 1; } // expected-note {{this use of statement expressions is not supported in a constant expression}}
static_assert(cf(1).has_value());
static_assert(!cf(-1).has_value()); // expected-error {{static assertion expression is not an integral constant expression}} \
                                    // expected-note {{in call to 'cf(-1)'}}

// The conditional operator keeps working.
int cond(bool a, bool b) { return a ? 1 : b ? 2 : 3; }
int cond2(int *p) { return p ? *p : 0; }
