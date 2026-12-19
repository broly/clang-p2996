// A small C++23 take on Rust's `anyhow`, built on std::expected and the error
// propagation operator '??' (-ferror-propagation). Library only: the compiler
// needs no support beyond '??'. Example code, not production code.
//
//   Rust                                  here
//   ------------------------------------  ----------------------------------------
//   anyhow::Result<T>                     anyhow::Result<T>  (std::expected<T, Error>)
//   anyhow::Error  (From<E> for any E)    anyhow::Error      (implicit from any error)
//   res.context("...")?                   (res | context("..."))??
//   res.with_context(|| ...)?             (res | with_context([&]{ ... }))??
//   opt.context("...")?                   (opt | context("..."))??
//   bail!("...")                          return bail("...");
//   ensure!(cond, "...")                  ensure(cond, "...")??;
//   anyhow!("...")                        format_err("...")
//   err.chain(), err.root_cause()         err.chain(), err.root_cause()
//   err.downcast_ref::<T>(), err.is::<T>  err.downcast_ref<T>(), err.is<T>()
//   {}   {:#}   {:?}                      {}   {:#}   {:?}   (std::format)
#pragma once

#include <any>
#include <concepts>
#include <expected>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>
#include <utility>
#include <vector>

namespace anyhow {

class Error {
  struct Node {
    std::string message;
    std::any payload;                    // the original error object, if copyable
    std::shared_ptr<const Node> source;  // the cause
  };
  std::shared_ptr<const Node> head_;

  struct Private {};
  Error(Private, std::shared_ptr<const Node> n) : head_(std::move(n)) {}

  template <class E> static std::string describe(const E &e) {
    if constexpr (requires { e.what(); })
      return std::string(e.what());
    else if constexpr (requires { e.message(); })
      return std::string(e.message());
    else if constexpr (std::convertible_to<const E &, std::string_view>)
      return std::string(std::string_view(e));
    else if constexpr (std::is_default_constructible_v<std::formatter<E, char>>)
      return std::format("{}", e);
    else
      return typeid(E).name();
  }

public:
  // The equivalent of `impl From<E> for anyhow::Error`: any error converts
  // implicitly, which is what lets '??' turn expected<T, E> into Result<U>.
  template <class E>
    requires(!std::same_as<std::remove_cvref_t<E>, Error>)
  Error(E &&e) {
    using D = std::remove_cvref_t<E>;
    auto n = std::make_shared<Node>();
    n->message = describe(e);
    if constexpr (std::copy_constructible<D>)
      n->payload = D(std::forward<E>(e));
    head_ = std::move(n);
  }

  static Error msg(std::string m) {
    auto n = std::make_shared<Node>();
    n->message = std::move(m);
    return Error(Private{}, std::move(n));
  }

  // Wrap this error in a layer of context; the old error becomes its cause.
  Error context(std::string c) const {
    auto n = std::make_shared<Node>();
    n->payload = c;
    n->message = std::move(c);
    n->source = head_;
    return Error(Private{}, std::move(n));
  }

  // The outermost message (`{}` in Rust).
  const std::string &message() const { return head_->message; }

  // Outermost first, root cause last.
  std::vector<std::string> chain() const {
    std::vector<std::string> out;
    for (const Node *n = head_.get(); n; n = n->source.get())
      out.push_back(n->message);
    return out;
  }
  std::string root_cause() const { return chain().back(); }

  // `{:#}`: "outer: inner: root".
  std::string alternate() const {
    std::string s;
    for (auto &m : chain())
      s += (s.empty() ? "" : ": ") + m;
    return s;
  }

  // `{:?}`: the message, then "Caused by:" with the numbered causes.
  std::string debug() const {
    auto c = chain();
    std::string s = c.front();
    if (c.size() > 1) {
      s += "\n\nCaused by:";
      for (size_t i = 1; i < c.size(); ++i)
        s += c.size() == 2 ? "\n    " + c[i]
                           : std::format("\n    {}: {}", i - 1, c[i]);
    }
    return s;
  }

