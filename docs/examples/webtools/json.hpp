// A small JSON value and parser. The parser is a showcase of '??' on
// std::expected; the lookups return `Ref<T>`, which `std::try_traits` (at the end
// of this file) opts into '??'.
#pragma once
#include "anyhow.hpp"

#include <charconv>
#include <cmath>
#include <map>
#include <try_traits>
#include <variant>

namespace json {
using anyhow::Error;
using anyhow::Result;

// A lookup result: points into a document and keeps it alive, so it stays valid
// even when it was taken from a temporary. `r??` yields the value, or leaves the
// function with an anyhow error (see the try_traits specialization below).
template <class T> struct Ref {
  const T *p = nullptr;
  std::shared_ptr<const void> keep;
  std::string what = "value";
};

struct Value;
using Array = std::vector<Value>;
using Object = std::map<std::string, Value, std::less<>>;
struct Node {
  std::variant<std::nullptr_t, bool, double, std::string, Array, Object> v;
};

// An immutable JSON document. Copying a Value shares it, which is also what
// keeps the chain `doc.find("a")??.find("b")??` safe: '??' yields a prvalue
// copy of the intermediate, and the Ref taken from it owns its document.
struct Value {
  std::shared_ptr<const Node> n;
  Value() : n(std::make_shared<const Node>()) {}
  Value(std::nullptr_t) : Value() {}
  Value(bool b) : n(std::make_shared<const Node>(Node{b})) {}
  Value(double d) : n(std::make_shared<const Node>(Node{d})) {}
  Value(int i) : Value(double(i)) {}
  Value(const char *s) : n(std::make_shared<const Node>(Node{std::string(s)})) {}
  Value(std::string s) : n(std::make_shared<const Node>(Node{std::move(s)})) {}
  Value(Array a) : n(std::make_shared<const Node>(Node{std::move(a)})) {}
  Value(Object o) : n(std::make_shared<const Node>(Node{std::move(o)})) {}

  template <class T> Ref<T> as(const char *what) const { return {std::get_if<T>(&n->v), n, what}; }

  // Lookups: a null Ref when absent or of another kind.
  Ref<Value> find(std::string_view key) const {
    if (auto *o = std::get_if<Object>(&n->v))
      if (auto it = o->find(key); it != o->end()) return {&it->second, n, ""};
    return {nullptr, n, std::format("key '{}'", key)};
  }
  Ref<Value> at(size_t i) const {
    auto *a = std::get_if<Array>(&n->v);
    return {a && i < a->size() ? &(*a)[i] : nullptr, n, std::format("element {}", i)};
  }
  Ref<std::string> as_string() const { return as<std::string>("string"); }
  Ref<double> as_number() const { return as<double>("number"); }
  Ref<Array> as_array() const { return as<Array>("array"); }

  std::string dump() const {
    struct V {
      std::string operator()(std::nullptr_t) const { return "null"; }
      std::string operator()(bool b) const { return b ? "true" : "false"; }
      std::string operator()(double d) const {
        return d == std::floor(d) && std::abs(d) < 1e15 ? std::format("{}", long(d)) : std::format("{}", d);
      }
      std::string operator()(const std::string &s) const {
        std::string o = "\"";
        for (char c : s) {
          if (c == '"' || c == '\\') o += '\\';
          o += c == '\n' ? std::string("\\n") : std::string(1, c);
        }
        return o + '"';
      }
      std::string operator()(const Array &a) const {
        std::string o = "[";
        for (size_t i = 0; i < a.size(); ++i) o += (i ? "," : "") + a[i].dump();
        return o + "]";
      }
      std::string operator()(const Object &m) const {
        std::string o = "{";
        bool first = true;
        for (auto &[k, x] : m) { o += (first ? "" : ",") + Value(k).dump() + ":" + x.dump(); first = false; }
        return o + "}";
      }
    };
    return std::visit(V{}, n->v);
  }
};

class Parser {
  std::string_view s_;
  size_t i_ = 0;

  void skip_ws() { while (i_ < s_.size() && std::isspace((unsigned char)s_[i_])) ++i_; }
  Error fail(std::string what) const { return Error::msg(std::format("{} at offset {}", what, i_)); }
  Result<void> expect(char c) {
    skip_ws();
    if (i_ >= s_.size() || s_[i_] != c) return std::unexpected(fail(std::format("expected '{}'", c)));
    ++i_;
    return {};
  }
  Result<std::string> string() {
    expect('"')??;
    std::string out;
    while (i_ < s_.size() && s_[i_] != '"') {
      char c = s_[i_++];
      if (c == '\\' && i_ < s_.size()) {
        char e = s_[i_++];
        c = e == 'n' ? '\n' : e == 't' ? '\t' : e;
      }
      out += c;
    }
    expect('"')??;
    return out;
  }

public:
  explicit Parser(std::string_view s) : s_(s) {}

  Result<Value> value() {
    skip_ws();
    if (i_ >= s_.size()) return std::unexpected(fail("unexpected end of input"));
    char c = s_[i_];
    if (c == '{') {
      ++i_;
      Object o;
      skip_ws();
      if (i_ < s_.size() && s_[i_] == '}') { ++i_; return Value(std::move(o)); }
      for (;;) {
        std::string key = string()??;
        expect(':')??;
        o[std::move(key)] = value()??;
        skip_ws();
        if (i_ < s_.size() && s_[i_] == ',') { ++i_; continue; }
        expect('}')??;
        return Value(std::move(o));
      }
    }
    if (c == '[') {
      ++i_;
      Array a;
      skip_ws();
      if (i_ < s_.size() && s_[i_] == ']') { ++i_; return Value(std::move(a)); }
      for (;;) {
        a.push_back(value()??);
        skip_ws();
        if (i_ < s_.size() && s_[i_] == ',') { ++i_; continue; }
        expect(']')??;
        return Value(std::move(a));
      }
    }
    if (c == '"') return Value(string()??);
    for (auto [word, val] : {std::pair<std::string_view, Value>{"true", true}, {"false", false}, {"null", nullptr}})
      if (s_.substr(i_, word.size()) == word) { i_ += word.size(); return val; }
    double d = 0;
    auto [p, ec] = std::from_chars(s_.data() + i_, s_.data() + s_.size(), d);
    if (ec != std::errc()) return std::unexpected(fail("invalid value"));
    i_ = size_t(p - s_.data());
    return Value(d);
  }
};

inline Result<Value> parse(std::string_view text) {
  Parser p(text);
  return p.value();
}
} // namespace json

// Opt-in: a Ref with a null pointer is the failure. The residual is an anyhow
// error, so any function returning anyhow::Result<T> (also a coroutine's
// Task<Result<T>>) can use '??' on lookups.
template <class T> struct std::try_traits<json::Ref<T>> {
  static bool has_value(const json::Ref<T> &r) { return r.p != nullptr; }
  template <class R> static const T &value(R &&r) { return *r.p; }
  template <class R> static std::unexpected<anyhow::Error> residual(R &&r) {
    return std::unexpected(anyhow::Error::msg(std::format("missing or mistyped JSON {}", r.what)));
  }
};
