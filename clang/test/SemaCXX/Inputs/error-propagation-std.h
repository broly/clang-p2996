// Minimal stand-ins for std::optional and std::expected, enough for the
// error propagation operator tests (the real library is not available to
// clang/test). The operator recognises the class templates by name in
// namespace std, like the real ones.
#ifndef ERROR_PROPAGATION_STD_H
#define ERROR_PROPAGATION_STD_H

inline void *operator new(decltype(sizeof(0)), void *p) noexcept { return p; }

namespace std {

template <class T> constexpr T &&move(T &t) noexcept { return static_cast<T &&>(t); }

struct nullopt_t {
  explicit constexpr nullopt_t(int) {}
};
inline constexpr nullopt_t nullopt{0};

template <class T> class optional {
  bool has;
  union {
    char dummy;
    T val;
  };

public:
  constexpr optional(nullopt_t) : has(false), dummy() {}
  constexpr optional(T v) : has(true), val(static_cast<T &&>(v)) {}
  optional(const optional &o) : has(o.has), dummy() {
    if (has)
      ::new (static_cast<void *>(&val)) T(o.val);
  }
  optional(optional &&o) : has(o.has), dummy() {
    if (has)
      ::new (static_cast<void *>(&val)) T(static_cast<T &&>(o.val));
  }
  ~optional() {
    if (has)
      val.~T();
  }
  constexpr explicit operator bool() const { return has; }
  constexpr bool has_value() const { return has; }
  constexpr T &operator*() & { return val; }
  constexpr const T &operator*() const & { return val; }
  constexpr T &&operator*() && { return static_cast<T &&>(val); }
};

template <class E> class unexpected {
  E e;

public:
  constexpr explicit unexpected(E v) : e(v) {}
  constexpr const E &error() const & { return e; }
};
template <class E> unexpected(E) -> unexpected<E>;

template <class T, class E> class expected {
  bool ok;
  union {
    T val;
    E err;
  };

public:
  constexpr expected(T v) : ok(true), val(v) {}
  template <class G>
    requires __is_constructible(E, const G &)
  constexpr expected(unexpected<G> u) : ok(false), err(u.error()) {}
  constexpr explicit operator bool() const { return ok; }
  constexpr bool has_value() const { return ok; }
  constexpr T &operator*() & { return val; }
  constexpr T &&operator*() && { return static_cast<T &&>(val); }
  constexpr E &error() & { return err; }
  constexpr E &&error() && { return static_cast<E &&>(err); }
};

template <class E> class expected<void, E> {
  bool ok;
  E err;

public:
  constexpr expected() : ok(true), err() {}
  template <class G>
    requires __is_constructible(E, const G &)
  constexpr expected(unexpected<G> u) : ok(false), err(u.error()) {}
  constexpr explicit operator bool() const { return ok; }
  constexpr bool has_value() const { return ok; }
  constexpr void operator*() const {}
  constexpr E &error() & { return err; }
  constexpr E &&error() && { return static_cast<E &&>(err); }
};

} // namespace std

#endif
