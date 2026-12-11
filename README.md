# clang-p2996 (fork)

A personal fork of [bloomberg/clang-p2996](https://github.com/bloomberg/clang-p2996) — LLVM/Clang
with experimental C++26 reflection ([P2996](https://wg21.link/p2996)) — extended with additional
experimental language features. Each added feature is opt-in behind its own `-f` flag, so with no
extra flags the compiler behaves like the upstream fork.

> **Experimental.** No stability or compatibility guarantees, no support. Expect sharp edges and
> crashes. Pin an exact [release tag](#using-this-compiler) instead of tracking a branch.

## What this fork adds

| Feature | Flag | Status | Docs |
|---|---|---|---|
| Reflection and related proposals (P2996, P1306, P3096, P3394, P3491) | `-freflection` / `-freflection-latest` | inherited from Bloomberg | [P2996.md](P2996.md) |
| Metaclasses, `class(M) C { ... }` (P0707-style), built on reflection and member injection | `-fmetaclasses` (requires `-freflection`) | experimental, usable | [docs/metaclasses.md](docs/metaclasses.md) |
| Code injection with token sequences `^^{ ... }`, `\(e)`, `\id(...)`, `\tokens(t)`, `queue_injection`, `queue_injection_after_class` (P3294-style) | `-fmetaclasses` | experimental | [docs/metaclasses.md](docs/metaclasses.md) |
| Error propagation operator `e??` for `std::optional` and `std::expected` | `-ferror-propagation` (name provisional) | prototype | [docs/error-propagation.md](docs/error-propagation.md) |
| Postfix `co_await`, `expr.co_await` | `-fpostfix-coawait` | prototype | [docs/postfix-coawait.md](docs/postfix-coawait.md) |

Known limitations of the fork's own features are collected in [docs/limitations.md](docs/limitations.md).

On top of that the fork carries bug fixes that are independent of any feature (Microsoft ABI
mangling of reflections used as template arguments, `ASTWriter` robustness when modules are
combined with reflection, a CodeGen `EmitDeferred` crash, a `<meta>` library fix). They live on
`fix/*` branches so they can be offered upstream separately.

## Branches

| Branch | Purpose |
|---|---|
| `main` | The fork's stable line: Bloomberg's `p2996` plus every feature that is ready. Releases are tagged here. |
| `p2996` | Mirror of `bloomberg/clang-p2996:p2996`. Fast-forward only, never commit here. |
| `feature/<name>` | One branch per language feature, based on `main`. |
| `fix/<topic>` | Bug fixes that do not belong to a feature. |

Projects that consume this compiler: see [docs/CONSUMING.md](docs/CONSUMING.md).

Details, the checklist for adding a feature and the upstream-sync procedure are in
[FORK.md](FORK.md).

## Using this compiler

Use a tag from the Releases page (`vYYYY.MM.N`) or a full commit SHA; do not follow a branch.

```bash
git clone --branch <tag> --depth 1 https://github.com/broly/clang-p2996
cmake -G Ninja -S clang-p2996/llvm -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DLLVM_ENABLE_PROJECTS="clang;lld" \
  -DLLVM_ENABLE_RUNTIMES="libcxx;libcxxabi;libunwind"
ninja -C build clang cxx
```

Compile with `-std=c++26 -freflection` and any feature flags from the table above.

## License

Same as LLVM: Apache 2.0 with LLVM exceptions, see [LICENSE.TXT](LICENSE.TXT). Reflection support is
the work of the Bloomberg contributors to
[clang-p2996](https://github.com/bloomberg/clang-p2996); see their repository for the
project background.
