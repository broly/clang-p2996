// RUN: %clang -### -c %s 2>&1 | FileCheck --check-prefix=DEFAULT %s
// RUN: %clang -### -c -ferror-propagation %s 2>&1 | FileCheck --check-prefix=ON %s
// RUN: %clang -### -c -ferror-propagation -fno-error-propagation %s 2>&1 | FileCheck --check-prefix=DEFAULT %s

// DEFAULT-NOT: "-ferror-propagation"
// ON: "-ferror-propagation"
