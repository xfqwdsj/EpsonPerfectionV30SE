#ifndef SCANNER_TESTS_SRC_TEST_SUPPORT_HPP
#define SCANNER_TESTS_SRC_TEST_SUPPORT_HPP

#include "scanner/core/error.hpp"

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <source_location>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace scanner_test {

using Byte = std::byte;

struct TestCounters {
  int failures{0};
  int checks{0};
};

[[nodiscard]] auto test_counters() noexcept -> TestCounters&;
[[nodiscard]] auto report_fatal(const char* prefix, const char* detail) noexcept -> int;
void report_failure(const std::source_location& location,
                    std::string_view expression,
                    const std::string& detail = {});

template <typename T> [[nodiscard]] auto test_at(const std::span<T> values, const std::size_t index) -> T& {
  if (index >= values.size()) {
    throw std::out_of_range("test_at: span index out of range");
  }
  return values.subspan(index, 1).front();
}

[[nodiscard]] inline auto make_byte(const std::uint8_t value) noexcept -> Byte {
  return static_cast<Byte>(value);
}

[[nodiscard]] inline auto get_u8(const Byte value) noexcept -> std::uint8_t {
  return std::to_integer<std::uint8_t>(value);
}

[[nodiscard]] inline auto get_byte(const std::string_view bytes, const std::size_t index) -> std::uint8_t {
  return static_cast<std::uint8_t>(bytes.at(index));
}

[[nodiscard]] inline auto as_byte_view(const std::string_view text) noexcept -> std::span<const Byte> {
  if (text.empty()) {
    return {};
  }
  return std::as_bytes(std::span(text));
}

template <std::size_t N>
[[nodiscard]] auto as_byte_view(const std::array<std::uint8_t, N>& bytes) noexcept -> std::span<const Byte> {
  return std::as_bytes(std::span(bytes));
}

[[nodiscard]] inline auto read_le16(const std::span<const Byte> data) noexcept -> std::uint16_t {
  auto cursor = data.begin();
  const auto low = static_cast<std::uint32_t>(get_u8(*cursor));
  ++cursor;
  const auto high = static_cast<std::uint32_t>(get_u8(*cursor));
  return static_cast<std::uint16_t>(low | (high << 8U));
}

[[nodiscard]] inline auto read_le32(const std::span<const Byte> data) noexcept -> std::uint32_t {
  auto cursor = data.begin();
  const auto b0 = static_cast<std::uint32_t>(get_u8(*cursor));
  ++cursor;
  const auto b1 = static_cast<std::uint32_t>(get_u8(*cursor));
  ++cursor;
  const auto b2 = static_cast<std::uint32_t>(get_u8(*cursor));
  ++cursor;
  const auto b3 = static_cast<std::uint32_t>(get_u8(*cursor));
  return b0 | (b1 << 8U) | (b2 << 16U) | (b3 << 24U);
}

inline void write_le16(const std::span<Byte> data, const std::uint16_t value) noexcept {
  data.front() = make_byte(static_cast<std::uint8_t>(value & 0xFFU));
  data.back() = make_byte(static_cast<std::uint8_t>((static_cast<std::uint32_t>(value) >> 8U) & 0xFFU));
}

[[nodiscard]] inline auto read_be32(const std::string_view bytes, const std::size_t offset) -> std::uint32_t {
  return (static_cast<std::uint32_t>(get_byte(bytes, offset)) << 24) |
         (static_cast<std::uint32_t>(get_byte(bytes, offset + 1)) << 16) |
         (static_cast<std::uint32_t>(get_byte(bytes, offset + 2)) << 8) |
         static_cast<std::uint32_t>(get_byte(bytes, offset + 3));
}

template <typename T>
concept Streamable = requires(std::ostream& stream, const T& value) { stream << value; };

template <typename T>
concept Formattable = std::formattable<T, char>;

template <typename ErrorLike>
concept HasEnumId =
  requires(const ErrorLike& error) { requires std::is_enum_v<std::remove_cvref_t<decltype(error.id)>>; };

template <typename ErrorLike> [[nodiscard]] auto describe_error(const ErrorLike& error) -> std::string {
  if constexpr (HasEnumId<ErrorLike>) {
    if constexpr (requires {
                    error.status;
                    error.payload;
                  }) {
      if (const auto* const platform = std::get_if<scanner::core::PlatformErrorPayload>(&error.payload)) {
        return std::format("diagnostic {} (status {}, platform {})",
                           std::to_underlying(error.id),
                           std::to_underlying(error.status),
                           platform->code);
      }
      if (const auto* const size = std::get_if<scanner::core::SizePayload>(&error.payload)) {
        return std::format("diagnostic {} (status {}, expected {}, actual {})",
                           std::to_underlying(error.id),
                           std::to_underlying(error.status),
                           size->expected,
                           size->actual);
      }
    }
    return std::format("diagnostic {}", std::to_underlying(error.id));
  } else if constexpr (requires { error.message; }) {
    return std::string(error.message);
  } else {
    return "<error>";
  }
}

template <typename T> [[nodiscard]] auto describe_value(const T& value) -> std::string {
  if constexpr (Formattable<T>) {
    return std::format("{}", value);
  } else if constexpr (Streamable<T>) {
    std::ostringstream detail;
    detail << value;
    return detail.str();
  } else {
    return "<value>";
  }
}

template <typename Left, typename Right>
[[nodiscard]] auto describe_mismatch(const Left& left, const Right& right) -> std::string {
  return std::format("{} != {}", describe_value(left), describe_value(right));
}

template <typename Left, typename Right>
void expect_equal(const Left& left,
                  const Right& right,
                  const std::string_view expression,
                  const std::source_location location) {
  if (!(left == right)) {
    report_failure(location, expression, describe_mismatch(left, right));
  }
}

template <typename ResultType>
void expect_ok(const ResultType& result,
               const std::string_view expression,
               const std::source_location location) {
  if (!result) {
    report_failure(location, expression, describe_error(result.error()));
  }
}

} // namespace scanner_test

