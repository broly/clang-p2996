#!/usr/bin/env bash
# Builds every example with a clang from this fork.
#   CLANG=/path/to/clang++ ./build.sh [-O2] [program...]
set -euo pipefail
cd "$(dirname "$0")"
CLANG="${CLANG:-clang++}"
OPT="-O1"
progs=()
for a in "$@"; do case "$a" in -O*) OPT="$a";; *) progs+=("$a");; esac; done
[ ${#progs[@]} -eq 0 ] && progs=(gateway fetch_tool config_lint chains pulse)
mkdir -p build
for p in "${progs[@]}"; do
  echo "== $p"
  "$CLANG" -std=c++23 -ferror-propagation -fpostfix-coawait $OPT -Wall -Wno-unused-result \
      "$p.cpp" -o "build/$p"
done
