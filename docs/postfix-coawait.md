# Postfix `co_await`: `expr.co_await`

Flag: `-fpostfix-coawait` (off by default; `__has_feature(postfix_coawait)`). Needs C++20
coroutines. With the flag off the compiler behaves like upstream.

## Syntax and meaning

```c++
Task<int> f() {
  int a = fetch().co_await;                 // same as (co_await fetch())
  auto n = open().co_await.read().co_await.size();   // chains without parentheses
  co_return a;
}
```

`e.co_await` is exactly `co_await e`; only the parsing differs. It is a postfix operator of the
same precedence as `.member`, so `a.co_await.b` is `(co_await a).b`, while the prefix
`co_await a.b` stays `co_await (a.b)`. The prefix form keeps working, also with the flag on. Only
`.` is accepted, not `->`.

It exists for the same reason as Rust's `.await`: a chain of awaitable calls reads left to right
instead of needing a pair of parentheses per step. It also combines with
[`e??`](error-propagation.md): `fetch().co_await??` is `(co_await fetch())??`, which the prefix
form cannot write without parentheses.

## Limitations

Maintained in [limitations.md](limitations.md) (entries `PC-*`).

## Implementation notes

`Parser::ParsePostfixExpressionSuffix`, `tok::period` case: after the `.`, if the next token is
`co_await` and the flag is on, the operand is passed to `Sema::ActOnCoawaitExpr` and the suffix
loop continues. Everything after that (awaiter lookup, coroutine context checks, templates) is the
existing code. Tests: `clang/test/SemaCXX/postfix-coawait.cpp`, `clang/test/Driver/postfix-coawait.c`.
