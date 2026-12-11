// RUN: %clang -### -c %s 2>&1 | FileCheck --check-prefix=DEFAULT %s
// RUN: %clang -### -c -fpostfix-coawait %s 2>&1 | FileCheck --check-prefix=ON %s
// RUN: %clang -### -c -fpostfix-coawait -fno-postfix-coawait %s 2>&1 | FileCheck --check-prefix=DEFAULT %s

// DEFAULT-NOT: "-fpostfix-coawait"
// ON: "-fpostfix-coawait"
