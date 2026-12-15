#pragma once

// Header-only suite runner shared by the consolidated test executables.
// Builds on check.hpp: failures accumulate across suites in test::failures and
// report() is called once after every selected suite has run.

#include "check.hpp"

#include <array>
#include <cstdio>
#include <span>
#include <string_view>

namespace test {

struct Suite {
  const char* name;
  int (*fn)();
};

inline int run_suites(std::span<const Suite> suites, int argc = 0, char** argv = nullptr) {
  std::string_view filter;
  bool has_filter = false;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg(argv[i]);
    constexpr std::string_view kFilterEq = "--filter=";
    if (arg.starts_with(kFilterEq)) {
      filter = arg.substr(kFilterEq.size());
      has_filter = true;
    } else if (arg == "--filter" && i + 1 < argc) {
      filter = argv[++i];
      has_filter = true;
    }
  }

  int ran = 0;
  for (const auto& suite : suites) {
    if (
      has_filter
      && std::string_view(suite.name).find(filter) == std::string_view::npos
    ) {
      continue;
    }
    printf("\n=== suite: %s ===\n", suite.name);
    fflush(stdout);
    const int failures_before = failures;
    const int status = suite.fn();
    if (status != 0) {
      printf(
        "[FAIL] suite '%s' returned status %d\n",
        suite.name,
        status
      );
      if (failures == failures_before) {
        ++failures;
      }
    }
    ++ran;
  }

  if (has_filter && ran == 0) {
    printf(
      "[FAIL] --filter matched no suites (filter='%.*s')\n",
      static_cast<int>(filter.size()),
      filter.data()
    );
    ++failures;
    printf("ran 0 suites\n");
    return 1;
  }

  printf("ran %d suite(s)\n", ran);
  return report();
}

} // namespace test
