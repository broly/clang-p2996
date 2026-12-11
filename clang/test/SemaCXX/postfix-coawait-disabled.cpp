// Without -fpostfix-coawait the form is a syntax error, as in upstream Clang.
// RUN: not %clang_cc1 -std=c++20 -fsyntax-only %s 2>&1 | FileCheck %s

struct A { bool await_ready(); void await_suspend(void *); int await_resume(); };
A make();

void f() {
  make().co_await;
  // CHECK: error: expected unqualified-id
}
