// RUN: not %clang_cc1 -std=c++20 -fsyntax-only %s 2>&1 | FileCheck %s

#if __has_feature(error_propagation)
#error "error_propagation must be off by default"
#endif

// Without -ferror-propagation '??' is two '?' and parses as a (broken)
// conditional operator, exactly as in upstream clang.
int f(int *p) {
  return p??;
  // CHECK: error: expected expression
}
