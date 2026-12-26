#include "test_support.hpp"

#include <cstdio>
#include <print>
#include <source_location>
#include <string>
#include <string_view>

namespace scanner_test {

auto test_counters() noexcept -> TestCounters& {
  static TestCounters counters;
  return counters;
}

auto report_fatal(const char* const prefix, const char* const detail) noexcept -> int {
  try {
    std::println(stderr, "{}: {}", prefix, detail);
  } catch (...) {
    if (std::fputs("scanner_tests: fatal\n", stderr) == EOF) {
      return 1;
    }
  }
  return 1;
}

void report_failure(const std::source_location& location,
                    const std::string_view expression,
                    const std::string& detail) {
  ++test_counters().failures;
  if (detail.empty()) {
    std::println(stderr, "FAIL {}:{}: {}", location.file_name(), location.line(), expression);
  } else {
    std::println(stderr, "FAIL {}:{}: {} ({})", location.file_name(), location.line(), expression, detail);
  }
}

} // namespace scanner_test
