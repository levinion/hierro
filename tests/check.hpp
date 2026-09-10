#pragma once
// Shared pass/fail counting + report.
#include <cstdio>

namespace test {

inline int failures = 0;

inline void check(bool cond, const char* name) {
  printf("[%s] %s\n", cond ? "PASS" : "FAIL", name);
  if (!cond) {
    failures++;
  }
}

inline int report() {
  if (failures == 0) {
    printf("ALL PASS\n");
  } else {
    printf("FAILURES: %d\n", failures);
  }
  return failures == 0 ? 0 : 1;
}

} // namespace test
