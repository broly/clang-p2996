# Known limitations of the fork's own features

One file for every limitation of the features added on top of Bloomberg's `p2996`. When a
limitation is found, fixed or changed, edit it here (in the same commit as the code). Details and
rationale live in each feature's `docs/<name>.md`.

Format: **what** — why — workaround (if any).

## Error propagation `e??` (`-ferror-propagation`, [docs](error-propagation.md))

| # | Limitation | Why | Workaround |
|---|---|---|---|
| EP-1 | The result of `e??` is a prvalue, never an lvalue; no aliasing of the contained object. | Implemented as a GNU statement expression, whose value is a prvalue. | Copy: `int v = e??;`. A dedicated AST node would lift this. |
| EP-2 | One extra move of the value per `??`. | Same: no guaranteed copy elision out of a statement expression. | None; measurable only for types with an expensive move. |
| EP-3 | `constexpr`: the failure path is not a constant expression. | `ExprConstant.cpp` cannot leave a statement expression with `return` (upstream FIXME). | Success path works; test the failure path at run time. |
| EP-4 | Not usable in a function with a deduced return type (`auto`, `decltype(auto)`, trailing `auto`), also lambdas without `-> T`. | Clang re-deduces at every `return`; the failure value would take part in the deduction. | Spell the return type. |
| EP-5 | Not usable outside a function body (default member initializers, global initializers). | There is no function to return from. | Move the code into a function. |
| EP-6 | `co_await x??` parses as `co_await (x??)`. | `co_await` is a unary operator, `??` is postfix. | `(co_await x)??`, or the postfix `.co_await` of `-fpostfix-coawait`. |
| EP-7 | `??` is two `?` tokens, so `??)`, `??>`, `??-` ... are trigraphs. Trigraphs are off by default under the flag, also in strict C++11/14. | Lexer level. | An explicit `-ftrigraphs` brings them back, and then `f(g()??)` is `f(g()]`. |
| EP-8 | Only `std::optional`, `std::expected` (by name, in `std`) and types with a `std::try_traits` specialization. Pointers are not dereferenced unless the user specializes `try_traits<T*>`. | No natural failure value for a pointer. | Specialize `std::try_traits`. |
| EP-9 | The failure value of a `try_traits` residual must convert to the function's return type. | It is `return`ed (or `co_return`ed). | Give the return type a converting constructor. |
| EP-10 | Tooling that does not run this compiler (upstream clangd, IDEs, UnrealHeaderTool) does not parse `??`. | Front-end extension. | Use this compiler's clangd; keep `??` out of headers parsed by such tools. |

## Postfix `co_await` `e.co_await` (`-fpostfix-coawait`, [docs](postfix-coawait.md))

| # | Limitation | Why | Workaround |
|---|---|---|---|
| PC-1 | Only `.co_await`; `p->co_await` is not accepted. | Deliberate: the operand of `co_await` is the object, not a pointer to it. | `(*p).co_await`. |
| PC-2 | Needs coroutines enabled (C++20, or `-fcoroutines-ts`). | `co_await` is a keyword only then. | — |
| PC-4 | Tooling that does not run this compiler (upstream clangd, IDEs) will not parse `e.co_await`. | Front-end extension. | Use this compiler's clangd. |