#define EXPECT_TRUE(expr)                                                                                    \
  [&]() -> void {                                                                                            \
    ++::scanner_test::test_counters().checks;                                                                \
    if (static_cast<bool>(expr)) {                                                                           \
      return;                                                                                                \
    }                                                                                                        \
    ::scanner_test::report_failure(std::source_location::current(), #expr);                                  \
  }()

#define EXPECT_FALSE(expr)                                                                                   \
  [&]() -> void {                                                                                            \
    ++::scanner_test::test_counters().checks;                                                                \
    if (static_cast<bool>(expr)) {                                                                           \
      ::scanner_test::report_failure(std::source_location::current(), "!(" #expr ")");                       \
    }                                                                                                        \
  }()

#define EXPECT_EQ(lhs, rhs)                                                                                  \
  [&]() -> void {                                                                                            \
    ++::scanner_test::test_counters().checks;                                                                \
    const auto& scanner_test_lhs_ = (lhs);                                                                   \
    const auto& scanner_test_rhs_ = (rhs);                                                                   \
    ::scanner_test::expect_equal(                                                                            \
      scanner_test_lhs_, scanner_test_rhs_, #lhs " == " #rhs, std::source_location::current());              \
  }()

#define EXPECT_OK(expr)                                                                                      \
  [&]() -> void {                                                                                            \
    ++::scanner_test::test_counters().checks;                                                                \
    const auto& scanner_test_result_ = (expr);                                                               \
    ::scanner_test::expect_ok(scanner_test_result_, #expr, std::source_location::current());                 \
  }()

#define EXPECT_ERROR(expr, expected_code)                                                                    \
  [&]() -> void {                                                                                            \
    ++::scanner_test::test_counters().checks;                                                                \
    const auto& scanner_test_result_ = (expr);                                                               \
    if (scanner_test_result_) {                                                                              \
      ::scanner_test::report_failure(std::source_location::current(), #expr " should fail");                 \
      return;                                                                                                \
    }                                                                                                        \
    const auto scanner_test_expected_ = (expected_code);                                                     \
    if (scanner_test_result_.error().status != scanner_test_expected_) {                                     \
      ::scanner_test::report_failure(                                                                        \
        std::source_location::current(),                                                                     \
        #expr " status",                                                                                     \
        ::scanner_test::describe_mismatch(scanner_test_result_.error().status, scanner_test_expected_));     \
    }                                                                                                        \
  }()

#endif // SCANNER_TESTS_SRC_TEST_SUPPORT_HPP
