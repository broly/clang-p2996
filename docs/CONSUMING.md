# Using this compiler from another project

Instructions for a person or an agent working in a project that builds with this compiler. The
goal is a reproducible, pinned toolchain that survives the branch cleanup of this repository.

## 1. Stop following branches

These refs are going away or will change meaning:

| Ref | Future |
|---|---|
| `a.selivanov/metaclasses` | deleted; replaced by `main` (same compiler sources) |
| `purpose` | deleted (it only holds a README) |
| `p2996` | reset to a pure mirror of `bloomberg/clang-p2996:p2996`, so it loses the fork's features |

Search the project (build scripts, CI configuration, toolchain download/bootstrap scripts,
submodule settings, documentation) for `clang-p2996`, `a.selivanov`, `metaclasses`, `p2996` and
`bloomberg`, and replace every reference to the compiler's source with a pin to a release tag of
this repository (`vYYYY.MM.N`), or to a full commit SHA until the first tag exists:

```bash
git ls-remote https://github.com/broly/clang-p2996 refs/heads/main
```

## 2. One source of truth

Keep the repository URL and the pinned ref in one file (for example `toolchain.lock`) that the
build scripts and CI both read. Include the ref in the cache key of any cached toolchain build, so
changing the pin rebuilds it and nothing else does.

## 3. Flags: nothing changes

Keep the existing compiler flags. Metaclasses and code injection need `-freflection -fmetaclasses`;
`-fmetaclasses` without `-freflection` is an error. Feature detection in code:

```c++
#if !__has_feature(metaclasses)
#  error "this project needs the clang-p2996 fork built with -fmetaclasses"
#endif
```

Add a smoke test to CI that compiles a tiny file (`#include <meta>`,
`using namespace std::meta::metaclasses;`, `class(interface) X { void f(); };`) with the pinned
compiler, so a wrong toolchain fails with a clear message and not deep inside the engine.

## 4. Source changes

None are required: the compiler sources on `main` are identical to the old
`a.selivanov/metaclasses`. If any code declares statics in metaclass-generated classes as
`static inline T member;`, prefer `static T member;` plus `queue_injection_after_class` (see
[metaclasses.md](metaclasses.md)): a non-inline member is defined once instead of in every
translation unit that imports the module.

Update documentation links: the metaclasses description moved from `P2996.md` to
[docs/metaclasses.md](metaclasses.md).

## 5. Verify

After changing the pin, rebuild the toolchain from it and build the project for every target and
configuration it supports, including module (BMI) builds and every ABI/target it ships, then run
its tests. The result must match a build with the old compiler.

## 6. Reporting compiler problems

Do not patch the compiler from inside the consuming project. Reduce the failure to a small
reproducer and open an issue in this repository with: the pinned ref, the full command line, the
reproducer and the output. A fix goes on a `fix/<topic>` branch here and arrives as a new tag.

## 7. Upgrading later

Read the release notes of the new tag (the Bloomberg commit it contains, the flags, known
problems), change the pin in the one file from step 2, rebuild, and repeat step 5. New features
arrive behind their own flag (the error propagation operator is planned as `-ferror-propagation`,
name provisional) and change nothing until the flag is added.
