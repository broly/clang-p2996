# Error propagation operator `e??`

Experimental, off by default. Enable with `-ferror-propagation` (`__has_feature(error_propagation)`).
It does not need `-freflection`. With the flag off the compiler behaves exactly like upstream.

## Syntax and meaning

```c++
std::expected<Config, Error> load(std::string_view path) {
  std::string text = read_file(path)??;     // returns early on failure
  Config cfg       = parse(text)??.finish(); // postfix, chains like '.' and '->'
  return cfg;
}
```

`e??` is a postfix operator with the precedence of `++`, so it chains with `.` and `->` and the
chain is evaluated left to right, leaving at the first failing step:

```c++
auto result = foo()??.bar()??.baz()??;   // each step returns optional or expected
```

Each step must return an `optional` or an `expected`, and all of them must be convertible to the
function's own return type (an `optional` is never converted to an `expected`, as in Rust).

**Precedence with `co_await`.** In Rust `.await?` reads left to right; in C++ `co_await` is a unary
operator that binds *looser* than a postfix one, so `co_await x??` is `co_await (x??)`. Write
`(co_await x)??`.

The two `?` must be adjacent (`? ?` is
not the operator, and `a ? b : c` is unaffected). It is rewritten in Sema into a GNU statement
expression:

```c++
({ auto&& __try_value = e;
   if (!__try_value) return <failure of __try_value>;
   *fwd(__try_value); })
```

| Operand | Failure value returned | Success value |
|---|---|---|
| `std::optional<T>` | `std::nullopt` | `*fwd(v)` |
| `std::expected<T, E>` | `std::unexpected(fwd(v).error())` | `*fwd(v)` |

`fwd` is `std::move` when the operand is an rvalue and the identity when it is an lvalue, so
`x??` on a named variable never moves out of `x`; it copies the contained value.

The `return` is an ordinary return statement, so the function's return type decides whether the
failure converts: `std::nullopt` into any `std::optional<U>`, `std::unexpected<E>` into any
`std::expected<U, G>` with `G` constructible from `E`. If it does not convert, the diagnostic is
*cannot propagate the failure of 'X' from a function returning 'Y'*. In a lambda the `return`
leaves the lambda, not the enclosing function.

## Custom types: `std::try_traits`

`std::optional` and `std::expected` are built in. Any other type opts in by
specializing `std::try_traits`, declared in `<try_traits>`, a header that ships
in the compiler's resource directory (no extension, like `<coroutine>`). The
primary template is declared but not defined, so a type without a
specialization is rejected with a note pointing here.

```c++
#include <try_traits>

template <class T> struct Result { /* ... */ };

template <class T> struct std::try_traits<Result<T>> {
  static bool has_value(const Result<T>& r);                  // continue?
  template <class R> static decltype(auto) value(R&& r);      // success value
  template <class R> static auto residual(R&& r);             // what to return
};
```

The key is the operand type without reference and cv-qualifiers. `e??` means:
`auto&& t = e; if (!has_value(t)) return residual(fwd(t)); value(fwd(t))`,
where `fwd` keeps an lvalue operand an lvalue and turns an rvalue into an
xvalue. Inside a coroutine the exit is `co_return`. The residual must convert
to the function's return type, so the return type typically has a converting
constructor from it (like `std::expected` from `std::unexpected`).

A specialization takes precedence over the built-in support. Pointers are not
supported by default; a `try_traits<T*>` whose `residual` is `nullptr` opts them
in (see `clang/test/SemaCXX/error-propagation-traits.cpp`). In C++20,
`std::propagates_to<Operand, Ret>` tests whether `Operand??` can appear in a
function returning `Ret`.

## Where it is allowed

Only inside a function body (including lambdas) that has an explicit return type: with `auto`
(or `decltype(auto)`) the failure value, say `std::nullopt`, would take part in the deduction of
every `return`, so `??` is rejected there. Not at namespace scope or in default member
initializers. Pointers and other types
are rejected with *type 'T' does not support the error propagation operator*: a null pointer has
no natural failure value to return, so wrap it (`maybe(p)??`) or write the check.

