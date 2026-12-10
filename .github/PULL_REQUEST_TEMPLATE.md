## What and why

<!-- One paragraph: what this changes and the problem it solves. -->

## Kind of change

- [ ] New feature (`feature/*`)
- [ ] Bug fix (`fix/*`)
- [ ] Upstream sync (`sync/*`)

## Feature checklist

- [ ] Gated behind its own `-f<name>` flag; behaviour is unchanged with the flag off
- [ ] `__has_feature(<name>)` and a diagnostic when a required flag is missing
- [ ] Tests: positive and `-verify` (negative) tests, in a directory CI runs
- [ ] Docs in `docs/<name>.md`; row added to the feature table in `README.md`
- [ ] No `WIP`/fix-up commits; each commit builds
- [ ] Edits to shared files (`P2996.md`, `Parser.h`, `Sema.h`, …) kept minimal

## How it was tested

<!-- Commands run and results, including anything not run. -->