  // Finds the first layer, outermost first, that is a T.
  template <class T> const T *downcast_ref() const {
    for (const Node *n = head_.get(); n; n = n->source.get())
      if (const T *p = std::any_cast<T>(&n->payload))
        return p;
    return nullptr;
  }
  template <class T> bool is() const { return downcast_ref<T>() != nullptr; }
};

template <class T> using Result = std::expected<T, Error>;

// ---- bail! / ensure! / anyhow! ---------------------------------------------

template <class... A>
Error format_err(std::format_string<A...> f, A &&...a) {
  return Error::msg(std::format(f, std::forward<A>(a)...));
}
template <class... A>
std::unexpected<Error> bail(std::format_string<A...> f, A &&...a) {
  return std::unexpected(format_err(f, std::forward<A>(a)...));
}
// ensure!(cond, ...) is `ensure(cond, ...)??;`. The message is formatted even
// when the condition holds (Rust's macro is lazy); keep it cheap.
template <class... A>
Result<void> ensure(bool cond, std::format_string<A...> f, A &&...a) {
  if (cond)
    return {};
  return bail(f, std::forward<A>(a)...);
}

// ---- .context() / .with_context() ------------------------------------------

namespace detail {
template <class C> struct Context { C value; };
template <class F> struct WithContext { F fn; };

template <class T> inline constexpr bool is_expected = false;
template <class T, class E> inline constexpr bool is_expected<std::expected<T, E>> = true;
template <class T> inline constexpr bool is_optional = false;
template <class T> inline constexpr bool is_optional<std::optional<T>> = true;

template <class C> std::string text(C &&c) {
  if constexpr (std::convertible_to<C, std::string_view>)
    return std::string(std::string_view(c));
  else
    return std::format("{}", c);
}
template <class A> std::string layer(A &a) {
  if constexpr (requires { a.fn; })
    return text(a.fn());  // with_context: only evaluated on failure
  else
    return text(a.value);
}

template <class R, class A> auto apply(R &&r, A &a) {
  using D = std::remove_cvref_t<R>;
  if constexpr (is_optional<D>) {
    using T = typename D::value_type;
    if (r)
      return Result<T>(std::forward<R>(r).value());
    return Result<T>(std::unexpected(Error::msg(layer(a))));
  } else {
    using T = typename D::value_type;
    if (r) {
      if constexpr (std::is_void_v<T>)
        return Result<void>();
      else
        return Result<T>(*std::forward<R>(r));
    }
    return Result<T>(std::unexpected(Error(std::forward<R>(r).error()).context(layer(a))));
  }
}

// Found by ADL through the adaptor types, which live in this namespace.
template <class R, class C>
  requires(is_expected<std::remove_cvref_t<R>> || is_optional<std::remove_cvref_t<R>>)
auto operator|(R &&r, Context<C> c) {
  return apply(std::forward<R>(r), c);
}
template <class R, class F>
  requires(is_expected<std::remove_cvref_t<R>> || is_optional<std::remove_cvref_t<R>>)
auto operator|(R &&r, WithContext<F> c) {
  return apply(std::forward<R>(r), c);
}

} // namespace detail

template <class C> auto context(C &&c) {
  return detail::Context<std::decay_t<C>>{std::forward<C>(c)};
}
template <class F> auto with_context(F &&f) {
  return detail::WithContext<std::decay_t<F>>{std::forward<F>(f)};
}

} // namespace anyhow

// ---- std::format support: {}  {:#}  {:?} -----------------------------------

template <> struct std::formatter<anyhow::Error> {
  enum class Mode { Plain, Alternate, Debug } mode = Mode::Plain;
  constexpr auto parse(std::format_parse_context &ctx) {
    auto it = ctx.begin();
    for (; it != ctx.end() && *it != '}'; ++it) {
      if (*it == '#') mode = Mode::Alternate;
      else if (*it == '?') mode = Mode::Debug;
    }
    return it;
  }
  auto format(const anyhow::Error &e, std::format_context &ctx) const {
    switch (mode) {
    case Mode::Alternate: return std::format_to(ctx.out(), "{}", e.alternate());
    case Mode::Debug: return std::format_to(ctx.out(), "{}", e.debug());
    default: return std::format_to(ctx.out(), "{}", e.message());
    }
  }
};