## Coroutines

In a coroutine the failure is delivered with `co_return`, so the promise receives it:

```c++
Task<Config, Error> load(std::string_view path) {   // promise: return_value(std::expected<Config, Error>)
  auto text = co_await read_file(path);              // suspends
  Config cfg = parse(text)??;                        // on failure: co_return std::unexpected(...)
  co_return cfg;
}
```

`return_value` decides what is accepted, so the function's own return type does not have to be an
`std::expected`; an error type convertible to the promise's is fine. A promise with only
`return_void` rejects `??` with the usual "no member named 'return_value'" error. `??` may follow a
`co_await` or be the first statement.

Clang learns that a function is a coroutine at its first `co_*` keyword, which can come after the
first `??`. To cope, a function whose return type has a `promise_type` member is treated as a
coroutine from the start. A return type that becomes a coroutine type only through a
`std::coroutine_traits` specialization is recognised once a `co_*` keyword has been seen; put
`??` after it, or give the type a `promise_type` member.

## Templates

When the operand or the enclosing function's return type is dependent, the operator stays in the
AST as a `UnaryOperator` with opcode `UO_Try` and is rebuilt (and rewritten) when the template is
instantiated. A `UO_Try` node never reaches CodeGen or the constant evaluator.

## Limitations (prototype)

- The result is a prvalue (the value of a statement expression), not an lvalue: `(*p)??` style
  access that must alias the contained object is not possible. A dedicated AST node would lift
  this.
- The two supported operand types are recognised by name in namespace `std`; there is no
  customization point yet.
- The contained value is moved once more than strictly necessary: the result of a statement
  expression is a prvalue that is not subject to guaranteed copy elision. For types with an
  expensive move this is measurable.
- Temporaries of the operand live until the end of the full expression, as for any statement
  expression; on the failure path they are destroyed by the `return`.
- `??` is lexed as two `?` tokens, so `??)`, `??>` and `??-` would be trigraphs. With
  `-ferror-propagation` trigraphs are therefore off by default, also in the strict C++11/14 modes
  where they are normally on, and the "trigraph ignored" warning is not issued. An explicit
  `-ftrigraphs` still turns them on, and then `f(g()??)` is `f(g()]`.
- **`constexpr`:** the success path is a constant expression, the failure path is not yet. The
  evaluator cannot leave a statement expression with a `return` (a long-standing FIXME in
  `ExprConstant.cpp`), so `static_assert(!f(-1).has_value())` is rejected with "this use of
  statement expressions is not supported in a constant expression".
- Tooling that does not run this compiler (clangd built from upstream, IDEs) will not parse `??`.

## Implementation notes

| Piece | Where |
|---|---|
| Flag | `LangOptions.def`, `Options.td`, `Features.def`, driver `Clang.cpp` |
| Parsing | `ParsePostfixExpressionSuffix` in `ParseExpr.cpp` (`tok::question` case) |
| Sema | `BuildErrorPropagationExpr` in `lib/Sema/SemaErrorPropagation.cpp`, called from `Sema::BuildUnaryOp` |
| Dependent form | `UO_Try` in `OperationKinds.def` |
| Tests | `clang/test/SemaCXX/error-propagation*.cpp`, `clang/test/CodeGenCXX/error-propagation.cpp`, `clang/test/Driver/error-propagation.c` |

## Example: an `anyhow`-style error library

[`docs/examples/anyhow.hpp`](examples/anyhow.hpp) is a small C++23 take on Rust's `anyhow`, built
on `std::expected` and `??` (no further compiler support): a type-erased `anyhow::Error` that any
error converts into, `context` / `with_context` for `expected` and `optional`, `bail`, `ensure`,
`format_err`, the error chain, `downcast_ref`, and `{}` / `{:#}` / `{:?}` formatting.
[`anyhow_demo.cpp`](examples/anyhow_demo.cpp) exercises all of it with 34 self-checks:

```
clang++ -std=c++23 -ferror-propagation docs/examples/anyhow_demo.cpp -o anyhow_demo && ./anyhow_demo
```

