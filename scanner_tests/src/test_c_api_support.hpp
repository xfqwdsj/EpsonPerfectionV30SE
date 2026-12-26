#ifndef SCANNER_TESTS_SRC_TEST_C_API_SUPPORT_HPP
#define SCANNER_TESTS_SRC_TEST_C_API_SUPPORT_HPP

#include "test_support.hpp"

#include "scanner/scanner_c_api.h"

#include <algorithm>
#include <span>
#include <string>
#include <string_view>

namespace scanner_test {

[[nodiscard]] inline auto c_string_view(const std::span<const char> buffer) -> std::string_view {
  const auto end = std::ranges::find(buffer, '\0');
  return {buffer.data(), static_cast<std::size_t>(end - buffer.begin())};
}

[[nodiscard]] inline auto fixed_string(const std::span<const char> field) -> std::string {
  const auto end = std::ranges::find(field, '\0');
  return {field.begin(), end};
}

[[nodiscard]] inline auto result_status(scanner_result result) noexcept -> scanner_status {
  const scanner_status status = result.status;
  scanner_result_free(&result);
  return status;
}

} // namespace scanner_test

#endif // SCANNER_TESTS_SRC_TEST_C_API_SUPPORT_HPP
