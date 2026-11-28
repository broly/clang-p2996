# Working on this fork

How the branches are organised, how a new feature is added, and how upstream changes are pulled in.
The goal is to keep the diff against Bloomberg's `p2996` small and separable, so that new features
and upstream merges stay cheap.

## Branch model

```
bloomberg/p2996 ──► p2996 (mirror, fast-forward only)
                      │  merge
                      ▼
                    main ◄── feature/metaclasses
                      ▲ ◄──  feature/error-propagation
                      └────  fix/<topic>
```

| Branch | Rules |
|---|---|
| `p2996` | Exact mirror of `bloomberg/clang-p2996:p2996`. Updated only with `--ff-only`. |
| `main` | Default branch. What the game engine builds. Receives branches through pull requests; history is never rewritten. |
| `feature/<name>` | One language feature per branch, created from `main`. Rebase it on `main` freely until it is merged. |
| `fix/<topic>` | A bug fix that has nothing to do with a feature (compiler or libc++). Keeping it separate is what makes it possible to send it to Bloomberg or LLVM. |

Branch names do not contain a personal prefix; the repository has one maintainer.

Features that depend on each other are the exception to "created from `main`": base the dependent
one on the other feature branch and merge them in that order. Do this only for a real dependency.

## Adding a feature

1. `git switch -c feature/<name> main`
2. Gate it. Add `-f<name>` (`Options.td`, `LangOptions.def`), a `FEATURE(...)` entry in
   `Features.def` so `__has_feature(<name>)` works, and an error if it needs `-freflection` and that
   is missing. With the flag off the compiler must behave exactly like upstream.
3. Prefer new files over edits to shared ones. A new file never conflicts during an upstream merge;
   a hunk in `ExprConstantMeta.cpp` or `Parser.h` can. Keep edits to existing files small and
   localised.
4. Tests, in a place CI runs (see [CI](#ci)): `clang/test/` for parser, Sema and diagnostics tests
   (`-verify`), `libcxx/test/std/experimental/reflection/` for `<meta>` library behaviour. Include a
   negative (`.verify.cpp`) test for each diagnostic.
5. Docs in a new file, `docs/<name>.md`, with the flag, the syntax, the limitations and the
   implementation notes. Do not grow `P2996.md`: Bloomberg edits it too, and every edit is a future
   conflict. Leave a one-line pointer there.
6. Add a row to the feature table in `README.md`.
7. Open a pull request into `main`. Squash `WIP` and fix-up commits first, so every commit that
   lands is a logical, building step (see [commit style](#commit-style)).

## Syncing with Bloomberg

One-time setup:

```bash
git remote add bloomberg https://github.com/bloomberg/clang-p2996
```

Each sync:

```bash
git fetch bloomberg p2996
git switch p2996 && git merge --ff-only bloomberg/p2996 && git push origin p2996
git switch -c sync/$(date +%Y-%m) main
git merge p2996              # resolve conflicts here, then build and run the tests
```

Open a pull request from `sync/*` into `main`. `main` is merged into, never rebased, so commit SHAs
stay stable for anything that pins them. Open feature branches then pick up `main` with a rebase.

## Releases

A release is an annotated tag on `main`: `vYYYY.MM.N` (for example `v2026.11.0`), with a GitHub
Release that lists:

- the Bloomberg `p2996` commit it contains;
- the feature flags available and their status;
- known problems.

The engine's build pins a tag (or a full SHA), never a branch. Upgrading is then a deliberate,
testable step.

## Commit style

- Subject: `<Area>: <what changed>`, imperative, under about 72 characters. Areas in use:
  `Metaclasses`, `Sema`, `Parse`, `CodeGen`, `ASTWriter`, `MicrosoftMangle`, `libcxx <meta>`.
- Body: *why* first (the failure, the constraint), then what. Mention the test.
- No `WIP` commits on `main`. `WIP` is fine on a feature branch and is squashed before merge.
- One logical change per commit. A fix that is useful without the feature goes to a `fix/*` branch.

## CI

`.github/workflows/reflection.yml` is the reflection workflow. Things to change in it:

- It triggers on pushes to `p2996` and `ci` only. Add `main`; pull requests are already covered.
- The *Build Clang* step has `continue-on-error: true`, so a broken build still shows green until
  the next step fails. Remove it.
- It runs `clang/test/Reflection` only. The metaclass tests live under
  `libcxx/test/std/experimental/reflection`, so CI does not execute them. Either add a libc++ test
  step or move the compiler-level tests into `clang/test/`.
- A full LLVM build on a hosted runner is slow; use `ccache` or a self-hosted runner.

The tree also carries 48 inherited LLVM workflows. About two thirds of them are guarded with
`github.repository == 'llvm/llvm-project'` (or the `llvm` owner) and do nothing here; the rest can run
on the fork, so disable the unneeded ones in *Settings → Actions*.

## Migration status

The layout above was introduced on 2026-11-28. State of the one-time cleanup:

- [x] `main` created from `p2996` (which already holds the fork's own Oct-14 fixes), with this
      documentation, and with `feature/metaclasses`, `fix/codegen-emit-deferred` and
      `fix/libcxx-meta-make-signed` merged in. The compiler sources on `main` are identical to
      `a.selivanov/metaclasses` at `658a2bd`; only documentation differs.
- [x] The metaclasses stack was split: two commits unrelated to metaclasses became the `fix/*`
      branches, the other 14 were squashed into five logical commits plus one documentation commit.
- [x] Metaclasses documentation moved to [docs/metaclasses.md](docs/metaclasses.md);
      `queue_injection_after_class` is now documented.
- [ ] Make `main` the default branch (*Settings → General → Default branch*).
- [ ] Tag the first release (`v2026.11.0`) and point the engine at the tag, see
      [docs/CONSUMING.md](docs/CONSUMING.md).
- [ ] Reset `p2996` to `bloomberg/p2996` (force-push; do it after the engine no longer references
      `p2996`).
- [ ] Delete `a.selivanov/metaclasses`, `purpose` and `claude/friendly-bell-6rde7s` (the last is an
      ancestor of the first) once nothing references them.
- [ ] Delete `test.json` in the repository root (looks like leftover test data).
- [ ] Fix `reflection.yml` as described in [CI](#ci).
- [ ] Add a test for `queue_injection_after_class`; it has none yet.
- [ ] Start `feature/error-propagation` from `main`.

The merged `feature/*` and `fix/*` branches are kept as references; do not rebase them. New work
goes on new branches.
