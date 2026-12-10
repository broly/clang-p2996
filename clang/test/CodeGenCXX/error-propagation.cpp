// RUN: %clang_cc1 -std=c++20 -ferror-propagation -triple x86_64-linux-gnu -emit-llvm -o - -I%S/../SemaCXX/Inputs %s | FileCheck %s

#include "error-propagation-std.h"

std::optional<int> maybe_int(bool b);

// CHECK-LABEL: define {{.*}} @_Z3addb(
// The failure path returns a disengaged optional straight away; the success
// path continues with the contained value.
std::optional<int> add(bool b) {
  int v = maybe_int(b)??;
  return v + 1;
}
// CHECK: call {{.*}} @_Z9maybe_intb(
// CHECK: br i1
// CHECK: ret void
// CHECK: ret void

// An lvalue operand is not moved from: the value is copied.
// CHECK-LABEL: define {{.*}} @_Z6borrowRSt8optionalIiE(
std::optional<int> borrow(std::optional<int> &o) {
  int v = o??;
  return v;
}
