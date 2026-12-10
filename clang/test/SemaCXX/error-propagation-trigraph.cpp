// '??)', '??>', '??;' ... after an expression are the error propagation
// operator, not trigraphs, in every language mode (strict C++11/14 enable
// trigraphs by default, C++17 warns about them).
// RUN: %clang_cc1 -std=c++17 -ferror-propagation -fsyntax-only -verify %s
// RUN: %clang_cc1 -std=c++14 -ferror-propagation -fsyntax-only -verify %s
// RUN: %clang_cc1 -std=c++11 -ferror-propagation -fsyntax-only -verify %s
// expected-no-diagnostics

namespace std {
struct nullopt_t { explicit nullopt_t(int) {} };
extern const nullopt_t nullopt;
template <class T> class optional {
  bool has;
  T val;

public:
  optional(nullopt_t) : has(false), val() {}
  optional(T v) : has(true), val(v) {}
  explicit operator bool() const { return has; }
  T &operator*() & { return val; }
  T &&operator*() && { return static_cast<T &&>(val); }
};
} // namespace std

std::optional<int> maybe_int(bool b);

std::optional<int> in_parens(bool b) { return (maybe_int(b)??); }
std::optional<int> in_call(bool b) { return std::optional<int>(maybe_int(b)??); }
std::optional<int> in_condition(bool b) {
  if (maybe_int(b)??)
    return 1;
  return 2;
}
std::optional<int> before_greater(bool b) { return maybe_int(b)??>0; }
