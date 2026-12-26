#include "native_profile.hpp"
#include "scanner/core/backend_registry.hpp"
#include "scanner/core/detail/background_normalization.hpp"
#include "scanner/core/detail/image_math.hpp"
#include "scanner/core/detail/numeric.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/firmware.hpp"
#include "scanner/core/image.hpp"
#include "scanner/core/image_gpu.hpp"
#include "scanner/core/image_pipeline.hpp"
#include "scanner/core/scan_options.hpp"
#include "scanner/core/sha256.hpp"
#include "scanner/core/transport.hpp"
#include "scanner/core/types.hpp"
#include "scanner/core/v30se_driver.hpp"
#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "scanner/transport/mock_c_api.h"
#include "scanner/transport/mock_transport.hpp"
#include "scanner/transport/registry.hpp"
#include "scanner/transport/registry_c_api.h"
#include <cstdint>
#include <ios>
#include <ostream>

#if SCANNER_HAVE_CLI_COMMON
#include "scanner/cli/common.hpp"
#endif

#if SCANNER_HAVE_LIBUSB
#include "scanner/transport/libusb_c_api.h"
#endif

#include <lcms2.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <memory>
#include <print>
#include <ranges>
#include <source_location>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

extern "C" auto scanner_test_c23_invalid_enum_paths() -> int;

namespace {

using Byte = std::byte;
using scanner::core::BitDepth;
using scanner::core::ColorMatrix;
using scanner::core::ColorMode;
using scanner::core::CounterQueryMode;
using scanner::core::DriverOptions;
using scanner::core::Error;
using scanner::core::FirmwareOrigin;
using scanner::core::FirmwarePolicy;
using scanner::core::Image;
using scanner::core::MockScannerOptions;
using scanner::core::MockTransport;
using scanner::core::OutputFormat;
using scanner::core::PipelineOptions;
using scanner::core::PixelFormat;
using scanner::core::ProcessingBackend;
using scanner::core::Result;
using scanner::core::ScanOptions;
using scanner::core::V30SeDevice;
using scanner::core::detail::NativeStep;

template <typename T> [[nodiscard]] auto test_at(const std::span<T> values, const std::size_t index) -> T& {
  if (index >= values.size()) {
    throw std::out_of_range("test_at: span index out of range");
  }
  return values.subspan(index, 1).front();
}

[[nodiscard]] auto c_string_view(const std::span<const char> buffer) {
  const auto terminator = std::ranges::find(buffer, '\0');
  return std::string_view(buffer.data(), static_cast<std::size_t>(terminator - buffer.begin()));
}

struct RangeEnds {
  std::uint16_t start{};
  std::uint16_t end{};
};

struct PixelPoint {
  std::uint32_t x{};
  std::uint32_t y{};
};

struct RgbPixel {
  std::uint8_t red{};
  std::uint8_t green{};
  std::uint8_t blue{};
};

struct PixelBox {
  std::uint32_t x0{};
  std::uint32_t y0{};
  std::uint32_t x1{};
  std::uint32_t y1{};
};

struct TestCounters {
  int failures{0};
  int checks{0};
};

[[nodiscard]] auto test_counters() noexcept -> TestCounters& {
  static TestCounters counters;
  return counters;
}

[[nodiscard]] auto report_fatal(const char* const prefix, const char* const detail) noexcept -> int {
  try {
    std::println(stderr, "{}: {}", prefix, detail);
  } catch (...) {
    if (std::fputs("scanner_tests: fatal\n", stderr) == EOF) {
      return 1;
    }
  }
  return 1;
}

void report_failure(const std::source_location location,
                    const std::string_view expression,
                    const std::string& detail = {}) {
  ++test_counters().failures;
  if (detail.empty()) {
    std::println(stderr, "FAIL {}:{}: {}", location.file_name(), location.line(), expression);
  } else {
    std::println(stderr, "FAIL {}:{}: {} ({})", location.file_name(), location.line(), expression, detail);
  }
}

template <typename T>
concept Streamable = requires(std::ostream& stream, const T& value) { stream << value; };

template <typename T>
concept Formattable = std::formattable<T, char>;

[[nodiscard]] auto describe_error(const Error& error) -> std::string {
  return std::format("diagnostic {}", std::to_underlying(error.id));
}

#if SCANNER_HAVE_CLI_COMMON
[[nodiscard]] auto describe_error(const scanner::cli::Error& error) -> std::string {
  return error.message;
}
#endif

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

#define EXPECT_TRUE(expr)                                                                                    \
  [&]() -> void {                                                                                            \
    ++test_counters().checks;                                                                                \
    if (static_cast<bool>(expr)) {                                                                           \
      return;                                                                                                \
    }                                                                                                        \
    report_failure(std::source_location::current(), #expr);                                                  \
  }()

#define EXPECT_FALSE(expr)                                                                                   \
  [&]() -> void {                                                                                            \
    ++test_counters().checks;                                                                                \
    if (static_cast<bool>(expr)) {                                                                           \
      report_failure(std::source_location::current(), "!(" #expr ")");                                       \
    }                                                                                                        \
  }()

#define EXPECT_EQ(lhs, rhs)                                                                                  \
  [&]() -> void {                                                                                            \
    ++test_counters().checks;                                                                                \
    const auto& scanner_test_lhs_ = (lhs);                                                                   \
    const auto& scanner_test_rhs_ = (rhs);                                                                   \
    expect_equal(scanner_test_lhs_, scanner_test_rhs_, #lhs " == " #rhs, std::source_location::current());   \
  }()

#define EXPECT_OK(expr)                                                                                      \
  [&]() -> void {                                                                                            \
    ++test_counters().checks;                                                                                \
    const auto& scanner_test_result_ = (expr);                                                               \
    expect_ok(scanner_test_result_, #expr, std::source_location::current());                                 \
  }()

#define EXPECT_ERROR(expr, expected_code)                                                                    \
  [&]() -> void {                                                                                            \
    ++test_counters().checks;                                                                                \
    const auto& scanner_test_result_ = (expr);                                                               \
    if (scanner_test_result_) {                                                                              \
      report_failure(std::source_location::current(), #expr " should fail");                                 \
      return;                                                                                                \
    }                                                                                                        \
    const auto scanner_test_expected_ = (expected_code);                                                     \
    if (scanner_test_result_.error().status != scanner_test_expected_) {                                     \
      report_failure(std::source_location::current(),                                                        \
                     #expr " status",                                                                        \
                     describe_mismatch(scanner_test_result_.error().status, scanner_test_expected_));        \
    }                                                                                                        \
  }()

auto make_byte(std::uint8_t value) noexcept -> Byte {
  return static_cast<Byte>(value);
}

auto get_u8(const Byte value) noexcept -> std::uint8_t {
  return std::to_integer<std::uint8_t>(value);
}

[[nodiscard]] auto fixed_string(const std::span<const char> field) -> std::string {
  const auto end = std::ranges::find(field, '\0');
  return {field.begin(), end};
}

auto get_byte(const std::string_view bytes, const std::size_t index) -> std::uint8_t {
  return static_cast<std::uint8_t>(bytes.at(index));
}

[[nodiscard]] auto as_byte_view(const std::string_view text) noexcept -> std::span<const Byte> {
  if (text.empty()) {
    return {};
  }
  return std::as_bytes(std::span(text));
}

template <std::size_t N>
[[nodiscard]] auto as_byte_view(const std::array<std::uint8_t, N>& bytes) noexcept -> std::span<const Byte> {
  return std::as_bytes(std::span(bytes));
}

auto read_le16(const std::span<const Byte> data) noexcept -> std::uint16_t {
  auto cursor = data.begin();
  const auto low = static_cast<std::uint32_t>(get_u8(*cursor));
  ++cursor;
  const auto high = static_cast<std::uint32_t>(get_u8(*cursor));
  return static_cast<std::uint16_t>(low | (high << 8U));
}

auto read_le32(const std::span<const Byte> data) noexcept -> std::uint32_t {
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

void test_boundary_arithmetic_helpers() {
  using scanner::core::detail::background_chroma_limit;
  using scanner::core::detail::background_luma_ratio;
  using scanner::core::detail::background_tile_size;
  using scanner::core::detail::ceil_div_u32;
  using scanner::core::detail::checked_add_size;
  using scanner::core::detail::checked_gpu_element_count;
  using scanner::core::detail::clamped_tile_coordinate;
  using scanner::core::detail::clamped_tile_index;
  using scanner::core::detail::saturating_add_u32;

  constexpr auto kMax32 = std::numeric_limits<std::uint32_t>::max();
  EXPECT_EQ(ceil_div_u32(kMax32, 8U), 536'870'912U);
  EXPECT_EQ(ceil_div_u32(kMax32, kMax32), 1U);
  EXPECT_EQ(ceil_div_u32(0U, 8U), 0U);
  EXPECT_EQ(saturating_add_u32(kMax32 - 2U, 8U), kMax32);
  EXPECT_EQ(saturating_add_u32(kMax32, 1U), kMax32);

  EXPECT_EQ(clamped_tile_index(16'777'220.0F, 16'777'220U), 16'777'219U);
  EXPECT_EQ(clamped_tile_index(16'777'220.0F, 16'777'219U), 16'777'218U);
  EXPECT_EQ(clamped_tile_index(-1.0F, 5U), 0U);
  EXPECT_EQ(clamped_tile_index(std::numeric_limits<float>::quiet_NaN(), 5U), 0U);
  EXPECT_EQ(clamped_tile_coordinate(std::numeric_limits<float>::quiet_NaN(), 5U), 0.0F);
  EXPECT_EQ(background_tile_size(640U, 480U, 1.0), 8U);
  EXPECT_EQ(background_tile_size(4096U, 4096U, 1.0), 64U);
  EXPECT_EQ(background_tile_size(640U, 480U, 2.0), 16U);
  EXPECT_EQ(background_tile_size(4096U, 4096U, 2.0), 128U);
  EXPECT_EQ(background_luma_ratio(0.5F), scanner::core::detail::kBackgroundLumaRatio);
  EXPECT_TRUE(background_luma_ratio(1.0F) < background_luma_ratio(0.5F));
  EXPECT_TRUE(background_luma_ratio(0.0F) > background_luma_ratio(0.5F));
  EXPECT_EQ(background_chroma_limit(0.5F), scanner::core::detail::kBackgroundChromaLimit);
  EXPECT_TRUE(background_chroma_limit(1.0F) > background_chroma_limit(0.5F));
  EXPECT_TRUE(background_chroma_limit(0.0F) < background_chroma_limit(0.5F));

  constexpr auto wide_error_buffer = checked_add_size(static_cast<std::size_t>(kMax32), 2U);
  if constexpr (sizeof(std::size_t) > sizeof(std::uint32_t)) {
    EXPECT_TRUE(wide_error_buffer.has_value());
    if (wide_error_buffer) {
      EXPECT_EQ(*wide_error_buffer, std::size_t{4'294'967'297ULL});
    }
  } else {
    EXPECT_FALSE(wide_error_buffer.has_value());
  }
  EXPECT_FALSE(checked_add_size(std::numeric_limits<std::size_t>::max(), 1U).has_value());

  constexpr auto exact_gpu_limit = checked_gpu_element_count(1'431'655'765ULL, 3U);
  EXPECT_TRUE(exact_gpu_limit.has_value());
  if (exact_gpu_limit) {
    EXPECT_EQ(*exact_gpu_limit, static_cast<std::uint64_t>(kMax32));
  }
  EXPECT_FALSE(checked_gpu_element_count(1'431'655'766ULL, 3U).has_value());
}

void test_background_tile_refinement_contract() {
  using scanner::core::detail::BackgroundTileSample;
  using scanner::core::detail::refine_background_tiles;

  constexpr std::uint32_t kColumns = 8U;
  constexpr std::uint32_t kRows = 5U;
  constexpr std::size_t kCount = static_cast<std::size_t>(kColumns) * kRows;
  std::array<BackgroundTileSample, kCount> noisy{};
  for (std::uint32_t y = 0; y < kRows; ++y) {
    for (std::uint32_t x = 0; x < kColumns; ++x) {
      const float delta = ((x + y) & 1U) == 0U ? 0.018F : -0.018F;
      noisy.at((static_cast<std::size_t>(y) * kColumns) + x) = BackgroundTileSample{
        .red = 0.74F + delta,
        .green = 0.74F + (delta * 0.9F),
        .blue = 0.74F + (delta * 0.8F),
        .weight = 1.0F,
      };
    }
  }
  std::array<BackgroundTileSample, kCount> refined_noise{};
  refine_background_tiles(noisy, refined_noise, kColumns, kRows, 1.0F);

  const auto horizontal_variation = [](const std::array<BackgroundTileSample, kCount>& tiles) -> double {
    double sum = 0.0;
    for (std::uint32_t y = 0; y < kRows; ++y) {
      for (std::uint32_t x = 1; x < kColumns; ++x) {
        const auto& left = tiles.at((static_cast<std::size_t>(y) * kColumns) + x - 1U);
        const auto& right = tiles.at((static_cast<std::size_t>(y) * kColumns) + x);
        sum += std::abs(left.red - right.red);
      }
    }
    return sum;
  };
  const double noise_before = horizontal_variation(noisy);
  const double noise_after = horizontal_variation(refined_noise);
  EXPECT_TRUE(noise_after < noise_before * 0.55);
  for (std::size_t i = 0; i < kCount; ++i) {
    EXPECT_EQ(refined_noise.at(i).weight, noisy.at(i).weight);
  }

  std::array<BackgroundTileSample, kCount> edge_tiles{};
  for (std::uint32_t y = 0; y < kRows; ++y) {
    for (std::uint32_t x = 0; x < kColumns; ++x) {
      const bool light_side = x < (kColumns / 2U);
      edge_tiles.at((static_cast<std::size_t>(y) * kColumns) + x) = BackgroundTileSample{
        .red = light_side ? 0.78F : 0.46F,
        .green = light_side ? 0.76F : 0.44F,
        .blue = light_side ? 0.68F : 0.38F,
        .weight = 1.0F,
      };
    }
  }
  std::array<BackgroundTileSample, kCount> refined_edge{};
  refine_background_tiles(edge_tiles, refined_edge, kColumns, kRows, 1.0F);
  const float edge_before = edge_tiles.at(3).red - edge_tiles.at(4).red;
  const float edge_after = refined_edge.at(3).red - refined_edge.at(4).red;
  EXPECT_TRUE(edge_after > edge_before * 0.60F);

  auto missing_center = edge_tiles;
  missing_center.at((2U * kColumns) + 1U).weight = 0.0F;
  std::array<BackgroundTileSample, kCount> filled_center{};
  refine_background_tiles(missing_center, filled_center, kColumns, kRows, 1.0F);
  EXPECT_EQ(filled_center.at((2U * kColumns) + 1U).weight, 0.0F);
  EXPECT_TRUE(std::abs(filled_center.at((2U * kColumns) + 1U).red - 0.78F) < 0.01F);
}

void test_little_endian_decoders() {
  const std::array bytes16{make_byte(0x34), make_byte(0x12)};
  EXPECT_EQ(read_le16(std::span(bytes16)), std::uint16_t{0x1234});
  EXPECT_EQ(scanner::core::detail::load_u16_le(std::span(bytes16)), std::uint16_t{0x1234});

  const std::array bytes32{
    make_byte(0x78),
    make_byte(0x56),
    make_byte(0x34),
    make_byte(0x12),
  };
  EXPECT_EQ(read_le32(std::span(bytes32)), 0x12345678U);
  EXPECT_EQ(scanner::core::detail::load_u32_le(std::span(bytes32)), 0x12345678U);

  constexpr std::array<std::uint8_t, 4> wire_bytes{0xA1, 0xB2, 0xC3, 0xD4};
  EXPECT_EQ(scanner::core::detail::load_u32_le(std::span(wire_bytes)), 0xD4C3B2A1U);
}

auto is_plan_command(const std::vector<Byte>& write, const std::uint8_t prefix, const std::uint8_t code)
  -> bool {
  return write.size() == 2 && get_u8(write.at(0)) == prefix && get_u8(write.at(1)) == code;
}

auto bytes_equal(const std::vector<Byte>& actual, const std::initializer_list<std::uint8_t> expected)
  -> bool {
  if (actual.size() != expected.size()) {
    return false;
  }
  std::size_t index = 0;
  for (const auto value : expected) {
    if (get_u8(actual.at(index)) != value) {
      return false;
    }
    ++index;
  }
  return true;
}

auto plan_command_count(const std::vector<NativeStep>& plan, std::uint8_t prefix, std::uint8_t code)
  -> std::size_t {
  return static_cast<std::size_t>(std::ranges::count_if(plan, [prefix, code](const NativeStep& step) -> bool {
    return is_plan_command(step.write, prefix, code);
  }));
}

auto plan_payloads_after(const std::vector<NativeStep>& plan, const std::uint8_t code)
  -> std::vector<std::vector<Byte>> {
  std::vector<std::vector<Byte>> payloads;
  for (std::size_t i = 0; i + 1 < plan.size(); ++i) {
    if (is_plan_command(plan.at(i).write, 0x1E, code)) {
      payloads.push_back(plan.at(i + 1).write);
    }
  }
  return payloads;
}

struct TableUpload {
  std::vector<Byte> header;
  std::vector<Byte> payload;
};

auto plan_table_uploads(const std::vector<NativeStep>& plan) -> std::vector<TableUpload> {
  std::vector<TableUpload> uploads;
  for (std::size_t i = 0; i + 2 < plan.size(); ++i) {
    if (is_plan_command(plan.at(i).write, 0x1E, 0x84)) {
      uploads.push_back(TableUpload{.header = plan.at(i + 1).write, .payload = plan.at(i + 2).write});
    }
  }
  return uploads;
}

auto plan_e47_totals(const std::vector<NativeStep>& plan) -> std::vector<std::size_t> {
  std::vector<std::size_t> totals;
  for (const auto& [write, reads] : plan) {
    if (!is_plan_command(write, 0x1E, 0x47)) {
      continue;
    }
    std::size_t total = 0;
    for (const auto& read : reads) {
      total += read.size;
    }
    totals.push_back(total);
  }
  return totals;
}

auto plan_last_image_chunk_sizes(const std::vector<NativeStep>& plan) -> std::vector<std::size_t> {
  for (const auto& [write, reads] : std::views::reverse(plan)) {
    if (!is_plan_command(write, 0x1E, 0x47)) {
      continue;
    }
    std::vector<std::size_t> sizes;
    sizes.reserve(reads.size());
    for (const auto& read : reads) {
      sizes.push_back(read.size);
    }
    return sizes;
  }
  return {};
}

constexpr std::array<std::uint8_t, 42> kRealV30SeInfoBlockBytes{
  0x64, 0x00, 0x00, 0x00, 0x64, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x50, 0x03, 0x00, 0x00, 0x92, 0x04, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
  0x00, 0x03, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

auto real_v30se_info_block() -> std::array<Byte, 42> {
  std::array<Byte, 42> out{};
  for (std::size_t i = 0; i < out.size(); ++i) {
    out.at(i) = make_byte(kRealV30SeInfoBlockBytes.at(i));
  }
  return out;
}

void write_le16(const std::span<Byte> data, const std::uint16_t value) noexcept {
  data.front() = make_byte(static_cast<std::uint8_t>(value & 0xFFU));
  data.back() = make_byte(static_cast<std::uint8_t>((static_cast<std::uint32_t>(value) >> 8U) & 0xFFU));
}

auto read_be32(const std::string_view bytes, const std::size_t offset) -> std::uint32_t {
  return (static_cast<std::uint32_t>(get_byte(bytes, offset)) << 24) |
         (static_cast<std::uint32_t>(get_byte(bytes, offset + 1)) << 16) |
         (static_cast<std::uint32_t>(get_byte(bytes, offset + 2)) << 8) |
         static_cast<std::uint32_t>(get_byte(bytes, offset + 3));
}

auto unique_suffix() -> std::string {
  static std::atomic<unsigned> counter{0};
  const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
  return std::to_string(ticks) + "_" + std::to_string(counter.fetch_add(1));
}

struct TempFile {
  std::filesystem::path path;

  explicit TempFile(const std::string_view stem) {
    path =
      std::filesystem::temp_directory_path() / ("v30se_test_" + std::string(stem) + "_" + unique_suffix());
  }

  ~TempFile() {
    std::error_code error;
    std::filesystem::remove(path, error);
  }

  TempFile(const TempFile&) = delete;
  auto operator=(const TempFile&) -> TempFile& = delete;
  TempFile(TempFile&&) = delete;
  auto operator=(TempFile&&) -> TempFile& = delete;
};

auto write_bytes(const std::filesystem::path& path, const std::span<const Byte> bytes) -> bool {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) {
    return false;
  }
  for (const auto byte : bytes) {
    output.put(static_cast<char>(std::to_integer<unsigned char>(byte)));
  }
  return static_cast<bool>(output);
}

auto read_bytes(const std::filesystem::path& path) -> std::vector<Byte> {
  std::ifstream input(path, std::ios::binary | std::ios::ate);
  if (!input) {
    return {};
  }
  const auto end = input.tellg();
  if (end <= 0) {
    return {};
  }
  std::vector<Byte> bytes(static_cast<std::size_t>(end));
  input.seekg(0, std::ios::beg);
  for (auto& byte : bytes) {
    char value = '\0';
    if (!input.get(value)) {
      return {};
    }
    byte = make_byte(static_cast<std::uint8_t>(static_cast<unsigned char>(value)));
  }
  return bytes;
}

auto make_synthetic_firmware() -> std::vector<Byte> {
  std::vector<Byte> firmware(0x10101);
  for (std::size_t i = 0; i < firmware.size(); ++i) {
    firmware.at(i) = make_byte(static_cast<std::uint8_t>(((i * 37U) + 11U) & 0xFFU));
  }
  firmware.at(0) = make_byte('E');
  firmware.at(1) = make_byte('D');
  firmware.at(2) = make_byte('L');
  firmware.at(3) = make_byte('A');
  return firmware;
}

auto synthetic_checksum(const std::span<const Byte> firmware) -> std::uint8_t {
  std::uint32_t sum = 0;
  for (const auto byte : firmware.subspan(0x100, 65536)) {
    sum = (sum + get_u8(byte)) & 0xFFU;
  }
  return static_cast<std::uint8_t>(sum);
}

void test_sha256_and_firmware() {
  constexpr std::string_view abc = "abc";
  const auto digest = scanner::core::sha256(as_byte_view(abc));
  EXPECT_EQ(scanner::core::hex_encode(as_byte_view(digest)),
            std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  constexpr std::string_view empty;
  const auto empty_digest = scanner::core::sha256(as_byte_view(empty));
  EXPECT_EQ(scanner::core::hex_encode(as_byte_view(empty_digest)),
            std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));

  std::vector<Byte> firmware = make_synthetic_firmware();
  const std::string synthetic_hash = scanner::core::sha256_hex(firmware);
  FirmwarePolicy unverified;
  unverified.allow_unverified = true;
  auto parsed = scanner::core::parse_firmware(firmware, unverified);
  EXPECT_OK(parsed);
  if (parsed) {
    EXPECT_EQ(parsed->body.size(), std::size_t{0x10001});
    EXPECT_EQ(parsed->origin, FirmwareOrigin::unverified);
    EXPECT_EQ(parsed->checksum(), synthetic_checksum(firmware));
    EXPECT_EQ(parsed->sha256, synthetic_hash);
  }
  EXPECT_ERROR(scanner::core::parse_firmware(firmware, {}), SCANNER_STATUS_FIRMWARE_MISMATCH);

  FirmwarePolicy exact;
  exact.expected_sha256 = synthetic_hash;
  auto exact_result = scanner::core::parse_firmware(firmware, exact);
  EXPECT_OK(exact_result);
  if (exact_result) {
    EXPECT_EQ(exact_result->sha256, synthetic_hash);
  }

  FirmwarePolicy wrong_hash;
  wrong_hash.expected_sha256 = std::string(64, '0');
  EXPECT_ERROR(scanner::core::parse_firmware(firmware, wrong_hash), SCANNER_STATUS_FIRMWARE_MISMATCH);
  std::vector truncated(firmware.begin(), firmware.begin() + 0x100);
  EXPECT_ERROR(scanner::core::parse_firmware(truncated, unverified), SCANNER_STATUS_FIRMWARE_MISMATCH);
  std::vector<Byte> bad_magic = firmware;
  bad_magic.at(0) = make_byte('X');
  EXPECT_ERROR(scanner::core::parse_firmware(bad_magic, unverified), SCANNER_STATUS_FIRMWARE_MISMATCH);

  TempFile const firmware_file("firmware.bin");
  if (!write_bytes(firmware_file.path, firmware)) {
    report_failure(std::source_location::current(), "write synthetic firmware file");
    return;
  }
  auto loaded = scanner::core::load_firmware_file(firmware_file.path, exact);
  EXPECT_OK(loaded);
  if (loaded) {
    EXPECT_EQ(loaded->sha256, synthetic_hash);
  }
  std::filesystem::path missing_firmware_path = firmware_file.path;
  missing_firmware_path += ".missing";
  EXPECT_ERROR(scanner::core::load_firmware_file(missing_firmware_path, exact), SCANNER_STATUS_IO);

  EXPECT_EQ(scanner::core::classify_firmware(scanner::core::kV30SeWindowsFirmwareSha256),
            FirmwareOrigin::v30_se_windows);
  EXPECT_EQ(scanner::core::classify_firmware(scanner::core::kReferenceV30WindowsFirmwareSha256),
            FirmwareOrigin::reference_v30_windows);
  EXPECT_EQ(scanner::core::classify_firmware(scanner::core::kReferenceGtf720LinuxFirmwareSha256),
            FirmwareOrigin::reference_gt_f720_linux);
  EXPECT_EQ(scanner::core::classify_firmware("not-a-hash"), FirmwareOrigin::unverified);
}

// This scenario checks many independent scan-plan branches in one readable sequence.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_scan_options_and_plan() {
  constexpr ScanOptions product_defaults;
  EXPECT_EQ(product_defaults.mode, ColorMode::rgb);
  EXPECT_EQ(product_defaults.bit_depth, BitDepth::eight);
  EXPECT_EQ(product_defaults.x_dpi, 300);
  EXPECT_EQ(product_defaults.y_dpi, 300);
  EXPECT_EQ(product_defaults.left, 0U);
  EXPECT_EQ(product_defaults.top, 0U);
  EXPECT_EQ(product_defaults.width, 2480U);
  EXPECT_EQ(product_defaults.height, 3508U);
  EXPECT_EQ(product_defaults.block_lines, std::uint8_t{2});
  EXPECT_OK(scanner::core::validate_scan_options(product_defaults));

  ScanOptions defaults = product_defaults;
  defaults.bit_depth = BitDepth::sixteen;
  defaults.width = 64;
  defaults.height = 64;
  EXPECT_OK(scanner::core::validate_scan_options(defaults));
  EXPECT_EQ(DriverOptions{}.io_timeout.count(), std::int64_t{30000});

  auto mismatched_dpi = defaults;
  mismatched_dpi.x_dpi = 600;
  mismatched_dpi.y_dpi = 300;
  EXPECT_ERROR(scanner::core::validate_scan_options(mismatched_dpi), SCANNER_STATUS_NOT_SUPPORTED);

  auto invalid_dpi = defaults;
  invalid_dpi.x_dpi = 301;
  invalid_dpi.y_dpi = 301;
  EXPECT_ERROR(scanner::core::validate_scan_options(invalid_dpi), SCANNER_STATUS_NOT_SUPPORTED);

  auto zero_width = defaults;
  zero_width.width = 0;
  EXPECT_ERROR(scanner::core::validate_scan_options(zero_width), SCANNER_STATUS_INVALID_ARGUMENT);

  auto wide = defaults;
  wide.left = 0x10000;
  EXPECT_ERROR(scanner::core::validate_scan_options(wide), SCANNER_STATUS_INVALID_ARGUMENT);

  const auto block = scanner::core::detail::build_scan_parameter_block(defaults);
  EXPECT_EQ(read_le32(std::span(block).subspan(0, 4)), 300U);
  EXPECT_EQ(read_le32(std::span(block).subspan(4, 4)), 300U);
  EXPECT_EQ(read_le32(std::span(block).subspan(8, 4)), 0U);
  EXPECT_EQ(read_le32(std::span(block).subspan(12, 4)), 0U);
  EXPECT_EQ(read_le32(std::span(block).subspan(16, 4)), 64U);
  EXPECT_EQ(read_le32(std::span(block).subspan(20, 4)), 64U);
  EXPECT_EQ(get_u8(block.at(24)), std::uint8_t{0x13});
  EXPECT_EQ(get_u8(block.at(25)), std::uint8_t{0x10});
  EXPECT_EQ(get_u8(block.at(26)), std::uint8_t{0x00});
  EXPECT_EQ(get_u8(block.at(27)), std::uint8_t{0x00});
  EXPECT_EQ(read_le32(std::span(block).subspan(28, 4)), 2U);

  auto custom = defaults;
  custom.mode = ColorMode::grayscale;
  custom.bit_depth = BitDepth::eight;
  custom.left = 12;
  custom.top = 34;
  custom.width = 56;
  custom.height = 78;
  custom.block_lines = 9;
  const auto custom_block = scanner::core::detail::build_scan_parameter_block(custom);
  EXPECT_EQ(get_u8(custom_block.at(24)), std::uint8_t{0x00});
  EXPECT_EQ(get_u8(custom_block.at(25)), std::uint8_t{0x08});
  EXPECT_EQ(read_le32(std::span(custom_block).subspan(8, 4)), 12U);
  EXPECT_EQ(read_le32(std::span(custom_block).subspan(12, 4)), 34U);
  EXPECT_EQ(read_le32(std::span(custom_block).subspan(16, 4)), 56U);
  EXPECT_EQ(read_le32(std::span(custom_block).subspan(20, 4)), 78U);
  EXPECT_EQ(read_le32(std::span(custom_block).subspan(28, 4)), 9U);

  auto plan = scanner::core::detail::build_scan_plan(defaults);
  EXPECT_OK(plan);
  if (!plan) {
    return;
  }
  EXPECT_EQ(plan->size(), std::size_t{111});
  EXPECT_EQ(plan->front().write, (std::vector{make_byte(0x1E), make_byte(0x53)}));
  std::vector<std::size_t> image_chunk_sizes;
  bool saw_parameter_block = false;
  bool saw_image_metadata = false;
  for (const auto& [write, reads] : *plan) {
    if (write.size() == 42) {
      saw_parameter_block = true;
    }
    if (write == std::vector{make_byte(0x1E), make_byte(0x47)} && !reads.empty() &&
        reads.front().kind == scanner::core::detail::ReadKind::image) {
      image_chunk_sizes.clear();
      for (const auto& read : reads) {
        image_chunk_sizes.push_back(read.size);
        if (read.image.lines == 28 && read.image.stride == 384U * 6U &&
            read.image.valid_row_bytes == 64U * 6U && read.image.bytes_per_sample == 2 &&
            read.image.channels == 3) {
          saw_image_metadata = true;
        }
      }
    }
  }
  EXPECT_TRUE(saw_parameter_block);
  EXPECT_TRUE(saw_image_metadata);
  EXPECT_EQ(image_chunk_sizes.size(), std::size_t{3});
  if (image_chunk_sizes.size() == 3) {
    EXPECT_EQ(image_chunk_sizes.at(0), std::size_t{64520});
    EXPECT_EQ(image_chunk_sizes.at(1), std::size_t{64520});
    EXPECT_EQ(image_chunk_sizes.at(2), std::size_t{46088});
  }

  for (constexpr std::array<std::uint16_t, 7> all_dpi{100, 200, 300, 600, 1200, 2400, 4800};
       const auto dpi : all_dpi) {
    ScanOptions options;
    options.x_dpi = dpi;
    options.y_dpi = dpi;
    options.width = 16;
    options.height = 8;
    auto const dpi_plan = scanner::core::detail::build_scan_plan(options);
    EXPECT_OK(dpi_plan);
  }

  auto binary_options = defaults;
  binary_options.mode = ColorMode::binary;
  binary_options.width = 16;
  binary_options.height = 4;
  const auto binary_block = scanner::core::detail::build_scan_parameter_block(binary_options);
  EXPECT_EQ(get_u8(binary_block.at(24)), std::uint8_t{0x00});
  EXPECT_EQ(get_u8(binary_block.at(25)), std::uint8_t{0x01});
  auto const binary_plan = scanner::core::detail::build_scan_plan(binary_options);
  EXPECT_OK(binary_plan);
}

// Sequential golden-plan assertions share one fixture.
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
void test_windows_official_plan_details() {
  ScanOptions defaults;
  defaults.bit_depth = BitDepth::sixteen;
  defaults.width = 64;
  defaults.height = 64;
  auto plan = scanner::core::detail::build_scan_plan(defaults);
  EXPECT_OK(plan);
  if (!plan) {
    return;
  }

  const auto e41 = plan_payloads_after(*plan, 0x41);
  EXPECT_EQ(e41.size(), std::size_t{5});
  if (e41.size() == 5) {
    EXPECT_EQ(read_le16(std::span(e41.at(1)).subspan(0, 2)), std::uint16_t{77});
    EXPECT_EQ(read_le16(std::span(e41.at(1)).subspan(2, 2)), std::uint16_t{589});
    EXPECT_EQ(read_le32(std::span(e41.at(1)).subspan(4, 4)), 16U);
    EXPECT_EQ(read_le16(std::span(e41.at(1)).subspan(18, 2)), std::uint16_t{16});
    EXPECT_EQ(read_le32(std::span(e41.at(2)).subspan(4, 4)), 64U);
    EXPECT_EQ(read_le32(std::span(e41.at(3)).subspan(4, 4)), 64U);
    EXPECT_EQ(read_le32(std::span(e41.at(4)).subspan(4, 4)), 76U);
    EXPECT_EQ(read_le16(std::span(e41.at(4)).subspan(18, 2)), std::uint16_t{28});
  }

  const auto e01 = plan_payloads_after(*plan, 0x01);
  EXPECT_EQ(e01.size(), std::size_t{3});
  if (e01.size() == 3) {
    EXPECT_EQ(read_le32(std::span(e01.at(1))), 772U);
    EXPECT_EQ(get_u8(e01.at(1).at(6)), std::uint8_t{0x3F});
    EXPECT_EQ(get_u8(e01.at(1).at(8)), std::uint8_t{0x3F});
    EXPECT_EQ(get_u8(e01.at(1).at(10)), std::uint8_t{0x18});
    EXPECT_EQ(read_le32(std::span(e01.at(2))), 712U);
  }

  const auto e46 = plan_payloads_after(*plan, 0x46);
  EXPECT_EQ(e46.size(), std::size_t{1});
  if (e46.size() == 1) {
    EXPECT_TRUE(bytes_equal(e46.at(0), {0x04, 0x01, 0x00, 0x0D, 0x00, 0x00, 0x00, 0x00}));
  }

  const auto e47 = plan_e47_totals(*plan);
  EXPECT_TRUE(e47.size() >= 4);
  if (e47.size() >= 4) {
    EXPECT_EQ(e47.at(0), std::size_t{392});
    EXPECT_EQ(e47.at(1), std::size_t{49160});
    EXPECT_EQ(e47.at(2), std::size_t{196616});
  }

  const auto uploads = plan_table_uploads(*plan);
  bool saw_zero_table = false;
  const TableUpload* branch2_upload = nullptr;
  for (const auto& upload : uploads) {
    if (bytes_equal(upload.header, {0x05, 0x00, 0x08, 0x01, 0x02, 0x00, 0x0C, 0x00}) &&
        upload.payload.size() == 3072) {
      saw_zero_table = true;
    }
    if (branch2_upload == nullptr &&
        bytes_equal(upload.header, {0x04, 0x00, 0x00, 0x01, 0x02, 0x00, 0x08, 0x00}) &&
        upload.payload.size() == 2048) {
      branch2_upload = &upload;
    }
  }
  EXPECT_TRUE(saw_zero_table);
  EXPECT_TRUE(branch2_upload != nullptr);
  if (branch2_upload != nullptr) {
    EXPECT_EQ(scanner::core::sha256_hex(branch2_upload->payload),
              std::string("fc9c36831e5caa9357a7ca1dd9f593666e1de856d361adbb3f456238b1823925"));
  }

  auto mode0_plan = scanner::core::detail::build_scan_plan(defaults, false);
  EXPECT_OK(mode0_plan);
  if (mode0_plan) {
    EXPECT_EQ(mode0_plan->size(), std::size_t{109});
    EXPECT_EQ(plan_command_count(*mode0_plan, 0x1E, 0x86), std::size_t{2});
    EXPECT_EQ(plan_command_count(*mode0_plan, 0x1B, 0x25), std::size_t{0});
  }
  EXPECT_EQ(plan_command_count(*plan, 0x1B, 0x25), std::size_t{2});

  ScanOptions wide600;
  wide600.bit_depth = BitDepth::sixteen;
  wide600.x_dpi = 600;
  wide600.y_dpi = 600;
  wide600.width = 512;
  wide600.height = 8;
  auto wide600_plan = scanner::core::detail::build_scan_plan(wide600);
  EXPECT_OK(wide600_plan);
  if (wide600_plan) {
    const auto p41 = plan_payloads_after(*wide600_plan, 0x41);
    EXPECT_EQ(p41.size(), std::size_t{5});
    if (p41.size() == 5) {
      EXPECT_EQ(read_le16(std::span(p41.at(1)).subspan(2, 2)), std::uint16_t{0x0277});
      EXPECT_EQ(read_le32(std::span(p41.at(4)).subspan(4, 4)), 32U);
      EXPECT_EQ(read_le16(std::span(p41.at(4)).subspan(18, 2)), std::uint16_t{21});
    }
    const auto p01 = plan_payloads_after(*wide600_plan, 0x01);
    EXPECT_EQ(p01.size(), std::size_t{3});
    if (p01.size() == 3) {
      EXPECT_EQ(read_le32(std::span(p01.at(2))), 236U);
    }
    const auto chunks = plan_last_image_chunk_sizes(*wide600_plan);
    EXPECT_EQ(chunks.size(), std::size_t{2});
    if (chunks.size() == 2) {
      EXPECT_EQ(chunks.at(0), std::size_t{64520});
      EXPECT_EQ(chunks.at(1), std::size_t{33800});
    }
  }

  ScanOptions max4800;
  max4800.bit_depth = BitDepth::sixteen;
  max4800.x_dpi = 4800;
  max4800.y_dpi = 4800;
  max4800.width = 16;
  max4800.height = 5;
  auto max4800_plan = scanner::core::detail::build_scan_plan(max4800);
  EXPECT_OK(max4800_plan);
  if (max4800_plan) {
    const auto p41 = plan_payloads_after(*max4800_plan, 0x41);
    EXPECT_EQ(p41.size(), std::size_t{5});
    if (p41.size() == 5) {
      EXPECT_EQ(read_le16(std::span(p41.at(1)).subspan(0, 2)), std::uint16_t{880});
      EXPECT_EQ(read_le16(std::span(p41.at(1)).subspan(2, 2)), std::uint16_t{896});
      EXPECT_EQ(read_le32(std::span(p41.at(4)).subspan(4, 4)), 254U);
      EXPECT_EQ(read_le16(std::span(p41.at(4)).subspan(18, 2)), std::uint16_t{254});
    }
    const auto p01 = plan_payloads_after(*max4800_plan, 0x01);
    EXPECT_EQ(p01.size(), std::size_t{3});
    if (p01.size() == 3) {
      EXPECT_EQ(read_le32(std::span(p01.at(2))), 235U);
    }
    const auto chunks = plan_last_image_chunk_sizes(*max4800_plan);
    EXPECT_EQ(chunks.size(), std::size_t{1});
    if (chunks.size() == 1) {
      EXPECT_EQ(chunks.at(0), std::size_t{24392});
    }
    bool saw_1eb0 = false;
    for (const auto& [write, reads] : *max4800_plan) {
      if (is_plan_command(write, 0x1E, 0xB0) && reads.size() == 1 && reads.at(0).size == 28) {
        saw_1eb0 = true;
      }
    }
    EXPECT_TRUE(saw_1eb0);
  }

  ScanOptions binary600;
  binary600.x_dpi = 600;
  binary600.y_dpi = 600;
  binary600.mode = ColorMode::binary;
  binary600.width = 64;
  binary600.height = 3;
  auto binary600_plan = scanner::core::detail::build_scan_plan(binary600);
  EXPECT_OK(binary600_plan);
  if (binary600_plan) {
    const auto p46 = plan_payloads_after(*binary600_plan, 0x46);
    EXPECT_EQ(p46.size(), std::size_t{1});
    if (p46.size() == 1) {
      EXPECT_TRUE(bytes_equal(p46.at(0), {0x03, 0x01, 0xC0, 0x0D, 0x00, 0x00, 0x00, 0x00}));
    }
    const auto p21 = plan_payloads_after(*binary600_plan, 0x21);
    const auto p22 = plan_payloads_after(*binary600_plan, 0x22);
    EXPECT_EQ(p21.size(), std::size_t{3});
    EXPECT_EQ(p22.size(), std::size_t{4});
    for (const auto& payload : p21) {
      EXPECT_TRUE(payload.size() >= 2 && get_u8(payload.at(0)) == 0xC0 && get_u8(payload.at(1)) == 0x0D);
    }
    for (const auto& payload : p22) {
      EXPECT_TRUE(payload.size() >= 2 && get_u8(payload.at(0)) == 0xC0 && get_u8(payload.at(1)) == 0x0D);
    }
    const auto uploads600 = plan_table_uploads(*binary600_plan);
    bool saw_second = false;
    for (const auto& [header, payload] : uploads600) {
      if (bytes_equal(header, {0x04, 0x00, 0x00, 0x01, 0x02, 0x02, 0x00, 0x00}) && payload.size() == 2) {
        saw_second = bytes_equal(payload, {0xDC, 0x00});
      }
    }
    EXPECT_TRUE(saw_second);
    EXPECT_TRUE(!uploads600.empty());
    if (!uploads600.empty()) {
      EXPECT_TRUE(bytes_equal(uploads600.back().header, {0x04, 0x00, 0x00, 0x01, 0x02, 0x00, 0x08, 0x00}));
      EXPECT_EQ(scanner::core::sha256_hex(uploads600.back().payload),
                std::string("55a98fd989b7e4c5606cb4125238187259e1ac8651693b06030b6587281ef7f5"));
    }
  }

  auto const check_start = [&](const ScanOptions& options, const RangeEnds expected) -> void {
    const auto start_plan = scanner::core::detail::build_scan_plan(options);
    EXPECT_OK(start_plan);
    if (!start_plan) {
      return;
    }
    const auto p41 = plan_payloads_after(*start_plan, 0x41);
    EXPECT_EQ(p41.size(), std::size_t{5});
    if (p41.size() == 5) {
      EXPECT_EQ(read_le16(std::span(p41.at(1)).subspan(0, 2)), expected.start);
      EXPECT_EQ(read_le16(std::span(p41.at(1)).subspan(2, 2)), expected.end);
    }
  };

  ScanOptions left100;
  left100.bit_depth = BitDepth::sixteen;
  left100.x_dpi = 100;
  left100.y_dpi = 100;
  left100.left = 7;
  left100.width = 64;
  left100.height = 3;
  check_start(left100, RangeEnds{.start = 105, .end = 361});

  ScanOptions left300 = left100;
  left300.x_dpi = 300;
  left300.y_dpi = 300;
  check_start(left300, RangeEnds{.start = 90, .end = 602});

  ScanOptions left4800 = left100;
  left4800.x_dpi = 4800;
  left4800.y_dpi = 4800;
  left4800.left = 15;
  check_start(left4800, RangeEnds{.start = 896, .end = 960});

  ScanOptions odd100;
  odd100.bit_depth = BitDepth::sixteen;
  odd100.x_dpi = 100;
  odd100.y_dpi = 100;
  odd100.width = 7;
  odd100.height = 3;
  const auto odd_block = scanner::core::detail::build_scan_parameter_block(odd100);
  EXPECT_EQ(read_le32(std::span(odd_block).subspan(16, 4)), 7U);
  auto odd100_plan = scanner::core::detail::build_scan_plan(odd100);
  EXPECT_OK(odd100_plan);
  if (odd100_plan) {
    const auto p41 = plan_payloads_after(*odd100_plan, 0x41);
    EXPECT_EQ(p41.size(), std::size_t{5});
    if (p41.size() == 5) {
      EXPECT_EQ(read_le16(std::span(p41.at(1)).subspan(0, 2)), std::uint16_t{77});
      EXPECT_EQ(read_le16(std::span(p41.at(1)).subspan(2, 2)), std::uint16_t{141});
    }
    bool checked_image = false;
    for (auto it = odd100_plan->rbegin(); it != odd100_plan->rend(); ++it) {
      if (!is_plan_command(it->write, 0x1E, 0x47)) {
        continue;
      }
      checked_image = true;
      EXPECT_EQ(it->reads.size(), std::size_t{1});
      if (!it->reads.empty()) {
        EXPECT_EQ(it->reads.at(0).image.stride, 96U);
        EXPECT_EQ(it->reads.at(0).image.valid_row_bytes, 42U);
        EXPECT_EQ(it->reads.at(0).size, std::size_t{680});
      }
      break;
    }
    EXPECT_TRUE(checked_image);
  }

  ScanOptions tile300;
  tile300.bit_depth = BitDepth::sixteen;
  tile300.x_dpi = 300;
  tile300.y_dpi = 300;
  tile300.width = 385;
  tile300.height = 5;
  auto tile300_plan = scanner::core::detail::build_scan_plan(tile300);
  EXPECT_OK(tile300_plan);
  if (tile300_plan) {
    const auto p41 = plan_payloads_after(*tile300_plan, 0x41);
    EXPECT_EQ(p41.size(), std::size_t{5});
    if (p41.size() == 5) {
      EXPECT_EQ(read_le16(std::span(p41.at(1)).subspan(0, 2)), std::uint16_t{77});
      EXPECT_EQ(read_le16(std::span(p41.at(1)).subspan(2, 2)), std::uint16_t{1101});
    }
    const auto chunks = plan_last_image_chunk_sizes(*tile300_plan);
    EXPECT_EQ(chunks.size(), std::size_t{2});
    if (chunks.size() == 2) {
      EXPECT_EQ(chunks.at(0), std::size_t{64520});
      EXPECT_EQ(chunks.at(1), std::size_t{13832});
    }
  }

  auto const check_top_payload = [&](const ScanOptions& options,
                                     const std::uint32_t expected_value,
                                     const std::array<std::uint8_t, 3> markers) -> void {
    const auto top_plan = scanner::core::detail::build_scan_plan(options);
    EXPECT_OK(top_plan);
    if (!top_plan) {
      return;
    }
    const auto p01 = plan_payloads_after(*top_plan, 0x01);
    EXPECT_EQ(p01.size(), std::size_t{3});
    if (p01.size() == 3) {
      EXPECT_EQ(read_le32(std::span(p01.at(1))), expected_value);
      EXPECT_EQ(get_u8(p01.at(1).at(6)), markers.at(0));
      EXPECT_EQ(get_u8(p01.at(1).at(8)), markers.at(1));
      EXPECT_EQ(get_u8(p01.at(1).at(10)), markers.at(2));
    }
  };

  ScanOptions top100;
  top100.bit_depth = BitDepth::sixteen;
  top100.x_dpi = 100;
  top100.y_dpi = 100;
  top100.width = 64;
  top100.height = 3;
  top100.top = 12;
  check_top_payload(top100, 876, std::array<std::uint8_t, 3>{0x3F, 0x3F, 0x18});
  {
    auto top_plan = scanner::core::detail::build_scan_plan(top100);
    EXPECT_OK(top_plan);
    if (top_plan) {
      bool saw_2048 = false;
      for (const auto& [header, payload] : plan_table_uploads(*top_plan)) {
        if (bytes_equal(header, {0x04, 0x00, 0x00, 0x01, 0x02, 0x00, 0x08, 0x00}) && payload.size() == 2048) {
          saw_2048 = true;
        }
      }
      EXPECT_TRUE(saw_2048);
    }
  }

  top100.top = 13;
  check_top_payload(top100, 516, std::array<std::uint8_t, 3>{0xFF, 0xFF, 0x10});
  {
    auto top_plan = scanner::core::detail::build_scan_plan(top100);
    EXPECT_OK(top_plan);
    if (top_plan) {
      const auto top_uploads = plan_table_uploads(*top_plan);
      const auto range_upload = std::ranges::find_if(top_uploads, [](const TableUpload& upload) -> bool {
        return bytes_equal(upload.header, {0x04, 0x00, 0x00, 0x01, 0x02, 0x00, 0x02, 0x00}) &&
               upload.payload.size() == 512;
      });
      EXPECT_TRUE(range_upload != top_uploads.end());
      if (range_upload != top_uploads.end()) {
        EXPECT_EQ(scanner::core::sha256_hex(range_upload->payload),
                  std::string("d46a23a4122c044be80414a58c9cb77a10ff8f5764b28f873bf48410a2199500"));
      }
    }
  }

  ScanOptions top4800;
  top4800.bit_depth = BitDepth::sixteen;
  top4800.x_dpi = 4800;
  top4800.y_dpi = 4800;
  top4800.width = 64;
  top4800.height = 3;
  top4800.top = 140;
  check_top_payload(top4800, 518, std::array<std::uint8_t, 3>{0xFF, 0xFF, 0x10});

  ScanOptions split_before;
  split_before.bit_depth = BitDepth::sixteen;
  split_before.x_dpi = 600;
  split_before.y_dpi = 600;
  split_before.width = 4416;
  split_before.height = 1;
  auto split_before_plan = scanner::core::detail::build_scan_plan(split_before);
  EXPECT_OK(split_before_plan);
  if (split_before_plan) {
    const auto totals = plan_e47_totals(*split_before_plan);
    EXPECT_TRUE(totals.size() >= 4);
    if (totals.size() >= 4) {
      EXPECT_EQ(totals.at(0), std::size_t{392});
      EXPECT_EQ(totals.at(1), std::size_t{423944});
      EXPECT_EQ(totals.at(2), std::size_t{1695752});
    }
    const auto p41 = plan_payloads_after(*split_before_plan, 0x41);
    EXPECT_EQ(p41.size(), std::size_t{5});
    if (p41.size() == 5) {
      EXPECT_EQ(read_le32(std::span(p41.at(2)).subspan(4, 4)), 64U);
    }
  }

  ScanOptions split_after = split_before;
  split_after.width = 4432;
  auto split_after_plan = scanner::core::detail::build_scan_plan(split_after);
  EXPECT_OK(split_after_plan);
  if (split_after_plan) {
    const auto totals = plan_e47_totals(*split_after_plan);
    EXPECT_TRUE(totals.size() >= 5);
    if (totals.size() >= 5) {
      EXPECT_EQ(totals.at(0), std::size_t{392});
      EXPECT_EQ(totals.at(1), std::size_t{425480});
      EXPECT_EQ(totals.at(2), std::size_t{850952});
      EXPECT_EQ(totals.at(3), std::size_t{850952});
    }
    const auto p41 = plan_payloads_after(*split_after_plan, 0x41);
    EXPECT_EQ(p41.size(), std::size_t{6});
    if (p41.size() == 6) {
      EXPECT_EQ(read_le32(std::span(p41.at(2)).subspan(4, 4)), 32U);
      EXPECT_EQ(read_le32(std::span(p41.at(3)).subspan(4, 4)), 32U);
      EXPECT_EQ(read_le32(std::span(p41.at(4)).subspan(4, 4)), 32U);
      EXPECT_EQ(read_le32(std::span(p41.at(5)).subspan(4, 4)), 25U);
    }
  }

  ScanOptions multi_segment;
  multi_segment.x_dpi = 1200;
  multi_segment.y_dpi = 1200;
  multi_segment.mode = ColorMode::binary;
  multi_segment.width = 10000;
  multi_segment.height = 1;
  auto multi_plan = scanner::core::detail::build_scan_plan(multi_segment);
  EXPECT_OK(multi_plan);
  if (multi_plan) {
    const auto totals = plan_e47_totals(*multi_plan);
    EXPECT_TRUE(totals.size() >= 6);
    if (totals.size() >= 6) {
      EXPECT_EQ(totals.at(0), std::size_t{776});
      EXPECT_EQ(totals.at(1), std::size_t{960008});
      EXPECT_EQ(totals.at(2), std::size_t{1260008});
      EXPECT_EQ(totals.at(3), std::size_t{1260008});
      EXPECT_EQ(totals.at(4), std::size_t{1260008});
    }
    const auto p41 = plan_payloads_after(*multi_plan, 0x41);
    EXPECT_EQ(p41.size(), std::size_t{7});
    if (p41.size() == 7) {
      EXPECT_EQ(read_le32(std::span(p41.at(2)).subspan(4, 4)), 21U);
      EXPECT_EQ(read_le32(std::span(p41.at(3)).subspan(4, 4)), 21U);
      EXPECT_EQ(read_le32(std::span(p41.at(4)).subspan(4, 4)), 21U);
      EXPECT_EQ(read_le32(std::span(p41.at(5)).subspan(4, 4)), 21U);
      EXPECT_EQ(read_le32(std::span(p41.at(6)).subspan(4, 4)), 49U);
    }
    const auto chunks = plan_last_image_chunk_sizes(*multi_plan);
    EXPECT_EQ(chunks.size(), std::size_t{25});
    if (!chunks.empty()) {
      EXPECT_EQ(chunks.front(), std::size_t{60008});
      EXPECT_EQ(chunks.back(), std::size_t{30008});
    }
  }
}

// The real info-block regression walks the complete plan and asserts each selected field.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_v30se_real_info_block_plan() {
  const auto info = real_v30se_info_block();
  ScanOptions defaults;
  defaults.bit_depth = BitDepth::sixteen;
  defaults.width = 64;
  defaults.height = 64;

  const auto block = scanner::core::detail::build_scan_parameter_block(defaults, info);
  EXPECT_EQ(get_u8(block.at(24)), std::uint8_t{0x13});
  EXPECT_EQ(get_u8(block.at(25)), std::uint8_t{0x10});
  EXPECT_EQ(get_u8(block.at(28)), std::uint8_t{0x02});
  EXPECT_EQ(get_u8(block.at(29)), std::uint8_t{0x03});
  EXPECT_EQ(get_u8(block.at(33)), std::uint8_t{0x80});

  auto plan = scanner::core::detail::build_scan_plan(defaults, true, info);
  EXPECT_OK(plan);
  if (!plan) {
    return;
  }

  std::size_t status_queries = 0;
  std::size_t status_polls = 0;
  for (const auto& [write, reads] : *plan) {
    for (const auto& read : reads) {
      if (read.kind == scanner::core::detail::ReadKind::status) {
        ++status_queries;
      } else if (read.kind == scanner::core::detail::ReadKind::status_poll) {
        ++status_polls;
      }
    }
  }
  EXPECT_EQ(status_queries, std::size_t{2});
  EXPECT_EQ(status_polls, std::size_t{8});

  bool saw_1e04_poll = false;
  for (const auto& [write, reads] : *plan) {
    for (const auto& read : reads) {
      if (read.kind == scanner::core::detail::ReadKind::poll_1e04) {
        saw_1e04_poll = true;
      }
    }
  }
  EXPECT_TRUE(saw_1e04_poll);

  const auto p57 = plan_payloads_after(*plan, 0x57);
  EXPECT_EQ(p57.size(), std::size_t{2});
  for (const auto& payload : p57) {
    EXPECT_EQ(payload.size(), std::size_t{42});
    if (payload.size() == 42) {
      EXPECT_EQ(get_u8(payload.at(28)), std::uint8_t{0x02});
      EXPECT_EQ(get_u8(payload.at(29)), std::uint8_t{0x03});
      EXPECT_EQ(get_u8(payload.at(33)), std::uint8_t{0x80});
    }
  }

  const auto p41 = plan_payloads_after(*plan, 0x41);
  EXPECT_EQ(p41.size(), std::size_t{5});
  if (!p41.empty()) {
    EXPECT_EQ(p41.back().size(), std::size_t{22});
    if (p41.back().size() == 22) {
      EXPECT_EQ(get_u8(p41.back().at(16)), std::uint8_t{0x80});
    }
  }

  std::size_t tone_tables = 0;
  for (const auto& [header, payload] : plan_table_uploads(*plan)) {
    if (payload.size() != 8192) {
      continue;
    }
    ++tone_tables;
    EXPECT_EQ(scanner::core::sha256_hex(payload),
              std::string("76c7790739e2661f8794891d3d4158ed6419cc27271a0ab5a852787c0eaa5b47"));
  }
  EXPECT_EQ(tone_tables, std::size_t{3});

  auto zero_plan = scanner::core::detail::build_scan_plan(defaults);
  EXPECT_OK(zero_plan);
  if (zero_plan) {
    std::size_t zero_tables = 0;
    for (const auto& [header, payload] : plan_table_uploads(*zero_plan)) {
      if (payload.size() == 8192) {
        ++zero_tables;
        EXPECT_TRUE(std::ranges::all_of(payload, [](const Byte value) -> bool { return value == Byte{0}; }));
      }
    }
    EXPECT_EQ(zero_tables, std::size_t{3});
  }

  const std::vector invalid_info(41, Byte{0});
  EXPECT_ERROR(scanner::core::detail::build_scan_plan(defaults, true, invalid_info),
               SCANNER_STATUS_INVALID_ARGUMENT);
}

// End-to-end mock scan assertions share one device fixture.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_mock_end_to_end() {
  auto const transport = std::make_shared<MockTransport>();
  DriverOptions driver_options;
  V30SeDevice device(transport, driver_options);
  EXPECT_FALSE(device.is_open());
  EXPECT_ERROR(device.scan(ScanOptions{}), SCANNER_STATUS_INVALID_ARGUMENT);

  auto const opened = device.open();
  EXPECT_OK(opened);
  if (!opened) {
    return;
  }
  EXPECT_TRUE(device.is_open());
  EXPECT_ERROR(device.open(), SCANNER_STATUS_INVALID_ARGUMENT);
  const auto& caps = device.capabilities();
  EXPECT_EQ(caps.vendor_id, std::uint16_t{0x04B8});
  EXPECT_EQ(caps.product_id, std::uint16_t{0x0139});
  EXPECT_EQ(caps.model_id, std::uint16_t{0x8B});
  EXPECT_EQ(caps.optical_dpi, std::uint16_t{4800});
  EXPECT_EQ(caps.expected_firmware_sha256, std::string(scanner::core::kV30SeWindowsFirmwareSha256));
  EXPECT_TRUE(device.status().firmware_loaded);
  EXPECT_EQ(device.status().counter_query_mode, CounterQueryMode::ack_1b25);
  const auto open_writes = transport->writes();
  EXPECT_TRUE(open_writes.size() >= 2);
  if (open_writes.size() >= 2) {
    EXPECT_EQ(open_writes.at(0), (std::vector{make_byte(0x1B), make_byte(0x03)}));
    EXPECT_EQ(open_writes.at(1), (std::vector{make_byte(0x1E), make_byte(0x93)}));
  }
  bool saw_init_token = false;
  for (std::size_t i = 0; i + 1 < open_writes.size(); ++i) {
    if (open_writes.at(i) == std::vector{make_byte(0x1E), make_byte(0x8E)} &&
        open_writes.at(i + 1).size() == 6) {
      saw_init_token =
        get_u8(open_writes.at(i + 1).at(0)) == 0x0B && get_u8(open_writes.at(i + 1).at(1)) == 0x00;
      break;
    }
  }
  EXPECT_TRUE(saw_init_token);

  std::atomic progress_calls{0};
  std::uint32_t last_rows = 0;
  std::uint64_t last_bytes = 0;
  double last_fraction = 0.0;
  bool monotonic = true;
  ScanOptions defaults;
  defaults.bit_depth = BitDepth::sixteen;
  defaults.width = 64;
  defaults.height = 64;
  auto scan = device.scan(defaults, [&](const scanner::core::ScanProgress& progress) -> void {
    if (progress.rows_received < last_rows || progress.bytes_received < last_bytes) {
      monotonic = false;
    }
    ++progress_calls;
    last_rows = progress.rows_received;
    last_bytes = progress.bytes_received;
    last_fraction = progress.fraction;
  });
  EXPECT_OK(scan);
  if (!scan) {
    return;
  }
  EXPECT_OK(scan->validate());
  EXPECT_EQ(scan->width, 64U);
  EXPECT_EQ(scan->height, 64U);
  EXPECT_EQ(scan->format, PixelFormat::rgb16);
  EXPECT_EQ(scan->pixels.size(), std::size_t{64U} * 64U * 6U);
  EXPECT_EQ(progress_calls.load(), 64);
  EXPECT_EQ(last_rows, 64U);
  EXPECT_EQ(last_fraction, 1.0);
  EXPECT_TRUE(monotonic);
  EXPECT_TRUE(!device.calibration_trace().empty());
  EXPECT_EQ(device.status().maintenance_counter, 0x9E4U);
  const auto row0 = scan->row(0);
  const auto row1 = scan->row(1);
  const auto row22 = scan->row(22);
  EXPECT_EQ(read_le16(std::span(row0).subspan(0, 2)), std::uint16_t{64});
  EXPECT_EQ(read_le16(std::span(row0).subspan(2, 2)), std::uint16_t{4160});
  EXPECT_EQ(read_le16(std::span(row0).subspan(4, 2)), std::uint16_t{8256});
  EXPECT_EQ(read_le16(std::span(row1).subspan(0, 2)), std::uint16_t{1088});
  EXPECT_EQ(read_le16(std::span(row22).subspan(0, 2)), std::uint16_t{6208});

  ScanOptions gray8_options;
  gray8_options.mode = ColorMode::grayscale;
  gray8_options.bit_depth = BitDepth::eight;
  gray8_options.width = 8;
  gray8_options.height = 4;
  auto gray8 = device.scan(gray8_options);
  EXPECT_OK(gray8);
  if (gray8) {
    EXPECT_OK(gray8->validate());
    EXPECT_EQ(gray8->format, PixelFormat::gray8);
    EXPECT_EQ(gray8->pixels.size(), std::size_t{32});
    EXPECT_EQ(get_u8(test_at(gray8->row(0), 0)), std::uint8_t{64});
  }

  ScanOptions gray16_options;
  gray16_options.mode = ColorMode::grayscale;
  gray16_options.bit_depth = BitDepth::sixteen;
  gray16_options.width = 4;
  gray16_options.height = 2;
  auto gray16 = device.scan(gray16_options);
  EXPECT_OK(gray16);
  if (gray16) {
    EXPECT_EQ(gray16->format, PixelFormat::gray16);
    EXPECT_EQ(read_le16(std::span(gray16->row(0))), std::uint16_t{4160});
    EXPECT_EQ(read_le16(std::span(gray16->row(1))), std::uint16_t{5184});
  }

  ScanOptions binary_options;
  binary_options.mode = ColorMode::binary;
  binary_options.width = 16;
  binary_options.height = 4;
  auto binary = device.scan(binary_options);
  EXPECT_OK(binary);
  if (binary) {
    EXPECT_OK(binary->validate());
    EXPECT_EQ(binary->format, PixelFormat::gray8);
    EXPECT_EQ(binary->stride(), std::size_t{16});
    EXPECT_EQ(binary->pixels.size(), std::size_t{64});
    EXPECT_EQ(get_u8(test_at(binary->row(0), 0)), std::uint8_t{64});
    PipelineOptions binary_pipeline;
    binary_pipeline.output_color_mode = ColorMode::binary;
    auto packed = scanner::core::apply_image_pipeline(std::move(*binary), binary_pipeline);
    EXPECT_OK(packed);
    if (packed) {
      EXPECT_EQ(packed->format, PixelFormat::binary1);
      EXPECT_EQ(packed->stride(), std::size_t{2});
    }
  }

  ScanOptions unaligned_100_options;
  unaligned_100_options.x_dpi = 100;
  unaligned_100_options.y_dpi = 100;
  unaligned_100_options.bit_depth = BitDepth::sixteen;
  unaligned_100_options.width = 8;
  unaligned_100_options.height = 4;
  auto unaligned_100 = device.scan(unaligned_100_options);
  EXPECT_OK(unaligned_100);
  if (unaligned_100) {
    EXPECT_EQ(unaligned_100->format, PixelFormat::rgb16);
    EXPECT_EQ(read_le16(std::span(unaligned_100->row(0))), std::uint16_t{64});
  }

  auto const mode0_transport = std::make_shared<MockTransport>(MockScannerOptions{
    .status_byte2 = 0x01,
  });
  V30SeDevice mode0_device(mode0_transport);
  EXPECT_OK(mode0_device.open());
  if (mode0_device.is_open()) {
    EXPECT_EQ(mode0_device.status().counter_query_mode, CounterQueryMode::status_1e86);
    ScanOptions mode0_options;
    mode0_options.bit_depth = BitDepth::sixteen;
    mode0_options.width = 8;
    mode0_options.height = 4;
    EXPECT_OK(mode0_device.scan(mode0_options));
    EXPECT_EQ(mode0_device.status().maintenance_counter, 0x9E4U);
    bool saw_1e86 = false;
    for (const auto& write : mode0_transport->writes()) {
      if (write == std::vector{make_byte(0x1E), make_byte(0x86)}) {
        saw_1e86 = true;
        break;
      }
    }
    EXPECT_TRUE(saw_1e86);
  }

  auto const short_transport = std::make_shared<MockTransport>(MockScannerOptions{
    .max_read_chunk = 13,
  });
  V30SeDevice short_device(short_transport);
  EXPECT_OK(short_device.open());
  ScanOptions short_options;
  short_options.bit_depth = BitDepth::sixteen;
  short_options.width = 16;
  short_options.height = 8;
  auto short_scan = short_device.scan(short_options);
  EXPECT_OK(short_scan);
  if (short_scan) {
    EXPECT_EQ(read_le16(std::span(short_scan->row(0))), std::uint16_t{64});
    EXPECT_EQ(read_le16(std::span(short_scan->row(1))), std::uint16_t{1088});
  }

  auto const error_transport = std::make_shared<MockTransport>(MockScannerOptions{
    .inject_protocol_error = true,
  });
  V30SeDevice error_device(error_transport);
  EXPECT_OK(error_device.open());
  auto error_options = defaults;
  error_options.width = 8;
  error_options.height = 4;
  EXPECT_ERROR(error_device.scan(error_options), SCANNER_STATUS_PROTOCOL);

  auto const cancel_transport = std::make_shared<MockTransport>();
  V30SeDevice cancel_device(cancel_transport);
  EXPECT_OK(cancel_device.open());
  std::atomic cancel_now{false};
  auto cancel_options = defaults;
  auto const cancelled_scan = cancel_device.scan(
    cancel_options,
    [&](const scanner::core::ScanProgress& progress) -> void {
      if (progress.rows_received >= 1) {
        cancel_now.store(true);
      }
    },
    [&] -> bool { return cancel_now.load(); });
  EXPECT_ERROR(cancelled_scan, SCANNER_STATUS_CANCELLED);
  bool saw_cancel_command = false;
  const std::vector cancel_command{make_byte(0x1E), make_byte(0x18)};
  for (const auto& entry : cancel_transport->writes()) {
    if (entry == cancel_command) {
      saw_cancel_command = true;
      break;
    }
  }
  EXPECT_TRUE(saw_cancel_command);
  EXPECT_OK(cancel_device.cancel());
  ScanOptions after_cancel_options;
  after_cancel_options.bit_depth = BitDepth::sixteen;
  after_cancel_options.width = 8;
  after_cancel_options.height = 4;
  EXPECT_OK(cancel_device.scan(after_cancel_options));

  auto const upload_transport = std::make_shared<MockTransport>(MockScannerOptions{
    .firmware_loaded = false,
    .force_firmware_upload_once = true,
  });
  DriverOptions missing_firmware_options;
  V30SeDevice missing_firmware_device(upload_transport, missing_firmware_options);
  EXPECT_ERROR(missing_firmware_device.open(), SCANNER_STATUS_FIRMWARE_REQUIRED);

  std::vector<Byte> firmware = make_synthetic_firmware();
  TempFile const firmware_file("firmware.bin");
  if (!write_bytes(firmware_file.path, firmware)) {
    report_failure(std::source_location::current(), "write firmware for upload test");
    return;
  }
  const std::string firmware_hash = scanner::core::sha256_hex(firmware);

  auto const mismatch_transport = std::make_shared<MockTransport>(MockScannerOptions{
    .firmware_loaded = false,
  });
  DriverOptions mismatch_options;
  mismatch_options.firmware_path = firmware_file.path;
  V30SeDevice mismatch_device(mismatch_transport, mismatch_options);
  EXPECT_ERROR(mismatch_device.open(), SCANNER_STATUS_FIRMWARE_MISMATCH);

  auto const upload_ok_transport = std::make_shared<MockTransport>(MockScannerOptions{
    .firmware_loaded = false,
    .force_firmware_upload_once = true,
  });
  DriverOptions upload_options;
  upload_options.firmware_path = firmware_file.path;
  upload_options.firmware_policy.allow_unverified = true;
  upload_options.firmware_policy.expected_sha256 = firmware_hash;
  V30SeDevice upload_device(upload_ok_transport, upload_options);
  EXPECT_OK(upload_device.open());
  if (upload_device.is_open()) {
    EXPECT_TRUE(upload_device.status().firmware_loaded);
    const auto upload_writes = upload_ok_transport->writes();
    EXPECT_TRUE(upload_writes.size() >= 2);
    if (upload_writes.size() >= 2) {
      EXPECT_EQ(upload_writes.at(0), (std::vector{make_byte(0x1B), make_byte(0x03)}));
      EXPECT_EQ(upload_writes.at(1), (std::vector{make_byte(0x1B), make_byte(0x06)}));
    }
    bool saw_start = false;
    bool saw_size = false;
    bool saw_body = false;
    bool saw_checksum = false;
    bool saw_end = false;
    bool saw_boot = false;
    const auto expected_checksum = synthetic_checksum(firmware);
    for (const auto& entry : upload_ok_transport->writes()) {
      if (entry == std::vector{make_byte(0x1B), make_byte(0x06)}) {
        saw_start = true;
      }
      if (entry.size() == 4 && read_le32(std::span(entry)) == 0x10001U) {
        saw_size = true;
      }
      if (entry.size() == 65536 && std::equal(entry.begin(), entry.end(), firmware.begin() + 0x100)) {
        saw_body = true;
      }
      if (entry.size() == 1 && get_u8(entry.at(0)) == expected_checksum) {
        saw_checksum = true;
      }
      if (entry == std::vector{make_byte(0x1B), make_byte(0x16)}) {
        saw_end = true;
      }
      if (entry == std::vector{make_byte(0x80)}) {
        saw_boot = true;
      }
    }
    EXPECT_TRUE(saw_start);
    EXPECT_TRUE(saw_size);
    EXPECT_TRUE(saw_body);
    EXPECT_TRUE(saw_checksum);
    EXPECT_TRUE(saw_end);
    EXPECT_TRUE(saw_boot);
    ScanOptions upload_scan_options;
    upload_scan_options.bit_depth = BitDepth::sixteen;
    upload_scan_options.width = 8;
    upload_scan_options.height = 4;
    auto upload_scan = upload_device.scan(upload_scan_options);
    EXPECT_OK(upload_scan);
    if (upload_scan) {
      EXPECT_EQ(read_le16(std::span(upload_scan->row(0))), std::uint16_t{64});
    }
  }

  auto const reference_transport = std::make_shared<MockTransport>(MockScannerOptions{
    .product_id = 0x0131,
  });
  V30SeDevice rejected_reference(reference_transport);
  EXPECT_ERROR(rejected_reference.open(), SCANNER_STATUS_DEVICE_MISMATCH);

  DriverOptions reference_options;
  reference_options.allow_reference_hardware = true;
  V30SeDevice reference_device(reference_transport, reference_options);
  EXPECT_OK(reference_device.open());
  if (reference_device.is_open()) {
    EXPECT_EQ(reference_device.capabilities().product_id, std::uint16_t{0x0131});
    EXPECT_EQ(reference_device.capabilities().expected_firmware_sha256,
              std::string(scanner::core::kReferenceGtf720LinuxFirmwareSha256));
    ScanOptions reference_scan_options;
    reference_scan_options.width = 8;
    reference_scan_options.height = 4;
    EXPECT_OK(reference_device.scan(reference_scan_options));
  }

  const auto writes_before_close = transport->writes();
  EXPECT_OK(device.close());
  const auto writes_after_close = transport->writes();
  EXPECT_EQ(writes_after_close.size(), writes_before_close.size() + 2);
  if (writes_after_close.size() >= 2) {
    EXPECT_EQ(writes_after_close.at(writes_after_close.size() - 2),
              (std::vector{make_byte(0x1E), make_byte(0x93)}));
    EXPECT_EQ(writes_after_close.back(), std::vector{make_byte(0x00)});
  }
  EXPECT_OK(device.close());
  EXPECT_EQ(transport->writes().size(), writes_after_close.size());
  EXPECT_FALSE(device.is_open());
  EXPECT_OK(device.open());
  EXPECT_TRUE(device.is_open());
  EXPECT_OK(device.close());
}

// End-to-end mock wiring exercises initialization, calibration, and scan phases in order.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_v30se_info_mock_wiring() {
  const auto info = real_v30se_info_block();
  ScanOptions small_options;
  small_options.x_dpi = 100;
  small_options.y_dpi = 100;
  small_options.width = 16;
  small_options.height = 8;
  small_options.mode = ColorMode::grayscale;
  small_options.bit_depth = BitDepth::eight;

  MockScannerOptions real_options;
  real_options.firmware_loaded = true;
  real_options.info_block.assign(info.begin(), info.end());
  auto const real_transport = std::make_shared<MockTransport>(real_options);
  V30SeDevice real_device(real_transport, DriverOptions{});
  const auto real_opened = real_device.open();
  EXPECT_OK(real_opened);
  if (real_opened) {
    auto small_image = real_device.scan(small_options);
    EXPECT_OK(small_image);
    if (small_image) {
      EXPECT_EQ(small_image->width, std::uint32_t{16});
      EXPECT_EQ(small_image->height, std::uint32_t{8});
    }
    const auto real_writes = real_transport->writes();
    bool saw_real_info_field = false;
    std::size_t tone_tables = 0;
    for (const auto& write : real_writes) {
      if (write.size() == 42 && get_u8(write.at(29)) == 0x03 && get_u8(write.at(33)) == 0x80) {
        saw_real_info_field = true;
      }
      if (write.size() == 8192 &&
          scanner::core::sha256_hex(write) ==
            std::string("76c7790739e2661f8794891d3d4158ed6419cc27271a0ab5a852787c0eaa5b47")) {
        ++tone_tables;
      }
    }
    EXPECT_TRUE(saw_real_info_field);
    EXPECT_EQ(tone_tables, std::size_t{3});
  }

  MockScannerOptions startup_busy_options;
  startup_busy_options.firmware_loaded = true;
  startup_busy_options.status_byte = 0x18;
  startup_busy_options.startup_busy_status_polls = 2;
  startup_busy_options.busy_status_byte = 0x58;
  auto const startup_busy_transport = std::make_shared<MockTransport>(startup_busy_options);
  V30SeDevice startup_busy_device(startup_busy_transport, DriverOptions{});
  EXPECT_OK(startup_busy_device.open());
  if (startup_busy_device.is_open()) {
    EXPECT_EQ(startup_busy_device.status().status_byte, std::uint8_t{0x18});
    const auto startup_writes = startup_busy_transport->writes();
    const std::vector status_command{make_byte(0x1B), make_byte(0x03)};
    std::size_t leading_status_polls = 0;
    while (leading_status_polls < startup_writes.size() &&
           startup_writes.at(leading_status_polls) == status_command) {
      ++leading_status_polls;
    }
    EXPECT_EQ(leading_status_polls, std::size_t{3});
    if (leading_status_polls < startup_writes.size()) {
      EXPECT_EQ(startup_writes.at(leading_status_polls), (std::vector{make_byte(0x1E), make_byte(0x93)}));
    }
  }

  MockScannerOptions busy_options;
  busy_options.firmware_loaded = true;
  busy_options.busy_status_polls = 2;
  auto const busy_transport = std::make_shared<MockTransport>(busy_options);
  V30SeDevice busy_device(busy_transport, DriverOptions{});
  EXPECT_OK(busy_device.open());
  if (busy_device.is_open()) {
    EXPECT_OK(busy_device.scan(small_options));
    const auto busy_writes = busy_transport->writes();
    const std::vector status_command{make_byte(0x1B), make_byte(0x03)};
    bool saw_three_status_polls = false;
    for (std::size_t i = 0; i + 2 < busy_writes.size(); ++i) {
      if (busy_writes.at(i) == status_command && busy_writes.at(i + 1) == status_command &&
          busy_writes.at(i + 2) == status_command) {
        saw_three_status_polls = true;
        break;
      }
    }
    EXPECT_TRUE(saw_three_status_polls);
  }

  MockScannerOptions busy_1e04_options;
  busy_1e04_options.firmware_loaded = true;
  busy_1e04_options.busy_1e04_polls = 2;
  auto const busy_1e04_transport = std::make_shared<MockTransport>(busy_1e04_options);
  V30SeDevice busy_1e04_device(busy_1e04_transport, DriverOptions{});
  EXPECT_OK(busy_1e04_device.open());
  if (busy_1e04_device.is_open()) {
    EXPECT_OK(busy_1e04_device.scan(small_options));
    const auto writes = busy_1e04_transport->writes();
    const std::vector ready_command{make_byte(0x1E), make_byte(0x04)};
    bool saw_three_ready_polls = false;
    for (std::size_t i = 0; i + 2 < writes.size(); ++i) {
      if (writes.at(i) == ready_command && writes.at(i + 1) == ready_command &&
          writes.at(i + 2) == ready_command) {
        saw_three_ready_polls = true;
        break;
      }
    }
    EXPECT_TRUE(saw_three_ready_polls);
  }

  MockScannerOptions unexpected_1e04_options;
  unexpected_1e04_options.firmware_loaded = true;
  unexpected_1e04_options.unexpected_1e04_polls = 1;
  auto const unexpected_1e04_transport = std::make_shared<MockTransport>(unexpected_1e04_options);
  V30SeDevice unexpected_1e04_device(unexpected_1e04_transport, DriverOptions{});
  EXPECT_OK(unexpected_1e04_device.open());
  if (unexpected_1e04_device.is_open()) {
    EXPECT_ERROR(unexpected_1e04_device.scan(small_options), SCANNER_STATUS_PROTOCOL);
    const auto writes = unexpected_1e04_transport->writes();
    const std::vector recovery_command{make_byte(0x1E), make_byte(0x45)};
    const std::vector recovery_payload{make_byte(0x10)};
    bool saw_recovery = false;
    for (std::size_t i = 0; i + 1 < writes.size(); ++i) {
      if (writes.at(i) == recovery_command && writes.at(i + 1) == recovery_payload) {
        saw_recovery = true;
        break;
      }
    }
    EXPECT_TRUE(saw_recovery);
    EXPECT_OK(unexpected_1e04_device.scan(small_options));
  }
}

// Linear regression cases share generated images.
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
void test_image_pipeline() {
  auto image = scanner::core::make_image(1, 1, PixelFormat::rgb8);
  EXPECT_OK(image);
  if (!image) {
    return;
  }
  test_at(image->row(0), 0) = make_byte(60);
  test_at(image->row(0), 1) = make_byte(120);
  test_at(image->row(0), 2) = make_byte(200);
  constexpr std::array<std::uint16_t, 3> dark{20, 40, 80};
  constexpr std::array<std::uint16_t, 3> white{220, 200, 210};
  EXPECT_OK(scanner::core::apply_calibration(*image, dark, white));
  EXPECT_EQ(get_u8(test_at(image->row(0), 0)), std::uint8_t{51});
  EXPECT_EQ(get_u8(test_at(image->row(0), 1)), std::uint8_t{128});
  EXPECT_EQ(get_u8(test_at(image->row(0), 2)), std::uint8_t{235});
  EXPECT_ERROR(scanner::core::apply_calibration(*image, std::span<const std::uint16_t>(dark).first(2), white),
               SCANNER_STATUS_INVALID_ARGUMENT);
  constexpr std::array<std::uint16_t, 3> equal_channel{20, 200, 210};
  EXPECT_ERROR(scanner::core::apply_calibration(*image, dark, equal_channel),
               SCANNER_STATUS_INVALID_ARGUMENT);

  auto binary_image = scanner::core::make_image(1, 1, PixelFormat::binary1);
  EXPECT_OK(binary_image);
  if (binary_image) {
    EXPECT_ERROR(scanner::core::apply_calibration(*binary_image, dark, white), SCANNER_STATUS_NOT_SUPPORTED);
  }

  auto matrix_image = scanner::core::make_image(1, 1, PixelFormat::rgb8);
  EXPECT_OK(matrix_image);
  if (matrix_image) {
    test_at(matrix_image->row(0), 0) = make_byte(10);
    test_at(matrix_image->row(0), 1) = make_byte(20);
    test_at(matrix_image->row(0), 2) = make_byte(30);
    ColorMatrix swap_red_blue;
    swap_red_blue.coefficients = {0, 0, 1, 0, 1, 0, 1, 0, 0};
    EXPECT_OK(scanner::core::apply_color_matrix(*matrix_image, swap_red_blue));
    EXPECT_EQ(get_u8(test_at(matrix_image->row(0), 0)), std::uint8_t{30});
    EXPECT_EQ(get_u8(test_at(matrix_image->row(0), 1)), std::uint8_t{20});
    EXPECT_EQ(get_u8(test_at(matrix_image->row(0), 2)), std::uint8_t{10});
  }
  auto gray_for_matrix = scanner::core::make_image(1, 1, PixelFormat::gray8);
  EXPECT_OK(gray_for_matrix);
  if (gray_for_matrix) {
    EXPECT_ERROR(scanner::core::apply_color_matrix(*gray_for_matrix, ColorMatrix{}),
                 SCANNER_STATUS_NOT_SUPPORTED);
  }

  auto gamma_image = scanner::core::make_image(1, 1, PixelFormat::gray8);
  EXPECT_OK(gamma_image);
  if (gamma_image) {
    test_at(gamma_image->row(0), 0) = make_byte(64);
    EXPECT_OK(scanner::core::apply_gamma(*gamma_image, 2.0));
    EXPECT_EQ(get_u8(test_at(gamma_image->row(0), 0)), std::uint8_t{128});
    EXPECT_ERROR(scanner::core::apply_gamma(*gamma_image, 0.0), SCANNER_STATUS_INVALID_ARGUMENT);
  }
  auto gamma16_image = scanner::core::make_image(1, 1, PixelFormat::gray16);
  EXPECT_OK(gamma16_image);
  if (gamma16_image) {
    write_le16(std::span(gamma16_image->row(0)), 16384);
    EXPECT_OK(scanner::core::apply_gamma(*gamma16_image, 2.0));
    EXPECT_EQ(read_le16(std::span(gamma16_image->row(0))), std::uint16_t{32768});
  }

  auto sharpen_image = scanner::core::make_image(3, 1, PixelFormat::gray8);
  EXPECT_OK(sharpen_image);
  if (sharpen_image) {
    test_at(sharpen_image->row(0), 0) = make_byte(0);
    test_at(sharpen_image->row(0), 1) = make_byte(100);
    test_at(sharpen_image->row(0), 2) = make_byte(0);
    EXPECT_OK(scanner::core::apply_unsharp_mask(*sharpen_image, 1.0));
    EXPECT_EQ(get_u8(test_at(sharpen_image->row(0), 0)), std::uint8_t{0});
    EXPECT_EQ(get_u8(test_at(sharpen_image->row(0), 1)), std::uint8_t{160});
    EXPECT_ERROR(scanner::core::apply_unsharp_mask(*sharpen_image, -0.1), SCANNER_STATUS_INVALID_ARGUMENT);
    EXPECT_ERROR(scanner::core::apply_unsharp_mask(*sharpen_image, 1.0, 0.0),
                 SCANNER_STATUS_INVALID_ARGUMENT);
    EXPECT_ERROR(scanner::core::apply_unsharp_mask(*sharpen_image, 1.0, -1.0),
                 SCANNER_STATUS_INVALID_ARGUMENT);
    EXPECT_ERROR(scanner::core::apply_unsharp_mask(*sharpen_image, 1.0, 64.1),
                 SCANNER_STATUS_INVALID_ARGUMENT);
    EXPECT_ERROR(
      scanner::core::apply_unsharp_mask(*sharpen_image, 1.0, std::numeric_limits<double>::quiet_NaN()),
      SCANNER_STATUS_INVALID_ARGUMENT);
  }

  auto gaussian_image = scanner::core::make_image(5, 5, PixelFormat::gray8);
  EXPECT_OK(gaussian_image);
  if (gaussian_image) {
    test_at(gaussian_image->row(2), 2) = make_byte(100);
    EXPECT_OK(scanner::core::apply_unsharp_mask(*gaussian_image, 1.0, 1.0));
    EXPECT_EQ(get_u8(test_at(gaussian_image->row(2), 2)), std::uint8_t{184});
    EXPECT_EQ(get_u8(test_at(gaussian_image->row(0), 0)), std::uint8_t{0});
  }

  auto radius_one_image = scanner::core::make_image(5, 1, PixelFormat::gray8);
  EXPECT_OK(radius_one_image);
  if (radius_one_image) {
    test_at(radius_one_image->row(0), 0) = make_byte(0);
    test_at(radius_one_image->row(0), 1) = make_byte(0);
    test_at(radius_one_image->row(0), 2) = make_byte(100);
    test_at(radius_one_image->row(0), 3) = make_byte(100);
    test_at(radius_one_image->row(0), 4) = make_byte(0);
    EXPECT_OK(scanner::core::apply_unsharp_mask(*radius_one_image, 1.0, 1.0));
    EXPECT_EQ(get_u8(test_at(radius_one_image->row(0), 2)), std::uint8_t{136});
    EXPECT_EQ(get_u8(test_at(radius_one_image->row(0), 3)), std::uint8_t{136});
  }

  auto radius_two_image = scanner::core::make_image(5, 1, PixelFormat::gray8);
  EXPECT_OK(radius_two_image);
  if (radius_two_image) {
    test_at(radius_two_image->row(0), 0) = make_byte(0);
    test_at(radius_two_image->row(0), 1) = make_byte(0);
    test_at(radius_two_image->row(0), 2) = make_byte(100);
    test_at(radius_two_image->row(0), 3) = make_byte(100);
    test_at(radius_two_image->row(0), 4) = make_byte(0);
    EXPECT_OK(scanner::core::apply_unsharp_mask(*radius_two_image, 1.0, 2.0));
    EXPECT_EQ(get_u8(test_at(radius_two_image->row(0), 2)), std::uint8_t{162});
    EXPECT_EQ(get_u8(test_at(radius_two_image->row(0), 3)), std::uint8_t{162});
  }

  auto minimum_radius_image = scanner::core::make_image(5, 5, PixelFormat::gray8);
  EXPECT_OK(minimum_radius_image);
  if (minimum_radius_image) {
    for (std::uint32_t y = 0; y < minimum_radius_image->height; ++y) {
      const auto row = minimum_radius_image->row(y);
      for (std::uint32_t x = 0; x < minimum_radius_image->width; ++x) {
        test_at(row, x) = make_byte(static_cast<std::uint8_t>((y * 37U) + (x * 19U)));
      }
    }
    const auto expected_pixels = minimum_radius_image->pixels;
    EXPECT_OK(scanner::core::apply_unsharp_mask(*minimum_radius_image, 1.0, 0.1));
    EXPECT_TRUE(minimum_radius_image->pixels == expected_pixels);
  }

  cmsHPROFILE srgb_profile = cmsCreate_sRGBProfile();
  EXPECT_TRUE(srgb_profile != nullptr);
  if (srgb_profile != nullptr) {
    cmsUInt32Number icc_size = 0;
    EXPECT_TRUE(cmsSaveProfileToMem(srgb_profile, nullptr, &icc_size) != 0);
    std::vector<Byte> icc_bytes(icc_size);
    EXPECT_TRUE(cmsSaveProfileToMem(srgb_profile, icc_bytes.data(), &icc_size) != 0);
    cmsCloseProfile(srgb_profile);
    auto icc_image = scanner::core::make_image(2, 1, PixelFormat::rgb8);
    EXPECT_OK(icc_image);
    if (icc_image) {
      test_at(icc_image->row(0), 0) = make_byte(10);
      test_at(icc_image->row(0), 1) = make_byte(100);
      test_at(icc_image->row(0), 2) = make_byte(200);
      test_at(icc_image->row(0), 3) = make_byte(240);
      test_at(icc_image->row(0), 4) = make_byte(50);
      test_at(icc_image->row(0), 5) = make_byte(20);
      auto const icc_result = scanner::core::apply_icc_profile(*icc_image, icc_bytes);
      EXPECT_OK(icc_result);
      EXPECT_OK(icc_image->validate());
      constexpr std::array<std::uint8_t, 6> expected{10, 100, 200, 240, 50, 20};
      for (std::size_t i = 0; i < expected.size(); ++i) {
        const int difference = std::abs(static_cast<int>(get_u8(test_at(icc_image->row(0), i))) -
                                        static_cast<int>(expected.at(i)));
        EXPECT_TRUE(difference <= 2);
      }
    }
  }
  constexpr std::array<Byte, 8> invalid_icc{};
  auto invalid_icc_image = scanner::core::make_image(1, 1, PixelFormat::rgb8);
  EXPECT_OK(invalid_icc_image);
  if (invalid_icc_image) {
    EXPECT_ERROR(scanner::core::apply_icc_profile(*invalid_icc_image, invalid_icc), SCANNER_STATUS_IMAGE);
  }

  auto threshold_image = scanner::core::make_image(2, 1, PixelFormat::gray8);
  EXPECT_OK(threshold_image);
  if (threshold_image) {
    test_at(threshold_image->row(0), 0) = make_byte(0);
    test_at(threshold_image->row(0), 1) = make_byte(255);
    EXPECT_OK(scanner::core::convert_to_binary(*threshold_image, false));
    EXPECT_EQ(threshold_image->format, PixelFormat::binary1);
    EXPECT_EQ(get_u8(test_at(threshold_image->row(0), 0)), std::uint8_t{0x40});
  }

  auto ordered_image = scanner::core::make_image(2, 2, PixelFormat::gray8);
  EXPECT_OK(ordered_image);
  if (ordered_image) {
    for (std::uint32_t y = 0; y < ordered_image->height; ++y) {
      auto const row = ordered_image->row(y);
      test_at(row, 0) = make_byte(128);
      test_at(row, 1) = make_byte(128);
    }
    EXPECT_OK(scanner::core::convert_to_binary(*ordered_image, true));
    EXPECT_EQ(get_u8(test_at(ordered_image->row(0), 0)), std::uint8_t{0x80});
    EXPECT_EQ(get_u8(test_at(ordered_image->row(1), 0)), std::uint8_t{0x40});
  }

  auto pipeline_image = scanner::core::make_image(2, 2, PixelFormat::gray8);
  EXPECT_OK(pipeline_image);
  if (pipeline_image) {
    PipelineOptions pipeline_options;
    pipeline_options.gamma = 2.0;
    pipeline_options.unsharp_amount = 0.5;
    pipeline_options.output_color_mode = ColorMode::binary;
    pipeline_options.ordered_dither = true;
    auto pipeline_result = scanner::core::apply_image_pipeline(std::move(*pipeline_image), pipeline_options);
    EXPECT_OK(pipeline_result);
    if (pipeline_result) {
      EXPECT_EQ(pipeline_result->format, PixelFormat::binary1);
    }
  }
  auto sharp_pipeline_image = scanner::core::make_image(5, 1, PixelFormat::gray8);
  EXPECT_OK(sharp_pipeline_image);
  if (sharp_pipeline_image) {
    test_at(sharp_pipeline_image->row(0), 0) = make_byte(0);
    test_at(sharp_pipeline_image->row(0), 1) = make_byte(0);
    test_at(sharp_pipeline_image->row(0), 2) = make_byte(100);
    test_at(sharp_pipeline_image->row(0), 3) = make_byte(100);
    test_at(sharp_pipeline_image->row(0), 4) = make_byte(0);
    PipelineOptions close_radius;
    close_radius.unsharp_amount = 1.0;
    close_radius.unsharp_radius = 1.0;
    auto close_result = scanner::core::apply_image_pipeline(std::move(*sharp_pipeline_image), close_radius);
    EXPECT_OK(close_result);
    if (close_result) {
      EXPECT_EQ(get_u8(test_at(close_result->row(0), 2)), std::uint8_t{136});
    }
  }
  auto wide_pipeline_image = scanner::core::make_image(5, 1, PixelFormat::gray8);
  EXPECT_OK(wide_pipeline_image);
  if (wide_pipeline_image) {
    test_at(wide_pipeline_image->row(0), 0) = make_byte(0);
    test_at(wide_pipeline_image->row(0), 1) = make_byte(0);
    test_at(wide_pipeline_image->row(0), 2) = make_byte(100);
    test_at(wide_pipeline_image->row(0), 3) = make_byte(100);
    test_at(wide_pipeline_image->row(0), 4) = make_byte(0);
    PipelineOptions wide_radius;
    wide_radius.unsharp_amount = 1.0;
    wide_radius.unsharp_radius = 2.0;
    auto wide_result = scanner::core::apply_image_pipeline(std::move(*wide_pipeline_image), wide_radius);
    EXPECT_OK(wide_result);
    if (wide_result) {
      EXPECT_EQ(get_u8(test_at(wide_result->row(0), 2)), std::uint8_t{162});
    }
  }
  auto bad_pipeline_image = scanner::core::make_image(1, 1, PixelFormat::gray8);
  EXPECT_OK(bad_pipeline_image);
  if (bad_pipeline_image) {
    PipelineOptions bad_pipeline_options;
    bad_pipeline_options.dark_levels = std::vector<std::uint16_t>{0};
    auto const bad_pipeline_result =
      scanner::core::apply_image_pipeline(std::move(*bad_pipeline_image), bad_pipeline_options);
    EXPECT_ERROR(bad_pipeline_result, SCANNER_STATUS_INVALID_ARGUMENT);
  }
  auto bad_radius_pipeline_image = scanner::core::make_image(1, 1, PixelFormat::gray8);
  EXPECT_OK(bad_radius_pipeline_image);
  if (bad_radius_pipeline_image) {
    PipelineOptions bad_radius_options;
    bad_radius_options.unsharp_radius = 0.0;
    auto const bad_radius_result =
      scanner::core::apply_image_pipeline(std::move(*bad_radius_pipeline_image), bad_radius_options);
    EXPECT_ERROR(bad_radius_result, SCANNER_STATUS_INVALID_ARGUMENT);
  }

  auto stride_image = scanner::core::make_image(7, 1, PixelFormat::rgb8);
  EXPECT_OK(stride_image);
  if (stride_image) {
    EXPECT_EQ(stride_image->stride(), std::size_t{21});
    EXPECT_EQ(scanner::core::channels(PixelFormat::rgb8), std::uint8_t{3});
    EXPECT_EQ(scanner::core::bytes_per_pixel(PixelFormat::rgb8), std::uint8_t{3});
  }
  auto packed_image = scanner::core::make_image(9, 1, PixelFormat::binary1);
  EXPECT_OK(packed_image);
  if (packed_image) {
    EXPECT_EQ(packed_image->stride(), std::size_t{2});
  }
  EXPECT_EQ(scanner::core::channels(PixelFormat::binary1), std::uint8_t{1});
  EXPECT_EQ(scanner::core::bytes_per_pixel(PixelFormat::binary1), std::uint8_t{0});

  auto small_rgb = scanner::core::make_image(2, 3, PixelFormat::rgb8);
  EXPECT_OK(small_rgb);
  if (small_rgb) {
    std::ostringstream png_stream(std::ios::out | std::ios::binary);
    EXPECT_OK(scanner::core::encode_png(*small_rgb, png_stream));
    const std::string png = png_stream.str();
    EXPECT_TRUE(png.size() > 33);
    EXPECT_EQ(png.substr(0, 8), std::string("\x89PNG\r\n\x1a\n", 8));
    EXPECT_EQ(read_be32(png, 16), 2U);
    EXPECT_EQ(read_be32(png, 20), 3U);
    EXPECT_EQ(get_byte(png, 24), std::uint8_t{8});
    EXPECT_EQ(get_byte(png, 25), std::uint8_t{2});
  }

  auto rgb16 = scanner::core::make_image(1, 1, PixelFormat::rgb16);
  EXPECT_OK(rgb16);
  if (rgb16) {
    std::ostringstream png_stream(std::ios::out | std::ios::binary);
    EXPECT_OK(scanner::core::encode_png(*rgb16, png_stream));
    const std::string png = png_stream.str();
    EXPECT_EQ(get_byte(png, 24), std::uint8_t{16});
    EXPECT_EQ(get_byte(png, 25), std::uint8_t{2});
  }

  auto ppm_image = scanner::core::make_image(2, 1, PixelFormat::rgb8);
  EXPECT_OK(ppm_image);
  if (ppm_image) {
    test_at(ppm_image->row(0), 0) = make_byte(1);
    test_at(ppm_image->row(0), 1) = make_byte(2);
    test_at(ppm_image->row(0), 2) = make_byte(3);
    test_at(ppm_image->row(0), 3) = make_byte(4);
    test_at(ppm_image->row(0), 4) = make_byte(5);
    test_at(ppm_image->row(0), 5) = make_byte(6);
    std::ostringstream ppm_stream(std::ios::out | std::ios::binary);
    EXPECT_OK(scanner::core::encode_pnm(*ppm_image, ppm_stream, OutputFormat::ppm));
    const std::string ppm = ppm_stream.str();
    constexpr std::string_view header = "P6\n2 1\n255\n";
    EXPECT_EQ(std::string_view(ppm).substr(0, header.size()), header);
    EXPECT_EQ(ppm.size(), header.size() + 6);
    EXPECT_EQ(get_byte(ppm, header.size() + 0), std::uint8_t{1});
    EXPECT_EQ(get_byte(ppm, header.size() + 5), std::uint8_t{6});
  }

  auto pgm16 = scanner::core::make_image(1, 1, PixelFormat::gray16);
  EXPECT_OK(pgm16);
  if (pgm16) {
    write_le16(std::span(pgm16->row(0)), 0x1234U);
    std::ostringstream pgm_stream(std::ios::out | std::ios::binary);
    EXPECT_OK(scanner::core::encode_pnm(*pgm16, pgm_stream, OutputFormat::pgm));
    const std::string pgm = pgm_stream.str();
    constexpr std::string_view header = "P5\n1 1\n65535\n";
    EXPECT_EQ(std::string_view(pgm).substr(0, header.size()), header);
    EXPECT_EQ(get_byte(pgm, header.size() + 0), std::uint8_t{0x12});
    EXPECT_EQ(get_byte(pgm, header.size() + 1), std::uint8_t{0x34});
  }

  auto pbm_image = scanner::core::make_image(1, 1, PixelFormat::binary1);
  EXPECT_OK(pbm_image);
  if (pbm_image) {
    test_at(pbm_image->row(0), 0) = make_byte(0x80);
    std::ostringstream pgm_stream(std::ios::out | std::ios::binary);
    EXPECT_OK(scanner::core::encode_pnm(*pbm_image, pgm_stream, OutputFormat::pgm));
    const std::string pgm = pgm_stream.str();
    constexpr std::string_view header = "P5\n1 1\n255\n";
    EXPECT_EQ(std::string_view(pgm).substr(0, header.size()), header);
    EXPECT_EQ(get_byte(pgm, header.size()), std::uint8_t{0xFF});
  }

  EXPECT_EQ(scanner::core::output_format_from_path("image.PNG").value(), OutputFormat::png);
  EXPECT_EQ(scanner::core::output_format_from_path("image.ppm").value(), OutputFormat::ppm);
  EXPECT_EQ(scanner::core::output_format_from_path("image.PGM").value(), OutputFormat::pgm);
  auto const bad_format = scanner::core::output_format_from_path("image.jpg");
  EXPECT_FALSE(bad_format.has_value());

  TempFile const png_file("output.png");
  if (small_rgb) {
    EXPECT_OK(scanner::core::write_image(png_file.path, *small_rgb, OutputFormat::png));
    const auto png_bytes = read_bytes(png_file.path);
    EXPECT_TRUE(png_bytes.size() > 33);
    if (png_bytes.size() >= 8) {
      constexpr std::string_view signature("\x89PNG\r\n\x1a\n", 8);
      EXPECT_TRUE(std::equal(
        signature.begin(), signature.end(), png_bytes.begin(), [](const char lhs, const Byte rhs) -> bool {
          return static_cast<unsigned char>(lhs) == get_u8(rhs);
        }));
    }
  }
  TempFile const ppm_file("output.ppm");
  if (ppm_image) {
    EXPECT_OK(scanner::core::write_image(ppm_file.path, *ppm_image, OutputFormat::ppm));
    EXPECT_TRUE(read_bytes(ppm_file.path).size() > 10);
  }
  EXPECT_ERROR(scanner::core::write_image(ppm_file.path, *small_rgb, OutputFormat::pgm),
               SCANNER_STATUS_IMAGE);

  const auto oversized = scanner::core::make_image(
    std::numeric_limits<std::uint32_t>::max(), std::numeric_limits<std::uint32_t>::max(), PixelFormat::rgb16);
  EXPECT_ERROR(oversized, SCANNER_STATUS_IMAGE);

  auto empty_pixels = scanner::core::make_image(1, 1, PixelFormat::rgb8);
  EXPECT_OK(empty_pixels);
  if (empty_pixels) {
    empty_pixels->pixels.clear();
    EXPECT_ERROR(empty_pixels->validate(), SCANNER_STATUS_IMAGE);
    EXPECT_TRUE(empty_pixels->row(0).empty());
    EXPECT_TRUE(empty_pixels->row(5).empty());
    const Image& const_empty = *empty_pixels;
    EXPECT_TRUE(const_empty.row(0).empty());
    EXPECT_TRUE(const_empty.row(5).empty());
  }

  // Intentional out-of-range value covers explicit PixelFormat validation.
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
  constexpr auto invalid_format_value = static_cast<PixelFormat>(0xFF);
  EXPECT_ERROR(scanner::core::make_image(5, 7, invalid_format_value), SCANNER_STATUS_INVALID_ARGUMENT);
  Image invalid_format_image{};
  invalid_format_image.width = 5;
  invalid_format_image.height = 3;
  invalid_format_image.format = invalid_format_value;
  invalid_format_image.pixels.resize(15);
  const auto invalid_format_validation = invalid_format_image.validate();
  EXPECT_FALSE(invalid_format_validation.has_value());
  if (!invalid_format_validation) {
    EXPECT_EQ(invalid_format_validation.error().id, SCANNER_DIAGNOSTIC_INVALID_PIXEL_FORMAT);
  }
  EXPECT_TRUE(invalid_format_image.row(0).empty());
  const Image& const_invalid_format = invalid_format_image;
  EXPECT_TRUE(const_invalid_format.row(0).empty());

  auto partial_row = scanner::core::make_image(5, 3, PixelFormat::rgb8);
  EXPECT_OK(partial_row);
  if (partial_row) {
    partial_row->pixels.resize(16); // Full first row plus one readable byte of row 1.
    EXPECT_TRUE(partial_row->row(0).empty());
    EXPECT_TRUE(partial_row->row(1).empty());
    const Image& const_partial_row = *partial_row;
    EXPECT_TRUE(const_partial_row.row(0).empty());
    EXPECT_TRUE(const_partial_row.row(1).empty());
  }

  Image overflowing_row{};
  overflowing_row.width = std::numeric_limits<std::uint32_t>::max();
  overflowing_row.height = std::numeric_limits<std::uint32_t>::max();
  overflowing_row.format = PixelFormat::rgb16;
  EXPECT_ERROR(overflowing_row.validate(), SCANNER_STATUS_IMAGE);
  EXPECT_TRUE(overflowing_row.row(overflowing_row.height - 1U).empty());
  const Image& const_overflowing_row = overflowing_row;
  EXPECT_TRUE(const_overflowing_row.row(overflowing_row.height - 1U).empty());
  ScanOptions format_options;
  format_options.mode = ColorMode::grayscale;
  format_options.bit_depth = BitDepth::eight;
  EXPECT_EQ(scanner::core::pixel_format_for(format_options), PixelFormat::gray8);

  EXPECT_EQ(scanner::core::detail::rgb_channel_row_offset(100, scanner::core::detail::RgbChannel::green),
            std::uint32_t{2});
  EXPECT_EQ(scanner::core::detail::rgb_channel_row_offset(600, scanner::core::detail::RgbChannel::green),
            std::uint32_t{12});
  EXPECT_EQ(scanner::core::detail::rgb_channel_row_offset(600, scanner::core::detail::RgbChannel::blue),
            std::uint32_t{24});
  EXPECT_EQ(scanner::core::detail::rgb_channel_row_offset(4800, scanner::core::detail::RgbChannel::blue),
            std::uint32_t{248});
  ScanOptions calibration_probe;
  calibration_probe.x_dpi = 600;
  calibration_probe.y_dpi = 600;
  calibration_probe.width = 4961;
  calibration_probe.height = 1024;
  const auto [raw_units, width_span, cal1_bytes, cal2_segment_bytes, cal2_lines_per_segment, cal2_segments] =
    scanner::core::detail::calibration_layout(calibration_probe);
  EXPECT_EQ(raw_units, std::uint32_t{4976});
  EXPECT_EQ(width_span, std::uint32_t{4976});
  EXPECT_EQ(cal1_bytes, std::uint32_t{477704});
  EXPECT_EQ(cal2_segment_bytes, std::uint32_t{955400});
  EXPECT_EQ(cal2_lines_per_segment, std::uint32_t{32});
  EXPECT_EQ(cal2_segments, std::uint32_t{2});

  ScanOptions calibration_300_probe;
  calibration_300_probe.x_dpi = 300;
  calibration_300_probe.y_dpi = 300;
  calibration_300_probe.width = 2481;
  calibration_300_probe.height = 16;
  const auto [raw_units_300,
              width_span_300,
              cal1_bytes_300,
              cal2_segment_bytes_300,
              cal2_lines_per_segment_300,
              cal2_segments_300] = scanner::core::detail::calibration_layout(calibration_300_probe);
  EXPECT_EQ(raw_units_300, std::uint32_t{2688});
  EXPECT_EQ(width_span_300, std::uint32_t{3584});
  EXPECT_EQ(cal1_bytes_300, std::uint32_t{344072});
  EXPECT_EQ(cal2_segment_bytes_300, std::uint32_t{1376264});
  EXPECT_EQ(cal2_lines_per_segment_300, std::uint32_t{64});
  EXPECT_EQ(cal2_segments_300, std::uint32_t{1});

  ScanOptions wide_calibration_probe;
  wide_calibration_probe.x_dpi = 1200;
  wide_calibration_probe.y_dpi = 1200;
  wide_calibration_probe.width = 10000;
  wide_calibration_probe.height = 1;
  const auto wide_layout = scanner::core::detail::calibration_layout(wide_calibration_probe);
  EXPECT_EQ(wide_layout.cal2_lines_per_segment, std::uint32_t{21});
  EXPECT_EQ(wide_layout.cal2_segments, std::uint32_t{3});
  EXPECT_EQ(wide_layout.cal2_segment_bytes, std::uint32_t{1260008});

  // The official 3-segment branch reads 3 x 21 = 63 cal2 lines, not 64.
  ScanOptions synthetic_cal_options;
  synthetic_cal_options.x_dpi = 1200;
  synthetic_cal_options.y_dpi = 1200;
  synthetic_cal_options.width = 16;
  synthetic_cal_options.height = 1;
  scanner::core::detail::CalibrationLayout synthetic_layout;
  synthetic_layout.raw_units = 16;
  synthetic_layout.width_span = 16;
  synthetic_layout.cal1_bytes = (16U * 16U * 6U) + 8U;
  synthetic_layout.cal2_lines_per_segment = 21;
  synthetic_layout.cal2_segments = 3;
  synthetic_layout.cal2_segment_bytes = (21U * 16U * 6U) + 8U;
  const auto make_calibration_stream = [&](const std::uint32_t lines,
                                           const std::uint16_t value) -> std::vector<std::byte> {
    std::vector stream((static_cast<std::size_t>(lines) * synthetic_layout.width_span * 6U) + 8U, Byte{0});
    for (std::size_t sample = 0; sample < static_cast<std::size_t>(lines) * synthetic_layout.width_span * 3U;
         ++sample) {
      write_le16(std::span(stream).subspan((sample * 2U), 2), value);
    }
    return stream;
  };
  std::vector<std::vector<Byte>> synthetic_streams;
  synthetic_streams.push_back(make_calibration_stream(16, 60000));
  for (std::uint32_t segment = 0; segment < synthetic_layout.cal2_segments; ++segment) {
    synthetic_streams.push_back(make_calibration_stream(synthetic_layout.cal2_lines_per_segment, 1000));
  }
  const auto synthetic_shading =
    scanner::core::detail::build_shading_lut(synthetic_streams, synthetic_cal_options, synthetic_layout);
  EXPECT_TRUE(synthetic_shading.has_value());
  if (synthetic_shading) {
    EXPECT_EQ(synthetic_shading->dark.size(), std::size_t{48});
    EXPECT_EQ(synthetic_shading->gain.size(), std::size_t{48});
    if (!synthetic_shading->dark.empty() && !synthetic_shading->gain.empty()) {
      EXPECT_EQ(synthetic_shading->dark.at(0), 1000.0);
      EXPECT_TRUE(synthetic_shading->gain.at(0) > 1.11 && synthetic_shading->gain.at(0) < 1.12);
    }
  }

  // At 300 DPI the calibration profile has 4/3 as many columns as the raw image row. Output
  // columns must sample the profile at x * width_span / raw_units rather than x.
  scanner::core::detail::CalibrationLayout scaled_layout;
  scaled_layout.raw_units = 9;
  scaled_layout.width_span = 12;
  scaled_layout.cal1_bytes = (16U * 12U * 6U) + 8U;
  scaled_layout.cal2_lines_per_segment = 64;
  scaled_layout.cal2_segments = 1;
  scaled_layout.cal2_segment_bytes = (64U * 12U * 6U) + 8U;
  ScanOptions scaled_options;
  scaled_options.x_dpi = 300;
  scaled_options.y_dpi = 300;
  scaled_options.width = 9;
  scaled_options.height = 1;
  const auto make_gradient_stream = [&](const std::uint32_t lines,
                                        const bool white_reference) -> std::vector<std::byte> {
    const std::size_t samples = static_cast<std::size_t>(lines) * scaled_layout.width_span * 3U;
    std::vector stream((samples * 2U) + 8U, Byte{0});
    for (std::size_t sample = 0; sample < samples; ++sample) {
      const std::size_t column = sample / 3U % scaled_layout.width_span;
      const std::size_t channel = sample % 3U;
      const auto value =
        white_reference
          ? 30000U + static_cast<std::uint32_t>(channel * 100U) + (1000U * static_cast<std::uint32_t>(column))
          : 1000U + static_cast<std::uint32_t>(channel * 10U) + (5U * static_cast<std::uint32_t>(column));
      write_le16(std::span(stream).subspan((sample * 2U), 2), static_cast<std::uint16_t>(value));
    }
    return stream;
  };
  std::vector<std::vector<Byte>> scaled_streams;
  scaled_streams.push_back(make_gradient_stream(16, true));
  scaled_streams.push_back(make_gradient_stream(64, false));
  const auto scaled_shading =
    scanner::core::detail::build_shading_lut(scaled_streams, scaled_options, scaled_layout);
  EXPECT_TRUE(scaled_shading.has_value());
  if (scaled_shading) {
    EXPECT_EQ(scaled_shading->dark.size(), std::size_t{27});
    EXPECT_EQ(scaled_shading->gain.size(), std::size_t{27});
    if (scaled_shading->dark.size() == 27 && scaled_shading->gain.size() == 27) {
      for (std::uint32_t x = 0; x < 9; ++x) {
        const double position = static_cast<double>(x) * 12.0 / 9.0;
        for (std::uint32_t channel = 0; channel < 3; ++channel) {
          const double expected_dark = 1000.0 + (10.0 * static_cast<double>(channel)) + (5.0 * position);
          const double expected_white =
            30000.0 + (100.0 * static_cast<double>(channel)) + (1000.0 * position);
          const double expected_gain = 65535.0 / (expected_white - expected_dark);
          const std::size_t index = (static_cast<std::size_t>(x) * 3U) + channel;
          EXPECT_TRUE(std::abs(scaled_shading->dark.at(index) - expected_dark) < 1e-9);
          EXPECT_TRUE(std::abs(scaled_shading->gain.at(index) - expected_gain) < 1e-9);
        }
      }
    }
  }

  // Wide high-DPI plans upload a large 1E84 zero table; the driver must split the payload into
  // 0xFFF0-byte bulk writes so the device can ACK the upload.
  auto const chunk_transport = std::make_shared<MockTransport>(MockScannerOptions{.firmware_loaded = true});
  V30SeDevice chunk_device(chunk_transport);
  EXPECT_OK(chunk_device.open());
  ScanOptions wide_chunk_options;
  wide_chunk_options.x_dpi = 2400;
  wide_chunk_options.y_dpi = 2400;
  wide_chunk_options.width = 12288;
  wide_chunk_options.height = 1;
  wide_chunk_options.mode = ColorMode::rgb;
  wide_chunk_options.bit_depth = BitDepth::eight;
  auto const wide_chunk_scan = chunk_device.scan(wide_chunk_options);
  EXPECT_OK(wide_chunk_scan);
  bool saw_write_chunk = false;
  bool saw_write_tail = false;
  bool oversized_write = false;
  for (const auto& entry : chunk_transport->writes()) {
    if (entry.size() > 65520) {
      oversized_write = true;
    }
    if (entry.size() == 65520) {
      saw_write_chunk = true;
    }
    if (entry.size() == 8208) {
      saw_write_tail = true;
    }
  }
  EXPECT_FALSE(oversized_write);
  EXPECT_TRUE(saw_write_chunk);
  EXPECT_TRUE(saw_write_tail);

  auto tone_image = scanner::core::make_image(3, 1, PixelFormat::gray8);
  EXPECT_OK(tone_image);
  if (tone_image) {
    test_at(tone_image->row(0), 0) = make_byte(64);
    test_at(tone_image->row(0), 1) = make_byte(128);
    test_at(tone_image->row(0), 2) = make_byte(200);
    std::array<scanner::core::ChannelTone, 3> tones{};
    tones.at(0) = {
      .shadow_input = 0.25,
      .highlight_input = 0.75,
      .shadow_output = 0.2,
      .highlight_output = 0.8,
      .gamma = 1.0,
    };
    EXPECT_OK(scanner::core::apply_tone_levels(*tone_image, tones));
    EXPECT_EQ(get_u8(test_at(tone_image->row(0), 0)), std::uint8_t{51});
    EXPECT_EQ(get_u8(test_at(tone_image->row(0), 1)), std::uint8_t{128});
    EXPECT_EQ(get_u8(test_at(tone_image->row(0), 2)), std::uint8_t{204});
    tones.at(0).highlight_input = 0.25;
    EXPECT_ERROR(scanner::core::apply_tone_levels(*tone_image, tones), SCANNER_STATUS_INVALID_ARGUMENT);
  }
  auto color_image = scanner::core::make_image(1, 1, PixelFormat::rgb8);
  EXPECT_OK(color_image);
  if (color_image) {
    test_at(color_image->row(0), 0) = make_byte(200);
    test_at(color_image->row(0), 1) = make_byte(100);
    test_at(color_image->row(0), 2) = make_byte(50);
    scanner::core::ColorAdjustments adjustments;
    adjustments.saturation = -1.0;
    EXPECT_OK(scanner::core::apply_color_adjustments(*color_image, adjustments));
    EXPECT_EQ(get_u8(test_at(color_image->row(0), 0)), get_u8(test_at(color_image->row(0), 1)));
    EXPECT_EQ(get_u8(test_at(color_image->row(0), 1)), get_u8(test_at(color_image->row(0), 2)));
    adjustments.saturation = 2.0;
    EXPECT_ERROR(scanner::core::apply_color_adjustments(*color_image, adjustments),
                 SCANNER_STATUS_INVALID_ARGUMENT);
  }
  auto descreen_image = scanner::core::make_image(3, 3, PixelFormat::gray8);
  EXPECT_OK(descreen_image);
  if (descreen_image) {
    for (std::uint32_t y = 0; y < 3; ++y) {
      for (std::uint32_t x = 0; x < 3; ++x) {
        test_at(descreen_image->row(y), x) = make_byte(100);
      }
    }
    test_at(descreen_image->row(1), 1) = make_byte(250);
    auto dust_image = *descreen_image;
    EXPECT_OK(scanner::core::apply_descreen(*descreen_image, 1.0));
    EXPECT_EQ(get_u8(test_at(descreen_image->row(1), 1)), std::uint8_t{100});
    EXPECT_OK(scanner::core::apply_dust_removal(dust_image, 1.0));
    EXPECT_EQ(get_u8(test_at(dust_image.row(1), 1)), std::uint8_t{100});
    EXPECT_ERROR(scanner::core::apply_descreen(*descreen_image, 1.5), SCANNER_STATUS_INVALID_ARGUMENT);
  }
  auto grain_image = scanner::core::make_image(3, 3, PixelFormat::gray8);
  EXPECT_OK(grain_image);
  if (grain_image) {
    for (std::uint32_t y = 0; y < 3; ++y) {
      for (std::uint32_t x = 0; x < 3; ++x) {
        test_at(grain_image->row(y), x) = make_byte(100);
      }
    }
    test_at(grain_image->row(1), 1) = make_byte(140);
    EXPECT_OK(scanner::core::apply_grain_reduction(*grain_image, 1.0));
    const auto filtered_center = get_u8(test_at(grain_image->row(1), 1));
    EXPECT_TRUE(filtered_center > 100 && filtered_center < 140);
  }
  auto backlight_image = scanner::core::make_image(4, 4, PixelFormat::gray8);
  EXPECT_OK(backlight_image);
  if (backlight_image) {
    for (std::uint32_t y = 0; y < 4; ++y) {
      for (std::uint32_t x = 0; x < 4; ++x) {
        test_at(backlight_image->row(y), x) = make_byte(40);
      }
    }
    EXPECT_OK(scanner::core::apply_backlight_correction(*backlight_image, 1.0));
    EXPECT_TRUE(get_u8(test_at(backlight_image->row(0), 0)) > 40);
  }
  auto exposure_image = scanner::core::make_image(4, 1, PixelFormat::gray8);
  EXPECT_OK(exposure_image);
  if (exposure_image) {
    test_at(exposure_image->row(0), 0) = make_byte(80);
    test_at(exposure_image->row(0), 1) = make_byte(100);
    test_at(exposure_image->row(0), 2) = make_byte(140);
    test_at(exposure_image->row(0), 3) = make_byte(160);
    EXPECT_OK(scanner::core::apply_auto_exposure(*exposure_image, 1.0));
    EXPECT_EQ(get_u8(test_at(exposure_image->row(0), 0)), std::uint8_t{0});
    EXPECT_EQ(get_u8(test_at(exposure_image->row(0), 3)), std::uint8_t{255});
  }
  auto restoration_image = scanner::core::make_image(2, 1, PixelFormat::rgb8);
  EXPECT_OK(restoration_image);
  if (restoration_image) {
    test_at(restoration_image->row(0), 0) = make_byte(200);
    test_at(restoration_image->row(0), 1) = make_byte(160);
    test_at(restoration_image->row(0), 2) = make_byte(120);
    test_at(restoration_image->row(0), 3) = make_byte(200);
    test_at(restoration_image->row(0), 4) = make_byte(160);
    test_at(restoration_image->row(0), 5) = make_byte(120);
    EXPECT_OK(scanner::core::apply_color_restoration(*restoration_image, 1.0));
    EXPECT_EQ(get_u8(test_at(restoration_image->row(0), 0)), std::uint8_t{160});
    EXPECT_EQ(get_u8(test_at(restoration_image->row(0), 2)), std::uint8_t{160});
    EXPECT_OK(scanner::core::apply_auto_document_enhancement(*restoration_image, 1.0));
  }

  auto shading_image = scanner::core::make_image(2, 1, PixelFormat::rgb16);
  EXPECT_OK(shading_image);
  if (shading_image) {
    write_le16(std::span(shading_image->row(0)).subspan(0, 2), 10000);
    write_le16(std::span(shading_image->row(0)).subspan(2, 2), 20000);
    write_le16(std::span(shading_image->row(0)).subspan(4, 2), 30000);
    write_le16(std::span(shading_image->row(0)).subspan(6, 2), 40000);
    write_le16(std::span(shading_image->row(0)).subspan(8, 2), 50000);
    write_le16(std::span(shading_image->row(0)).subspan(10, 2), 60000);
    scanner::core::ShadingMap map;
    map.width = 2;
    map.channels = 3;
    map.dark = {1000, 2000, 3000, 4000, 5000, 6000};
    map.gain = {1.2, 1.1, 1.0, 0.9, 0.8, 0.7};
    EXPECT_OK(scanner::core::apply_shading_map(*shading_image, map, 1.0));
    EXPECT_EQ(read_le16(std::span(shading_image->row(0)).subspan(0, 2)), std::uint16_t{10800});
    EXPECT_EQ(read_le16(std::span(shading_image->row(0)).subspan(2, 2)), std::uint16_t{19800});
    EXPECT_EQ(read_le16(std::span(shading_image->row(0)).subspan(4, 2)), std::uint16_t{27000});
    EXPECT_EQ(read_le16(std::span(shading_image->row(0)).subspan(6, 2)), std::uint16_t{32400});
    EXPECT_EQ(read_le16(std::span(shading_image->row(0)).subspan(8, 2)), std::uint16_t{36000});
    EXPECT_EQ(read_le16(std::span(shading_image->row(0)).subspan(10, 2)), std::uint16_t{37800});
    map.gain.pop_back();
    EXPECT_ERROR(scanner::core::apply_shading_map(*shading_image, map), SCANNER_STATUS_INVALID_ARGUMENT);
  }

  auto background_image = scanner::core::make_image(320, 240, PixelFormat::rgb8);
  EXPECT_OK(background_image);
  if (background_image) {
    const auto set_pixel = [&](Image& input, const PixelPoint position, const RgbPixel color) -> void {
      auto const row = input.row(position.y);
      test_at(row, static_cast<std::size_t>(position.x) * 3U) = make_byte(color.red);
      test_at(row, (static_cast<std::size_t>(position.x) * 3U) + 1U) = make_byte(color.green);
      test_at(row, (static_cast<std::size_t>(position.x) * 3U) + 2U) = make_byte(color.blue);
    };
    for (std::uint32_t y = 0; y < background_image->height; ++y) {
      for (std::uint32_t x = 0; x < background_image->width; ++x) {
        const float t = static_cast<float>(x) / static_cast<float>(background_image->width - 1U);
        const float illumination = 0.72F + (0.22F * t);
        const auto red = static_cast<std::uint8_t>(std::lround(illumination * 255.0F));
        const auto green = static_cast<std::uint8_t>(std::lround(illumination * 0.94F * 255.0F));
        const auto blue = static_cast<std::uint8_t>(std::lround(illumination * 0.79F * 255.0F));
        set_pixel(
          *background_image, PixelPoint{.x = x, .y = y}, RgbPixel{.red = red, .green = green, .blue = blue});
      }
    }
    for (std::uint32_t y = 120; y < 152; ++y) {
      for (std::uint32_t x = 32; x < 64; ++x) {
        set_pixel(
          *background_image, PixelPoint{.x = x, .y = y}, RgbPixel{.red = 25, .green = 23, .blue = 22});
      }
    }
    for (std::uint32_t y = 120; y < 152; ++y) {
      for (std::uint32_t x = 120; x < 152; ++x) {
        set_pixel(
          *background_image, PixelPoint{.x = x, .y = y}, RgbPixel{.red = 180, .green = 45, .blue = 40});
      }
    }
    for (std::uint32_t y = 140; y < 220; ++y) {
      for (std::uint32_t x = 200; x < 300; ++x) {
        set_pixel(
          *background_image, PixelPoint{.x = x, .y = y}, RgbPixel{.red = 25, .green = 25, .blue = 25});
      }
    }

    const auto patch_luma = [](const Image& input, const PixelBox box) -> double {
      double sum = 0.0;
      std::size_t count = 0;
      for (std::uint32_t y = box.y0; y < box.y1; ++y) {
        const auto row = input.row(y);
        for (std::uint32_t x = box.x0; x < box.x1; ++x) {
          const auto base = static_cast<std::size_t>(x) * 3U;
          sum += (0.2126 * static_cast<double>(get_u8(test_at(row, base)))) +
                 (0.7152 * static_cast<double>(get_u8(test_at(row, base + 1U)))) +
                 (0.0722 * static_cast<double>(get_u8(test_at(row, base + 2U))));
          ++count;
        }
      }
      return count == 0 ? 0.0 : sum / static_cast<double>(count);
    };
    const auto pixel_channel =
      [](const Image& input, const PixelPoint position, const std::uint32_t channel) -> std::uint8_t {
      return get_u8(test_at(input.row(position.y), (static_cast<std::size_t>(position.x) * 3U) + channel));
    };
    const double left_before = patch_luma(*background_image, PixelBox{.x0 = 8, .y0 = 8, .x1 = 56, .y1 = 60});
    const double right_before =
      patch_luma(*background_image, PixelBox{.x0 = 264, .y0 = 8, .x1 = 312, .y1 = 60});
    const Image before_background = *background_image;
    constexpr scanner::core::BackgroundNormalizationOptions background_defaults{};
    EXPECT_FALSE(background_defaults.enabled);
    EXPECT_EQ(background_defaults.strength, 1.0);
    EXPECT_EQ(background_defaults.scale, 1.0);
    EXPECT_EQ(background_defaults.smoothing, 0.55);
    EXPECT_EQ(background_defaults.ink_protection, 0.5);
    EXPECT_EQ(background_defaults.color_tolerance, 0.5);

    const auto expect_background_diagnostic =
      [&](const scanner::core::BackgroundNormalizationOptions& options,
          const scanner_diagnostic_id expected) -> void {
      const auto result = scanner::core::apply_background_normalization(*background_image, options);
      EXPECT_FALSE(result.has_value());
      if (!result) {
        EXPECT_EQ(result.error().status, SCANNER_STATUS_INVALID_ARGUMENT);
        EXPECT_EQ(result.error().id, expected);
      }
    };
    auto invalid_background = background_defaults;
    invalid_background.enabled = true;
    invalid_background.scale = 2.1;
    expect_background_diagnostic(invalid_background,
                                 SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_SCALE_INVALID);
    invalid_background = background_defaults;
    invalid_background.enabled = true;
    invalid_background.smoothing = -0.1;
    expect_background_diagnostic(invalid_background,
                                 SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_SMOOTHING_INVALID);
    invalid_background = background_defaults;
    invalid_background.enabled = true;
    invalid_background.ink_protection = 1.1;
    expect_background_diagnostic(invalid_background,
                                 SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_INK_PROTECTION_INVALID);
    invalid_background = background_defaults;
    invalid_background.enabled = true;
    invalid_background.color_tolerance = -0.1;
    expect_background_diagnostic(invalid_background,
                                 SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_COLOR_TOLERANCE_INVALID);
    invalid_background = background_defaults;
    invalid_background.enabled = true;
    invalid_background.strength = 1.5;
    expect_background_diagnostic(invalid_background,
                                 SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_STRENGTH_INVALID);

    EXPECT_ERROR(scanner::core::apply_background_normalization(*background_image, 1.5),
                 SCANNER_STATUS_INVALID_ARGUMENT);
    EXPECT_OK(scanner::core::apply_background_normalization(*background_image, 1.0));
    const double left_after = patch_luma(*background_image, PixelBox{.x0 = 8, .y0 = 8, .x1 = 56, .y1 = 60});
    const double right_after =
      patch_luma(*background_image, PixelBox{.x0 = 264, .y0 = 8, .x1 = 312, .y1 = 60});
    EXPECT_TRUE(left_after > left_before + 20.0);
    EXPECT_TRUE(right_after > right_before);
    EXPECT_TRUE(std::abs(left_after - right_after) < std::abs(left_before - right_before) * 0.5);
    EXPECT_TRUE(
      std::abs(static_cast<int>(pixel_channel(*background_image, PixelPoint{.x = 20, .y = 20}, 0)) -
               static_cast<int>(pixel_channel(*background_image, PixelPoint{.x = 20, .y = 20}, 2))) <= 4);
    EXPECT_TRUE(pixel_channel(*background_image, PixelPoint{.x = 47, .y = 135}, 0) < 80);
    EXPECT_TRUE(pixel_channel(*background_image, PixelPoint{.x = 135, .y = 135}, 0) >
                pixel_channel(*background_image, PixelPoint{.x = 135, .y = 135}, 1) + 40);
    EXPECT_TRUE(pixel_channel(*background_image, PixelPoint{.x = 250, .y = 180}, 0) < 70);

    auto background_zero = before_background;
    EXPECT_OK(scanner::core::apply_background_normalization(background_zero, 0.0));
    EXPECT_TRUE(before_background.pixels == background_zero.pixels);

    auto background_binary = scanner::core::make_image(9, 5, PixelFormat::binary1);
    EXPECT_OK(background_binary);
    if (background_binary) {
      test_at(background_binary->row(0), 0) = make_byte(0xA0);
      const Image binary_before = *background_binary;
      EXPECT_OK(scanner::core::apply_background_normalization(*background_binary, 1.0));
      EXPECT_TRUE(binary_before.pixels == background_binary->pixels);
    }

    auto matte_image = scanner::core::make_image(128, 64, PixelFormat::rgb8);
    EXPECT_OK(matte_image);
    if (matte_image) {
      for (std::uint32_t y = 0; y < matte_image->height; ++y) {
        for (std::uint32_t x = 0; x < matte_image->width; ++x) {
          set_pixel(
            *matte_image, PixelPoint{.x = x, .y = y}, RgbPixel{.red = 220, .green = 214, .blue = 190});
        }
      }
      set_pixel(*matte_image, PixelPoint{.x = 10, .y = 10}, RgbPixel{.red = 185, .green = 180, .blue = 160});
      for (std::uint32_t y = 20; y < 25; ++y) {
        for (std::uint32_t x = 50; x < 55; ++x) {
          set_pixel(*matte_image, PixelPoint{.x = x, .y = y}, RgbPixel{.red = 20, .green = 20, .blue = 20});
        }
      }
      set_pixel(*matte_image, PixelPoint{.x = 55, .y = 22}, RgbPixel{.red = 185, .green = 180, .blue = 160});
      for (std::uint32_t y = 20; y < 25; ++y) {
        for (std::uint32_t x = 80; x < 85; ++x) {
          set_pixel(*matte_image, PixelPoint{.x = x, .y = y}, RgbPixel{.red = 180, .green = 45, .blue = 40});
        }
      }
      for (std::uint32_t y = 20; y < 25; ++y) {
        for (std::uint32_t x = 100; x < 105; ++x) {
          set_pixel(*matte_image, PixelPoint{.x = x, .y = y}, RgbPixel{.red = 220, .green = 200, .blue = 80});
        }
      }

      EXPECT_OK(scanner::core::apply_background_normalization(*matte_image, 1.0));
      const auto minimum_at = [&](const std::uint32_t x, const std::uint32_t y) -> unsigned char {
        return std::min({
          pixel_channel(*matte_image, PixelPoint{.x = x, .y = y}, 0),
          pixel_channel(*matte_image, PixelPoint{.x = x, .y = y}, 1),
          pixel_channel(*matte_image, PixelPoint{.x = x, .y = y}, 2),
        });
      };
      EXPECT_TRUE(minimum_at(30, 30) >= 250);
      EXPECT_TRUE(minimum_at(10, 10) >= 250);
      const auto supported_red = pixel_channel(*matte_image, PixelPoint{.x = 55, .y = 22}, 0);
      const auto supported_green = pixel_channel(*matte_image, PixelPoint{.x = 55, .y = 22}, 1);
      const auto supported_blue = pixel_channel(*matte_image, PixelPoint{.x = 55, .y = 22}, 2);
      EXPECT_TRUE(supported_red >= 205 && supported_red <= 215);
      EXPECT_TRUE(supported_green >= 205 && supported_green <= 215);
      EXPECT_TRUE(supported_blue >= 205 && supported_blue <= 215);
      EXPECT_TRUE(pixel_channel(*matte_image, PixelPoint{.x = 52, .y = 22}, 0) < 40);
      const auto red_red = pixel_channel(*matte_image, PixelPoint{.x = 82, .y = 22}, 0);
      const auto red_green = pixel_channel(*matte_image, PixelPoint{.x = 82, .y = 22}, 1);
      EXPECT_TRUE(red_red > red_green + 80);
      EXPECT_TRUE(red_green < 80);
      EXPECT_TRUE(pixel_channel(*matte_image, PixelPoint{.x = 102, .y = 22}, 0) > 200);
      EXPECT_TRUE(pixel_channel(*matte_image, PixelPoint{.x = 102, .y = 22}, 2) < 140);
    }

    auto gray_matte = scanner::core::make_image(64, 32, PixelFormat::gray8);
    EXPECT_OK(gray_matte);
    if (gray_matte) {
      std::ranges::fill(gray_matte->pixels, make_byte(200));
      for (std::uint32_t y = 12; y < 16; ++y) {
        for (std::uint32_t x = 24; x < 32; ++x) {
          test_at(gray_matte->row(y), x) = make_byte(30);
        }
      }
      EXPECT_OK(scanner::core::apply_background_normalization(*gray_matte, 1.0));
      EXPECT_TRUE(get_u8(test_at(gray_matte->row(4), 4)) >= 250);
      EXPECT_TRUE(get_u8(test_at(gray_matte->row(14), 28)) < 50);
    }
  }

  auto crop_image = scanner::core::make_image(4, 4, PixelFormat::gray8);
  EXPECT_OK(crop_image);
  if (crop_image) {
    for (std::uint32_t y = 0; y < 4; ++y) {
      for (std::uint32_t x = 0; x < 4; ++x) {
        test_at(crop_image->row(y), x) = make_byte(static_cast<std::uint8_t>((y * 4) + x));
      }
    }
    EXPECT_OK(scanner::core::apply_crop(
      *crop_image, scanner::core::NormalizedCrop{.left = 0.25, .top = 0.25, .width = 0.5, .height = 0.5}));
    EXPECT_EQ(crop_image->width, 2U);
    EXPECT_EQ(crop_image->height, 2U);
    EXPECT_EQ(get_u8(test_at(crop_image->row(0), 0)), std::uint8_t{5});
    EXPECT_EQ(get_u8(test_at(crop_image->row(0), 1)), std::uint8_t{6});
    EXPECT_EQ(get_u8(test_at(crop_image->row(1), 0)), std::uint8_t{9});
    EXPECT_EQ(get_u8(test_at(crop_image->row(1), 1)), std::uint8_t{10});
  }

  auto fit_image = scanner::core::make_image(2, 1, PixelFormat::rgb8);
  EXPECT_OK(fit_image);
  if (fit_image) {
    test_at(fit_image->row(0), 0) = make_byte(255);
    test_at(fit_image->row(0), 2) = make_byte(255);
    test_at(fit_image->row(0), 3) = make_byte(255);
    test_at(fit_image->row(0), 5) = make_byte(255);
    EXPECT_OK(scanner::core::apply_resize(*fit_image, 4, 4, scanner::core::ScaleMode::fit));
    EXPECT_EQ(fit_image->width, 4U);
    EXPECT_EQ(fit_image->height, 4U);
    EXPECT_EQ(get_u8(test_at(fit_image->row(0), 0)), std::uint8_t{255});
    EXPECT_EQ(get_u8(test_at(fit_image->row(0), 1)), std::uint8_t{255});
    EXPECT_EQ(get_u8(test_at(fit_image->row(1), 0)), std::uint8_t{255});
    EXPECT_EQ(get_u8(test_at(fit_image->row(1), 1)), std::uint8_t{0});
    EXPECT_EQ(get_u8(test_at(fit_image->row(1), 3)), std::uint8_t{255});
    EXPECT_EQ(get_u8(test_at(fit_image->row(1), 4)), std::uint8_t{0});
    EXPECT_EQ(get_u8(test_at(fit_image->row(1), 5)), std::uint8_t{255});
    EXPECT_EQ(get_u8(test_at(fit_image->row(3), 0)), std::uint8_t{255});
    auto stretched = scanner::core::make_image(2, 1, PixelFormat::rgb8);
    EXPECT_OK(stretched);
    if (stretched) {
      test_at(stretched->row(0), 0) = make_byte(10);
      test_at(stretched->row(0), 3) = make_byte(20);
      EXPECT_OK(scanner::core::apply_resize(*stretched, 3, 2, scanner::core::ScaleMode::stretch));
      EXPECT_EQ(stretched->width, 3U);
      EXPECT_EQ(stretched->height, 2U);
    }
  }

  scanner::core::GeometryOptions geometry;
  geometry.crop = scanner::core::NormalizedCrop{.left = 0.25, .top = 0.25, .width = 0.5, .height = 0.5};
  geometry.output_width = 2;
  geometry.output_height = 4;
  geometry.scale_mode = scanner::core::ScaleMode::fit;
  const auto output_size = scanner::core::pipeline_output_size(4, 4, geometry);
  EXPECT_TRUE(output_size.has_value());
  if (output_size) {
    EXPECT_EQ(output_size->width, 2U);
    EXPECT_EQ(output_size->height, 4U);
  }
  geometry.output_width = 0;
  EXPECT_ERROR(scanner::core::pipeline_output_size(4, 4, geometry), SCANNER_STATUS_INVALID_ARGUMENT);

  auto grayscale = scanner::core::make_image(2, 1, PixelFormat::rgb8);
  EXPECT_OK(grayscale);
  if (grayscale) {
    test_at(grayscale->row(0), 0) = make_byte(100);
    test_at(grayscale->row(0), 1) = make_byte(200);
    test_at(grayscale->row(0), 2) = make_byte(50);
    test_at(grayscale->row(0), 3) = make_byte(20);
    test_at(grayscale->row(0), 4) = make_byte(80);
    test_at(grayscale->row(0), 5) = make_byte(180);
    EXPECT_OK(scanner::core::convert_to_grayscale(*grayscale));
    EXPECT_EQ(grayscale->format, PixelFormat::gray8);
    EXPECT_EQ(get_u8(test_at(grayscale->row(0), 0)), std::uint8_t{151});
    EXPECT_EQ(get_u8(test_at(grayscale->row(0), 1)), std::uint8_t{87});
  }

  auto geometry_pipeline = scanner::core::make_image(1, 1, PixelFormat::rgb8);
  EXPECT_OK(geometry_pipeline);
  if (geometry_pipeline) {
    test_at(geometry_pipeline->row(0), 0) = make_byte(0);
    test_at(geometry_pipeline->row(0), 1) = make_byte(120);
    test_at(geometry_pipeline->row(0), 2) = make_byte(255);
    PipelineOptions options;
    options.geometry.output_width = 2;
    options.geometry.output_height = 4;
    options.geometry.scale_mode = scanner::core::ScaleMode::fit;
    options.output_color_mode = ColorMode::grayscale;
    auto processed = scanner::core::apply_image_pipeline(std::move(*geometry_pipeline), options);
    EXPECT_OK(processed);
    if (processed) {
      EXPECT_EQ(processed->width, 2U);
      EXPECT_EQ(processed->height, 4U);
      EXPECT_EQ(processed->format, PixelFormat::gray8);
      EXPECT_EQ(get_u8(test_at(processed->row(0), 0)), std::uint8_t{255});
    }
  }
}

struct ImageParity {
  bool same_shape{false};
  std::size_t max_difference{0};
  std::size_t mismatched_samples{0};
  std::size_t sample_count{0};
};

auto compare_images(const Image& expected, const Image& actual) -> ImageParity {
  ImageParity parity;
  if (expected.width != actual.width || expected.height != actual.height ||
      expected.format != actual.format || expected.pixels.size() != actual.pixels.size()) {
    return parity;
  }
  parity.same_shape = true;
  const bool sixteen = expected.format == PixelFormat::gray16 || expected.format == PixelFormat::rgb16;
  for (std::uint32_t y = 0; y < expected.height; ++y) {
    const auto lhs = expected.row(y);
    const auto rhs = actual.row(y);
    if (sixteen) {
      for (std::size_t offset = 0; offset < lhs.size(); offset += 2) {
        const int left = read_le16(std::span(lhs).subspan(offset, 2));
        const int right = read_le16(std::span(rhs).subspan(offset, 2));
        const int difference = std::abs(left - right);
        parity.max_difference = std::max(parity.max_difference, static_cast<std::size_t>(difference));
        parity.mismatched_samples += difference == 0 ? 0U : 1U;
        ++parity.sample_count;
      }
    } else {
      for (std::size_t offset = 0; offset < lhs.size(); ++offset) {
        const int difference = std::abs(static_cast<int>(get_u8(test_at(lhs, offset))) -
                                        static_cast<int>(get_u8(test_at(rhs, offset))));
        parity.max_difference = std::max(parity.max_difference, static_cast<std::size_t>(difference));
        parity.mismatched_samples += difference == 0 ? 0U : 1U;
        ++parity.sample_count;
      }
    }
  }
  return parity;
}

void expect_image_parity(const Image& expected,
                         const Image& actual,
                         const std::size_t tolerance,
                         const std::string_view label,
                         const std::source_location location = std::source_location::current()) {
  ++test_counters().checks;
  const auto [same_shape, max_difference, mismatched_samples, sample_count] =
    compare_images(expected, actual);
  if (same_shape && max_difference <= tolerance) {
    return;
  }
  std::string detail(label);
  if (!same_shape) {
    detail += ": output shape or pixel format differs";
  } else {
    detail += ": max difference ";
    detail += std::to_string(max_difference);
    detail += ", mismatches ";
    detail += std::to_string(mismatched_samples);
    detail += '/';
    detail += std::to_string(sample_count);
  }
  report_failure(location, "GPU image parity", detail);
}

auto make_gpu_test_image(const std::uint32_t width, const std::uint32_t height, const PixelFormat format)
  -> Image {
  auto created = scanner::core::make_image(width, height, format);
  EXPECT_OK(created);
  if (!created) {
    return {};
  }
  Image image = std::move(*created);
  const std::uint32_t channel_count = scanner::core::channels(format);
  const bool sixteen = format == PixelFormat::gray16 || format == PixelFormat::rgb16;
  const std::uint32_t maximum = sixteen ? 65535U : 255U;
  for (std::uint32_t y = 0; y < height; ++y) {
    auto const row = image.row(y);
    for (std::uint32_t x = 0; x < width; ++x) {
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        const std::uint32_t value =
          ((x * 37U) + (y * 53U) + (c * 71U) + ((x + 3U) * (y + 5U) * 11U)) % (maximum + 1U);
        const std::size_t index = (static_cast<std::size_t>(x) * channel_count) + c;
        if (sixteen) {
          write_le16(std::span(row).subspan((index * 2), 2), static_cast<std::uint16_t>(value));
        } else {
          test_at(row, index) = make_byte(static_cast<std::uint8_t>(value));
        }
      }
    }
  }
  return image;
}

auto make_gpu_test_shading(const std::uint32_t channel_count) -> scanner::core::ShadingMap {
  scanner::core::ShadingMap shading;
  shading.width = 17;
  shading.channels = channel_count;
  const std::size_t sample_count = static_cast<std::size_t>(shading.width) * channel_count;
  shading.dark.resize(sample_count);
  shading.gain.resize(sample_count);
  for (std::uint32_t x = 0; x < shading.width; ++x) {
    for (std::uint32_t c = 0; c < channel_count; ++c) {
      const std::size_t index = (static_cast<std::size_t>(x) * channel_count) + c;
      shading.dark.at(index) = 40.0 + (static_cast<double>(x) * 3.0) + (static_cast<double>(c) * 9.0);
      shading.gain.at(index) = 0.89 + (static_cast<double>(x) * 0.006) + (static_cast<double>(c) * 0.012);
    }
  }
  return shading;
}

// GPU regression covers every stage and backend-selection branch in one scenario matrix.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_gpu_image_pipeline() {
  using scanner::core::apply_image_pipeline;
  using scanner::core::apply_image_pipeline_with_backend;
  using scanner::core::ChannelTone;
  using scanner::core::ColorAdjustments;
  using scanner::core::ColorMatrix;
  using scanner::core::EnhancementOptions;
  using scanner::core::GeometryOptions;
  using scanner::core::NormalizedCrop;
  using scanner::core::processing_backend_info;
  using scanner::core::processing_backend_name;
  using scanner::core::ScaleMode;

  const auto [cpu_compiled, cpu_available] = processing_backend_info(ProcessingBackend::cpu);
  EXPECT_TRUE(cpu_compiled);
  EXPECT_TRUE(cpu_available);
  EXPECT_EQ(processing_backend_name(ProcessingBackend::cpu), std::string_view("cpu"));
  EXPECT_EQ(processing_backend_name(ProcessingBackend::metal), std::string_view("metal"));
  EXPECT_EQ(processing_backend_name(ProcessingBackend::automatic), std::string_view("auto"));

  const auto [metal_compiled, metal_available] = processing_backend_info(ProcessingBackend::metal);
  EXPECT_FALSE(metal_available && !metal_compiled);
  const auto inputs = std::array{
    make_gpu_test_image(33, 25, PixelFormat::rgb8),
    make_gpu_test_image(33, 25, PixelFormat::rgb16),
    make_gpu_test_image(33, 25, PixelFormat::gray8),
    make_gpu_test_image(33, 25, PixelFormat::gray16),
  };
  for (const auto& input : inputs) {
    EXPECT_TRUE(input.width == 33U && input.height == 25U);
  }

  PipelineOptions calibration;
  calibration.dark_levels = std::vector<std::uint16_t>{120, 310, 640};
  calibration.white_levels = std::vector<std::uint16_t>{60400, 61100, 62200};
  calibration.shading_map = make_gpu_test_shading(3);

  PipelineOptions gray_calibration;
  gray_calibration.dark_levels = std::vector<std::uint16_t>{180};
  gray_calibration.white_levels = std::vector<std::uint16_t>{61800};
  gray_calibration.shading_map = make_gpu_test_shading(1);

  PipelineOptions geometry;
  geometry.geometry = GeometryOptions{
    .crop = NormalizedCrop{.left = 0.13, .top = 0.19, .width = 0.61, .height = 0.67},
    .output_width = 27,
    .output_height = 21,
    .scale_mode = ScaleMode::fill,
  };

  PipelineOptions geometry_fit = geometry;
  geometry_fit.geometry.scale_mode = ScaleMode::fit;
  PipelineOptions geometry_stretch = geometry;
  geometry_stretch.geometry.scale_mode = ScaleMode::stretch;
  PipelineOptions cropped_only;
  cropped_only.geometry.crop = NormalizedCrop{.left = 0.13, .top = 0.19, .width = 0.61, .height = 0.67};

  PipelineOptions color;
  ColorMatrix matrix;
  matrix.coefficients = {1.03, -0.02, 0.04, -0.03, 0.97, 0.08, 0.05, -0.04, 0.91};
  color.color_matrix = matrix;
  color.gamma = 1.8;
  color.tone = {
    ChannelTone{
      .shadow_input = 0.03,
      .highlight_input = 0.92,
      .shadow_output = 0.05,
      .highlight_output = 0.98,
      .gamma = 1.1,
    },
    ChannelTone{
      .shadow_input = 0.02,
      .highlight_input = 0.95,
      .shadow_output = 0.03,
      .highlight_output = 0.97,
      .gamma = 0.9,
    },
    ChannelTone{
      .shadow_input = 0.04,
      .highlight_input = 0.90,
      .shadow_output = 0.01,
      .highlight_output = 0.99,
      .gamma = 1.2,
    },
  };
  color.color_adjustments = ColorAdjustments{
    .brightness = 0.05,
    .contrast = 0.15,
    .saturation = -0.1,
    .color_balance = {0.04, -0.03, 0.02},
  };
  PipelineOptions gray_color = color;
  gray_color.color_matrix.reset();

  PipelineOptions enhancements;
  enhancements.enhancement = EnhancementOptions{
    .descreen = 0.65,
    .dust_removal = 0.55,
    .backlight_correction = 0.45,
    .grain_reduction = 0.4,
    .color_restoration = 0.5,
    .auto_exposure = 0.35,
    .ade = 0.3,
  };
  PipelineOptions background_normalization;
  background_normalization.enhancement.background_normalization = {
    .enabled = true,
    .strength = 0.85,
    .scale = 1.6,
    .smoothing = 0.65,
    .ink_protection = 0.6,
    .color_tolerance = 0.55,
  };
  PipelineOptions background_and_auto = background_normalization;
  background_and_auto.enhancement.auto_exposure = 0.4;
  PipelineOptions descreen_only;
  descreen_only.enhancement.descreen = 0.65;
  PipelineOptions dust_only;
  dust_only.enhancement.dust_removal = 0.55;

  PipelineOptions sharpen;
  sharpen.unsharp_amount = 0.8;
  sharpen.unsharp_radius = 1.3;
  PipelineOptions sharpen_k7;
  sharpen_k7.unsharp_amount = 0.8;
  sharpen_k7.unsharp_radius = 1.0;
  PipelineOptions sharpen_generic;
  sharpen_generic.unsharp_amount = 0.6;
  sharpen_generic.unsharp_radius = 0.5;

  PipelineOptions grayscale;
  grayscale.output_color_mode = ColorMode::grayscale;

  PipelineOptions ordered_binary;
  ordered_binary.output_color_mode = ColorMode::binary;
  ordered_binary.ordered_dither = true;

  PipelineOptions floyd_binary;
  floyd_binary.output_color_mode = ColorMode::binary;

  const auto verify_cpu_fallback = [&](const Image& input, const PipelineOptions& options) -> void {
    auto cpu = apply_image_pipeline(input, options);
    EXPECT_OK(cpu);
    auto automatic = apply_image_pipeline_with_backend(input, options, ProcessingBackend::automatic);
    EXPECT_OK(automatic);
    if (cpu && automatic) {
      EXPECT_EQ(automatic->backend_used, ProcessingBackend::cpu);
      EXPECT_EQ(compare_images(*cpu, automatic->image).max_difference, std::size_t{0});
    }
    auto const metal = apply_image_pipeline_with_backend(input, options, ProcessingBackend::metal);
    EXPECT_ERROR(metal, SCANNER_STATUS_NOT_SUPPORTED);
  };

  if (!metal_available) {
    verify_cpu_fallback(inputs.at(0), color);
    auto binary = scanner::core::make_image(7, 5, PixelFormat::binary1);
    EXPECT_OK(binary);
    if (binary) {
      test_at(binary->row(0), 0) = make_byte(0xA0);
      auto automatic = apply_image_pipeline_with_backend(*binary, {}, ProcessingBackend::automatic);
      EXPECT_OK(automatic);
      if (automatic) {
        EXPECT_EQ(automatic->backend_used, ProcessingBackend::cpu);
      }
    }
    return;
  }

  const auto verify_metal = [&](const Image& input,
                                const PipelineOptions& options,
                                const std::size_t tolerance,
                                const std::string_view label,
                                const std::source_location location =
                                  std::source_location::current()) -> void {
    auto cpu = apply_image_pipeline(input, options);
    EXPECT_OK(cpu);
    auto metal = apply_image_pipeline_with_backend(input, options, ProcessingBackend::metal);
    EXPECT_OK(metal);
    if (cpu && metal) {
      EXPECT_EQ(metal->backend_used, ProcessingBackend::metal);
      expect_image_parity(*cpu, metal->image, tolerance, label, location);
    }
    auto automatic = apply_image_pipeline_with_backend(input, options, ProcessingBackend::automatic);
    EXPECT_OK(automatic);
    if (automatic) {
      EXPECT_EQ(automatic->backend_used, ProcessingBackend::metal);
      if (cpu) {
        expect_image_parity(*cpu, automatic->image, tolerance, label, location);
      }
    }
  };

  verify_metal(inputs.at(0), calibration, 1, "rgb8 calibration and shading");
  verify_metal(inputs.at(1), calibration, 1, "rgb16 calibration and shading");
  verify_metal(inputs.at(2), gray_calibration, 1, "gray8 calibration and shading");
  verify_metal(inputs.at(3), gray_calibration, 1, "gray16 calibration and shading");

  verify_metal(inputs.at(0), descreen_only, 1, "rgb8 descreen");
  verify_metal(inputs.at(0), dust_only, 1, "rgb8 dust removal");

  verify_metal(inputs.at(0), geometry, 1, "rgb8 fill resize");
  verify_metal(inputs.at(1), geometry_fit, 1, "rgb16 fit resize");
  verify_metal(inputs.at(2), geometry_stretch, 1, "gray8 stretch resize");
  verify_metal(inputs.at(3), cropped_only, 0, "gray16 crop copy");

  verify_metal(inputs.at(0), color, 4, "rgb8 color and tone");
  verify_metal(inputs.at(1), color, 16, "rgb16 color and tone");
  verify_metal(inputs.at(2), gray_color, 4, "gray8 tone and adjustments");
  verify_metal(inputs.at(3), gray_color, 16, "gray16 tone and adjustments");

  // A 1-LSB float rounding difference before dust removal can cross its threshold and
  // legitimately change the local median blend by up to 16 levels in the combined pipeline.
  verify_metal(inputs.at(0), enhancements, 16, "rgb8 enhancement filters");
  verify_metal(inputs.at(1), enhancements, 4, "rgb16 enhancement filters");
  verify_metal(inputs.at(2), enhancements, 2, "gray8 enhancement filters");
  verify_metal(inputs.at(3), enhancements, 2, "gray16 enhancement filters");

  verify_metal(inputs.at(0), background_normalization, 2, "rgb8 background normalization");
  verify_metal(inputs.at(1), background_normalization, 8, "rgb16 background normalization");
  verify_metal(inputs.at(2), background_normalization, 2, "gray8 background normalization");
  verify_metal(inputs.at(3), background_normalization, 8, "gray16 background normalization");
  verify_metal(inputs.at(0), background_and_auto, 4, "rgb8 background normalization and auto exposure");
  verify_metal(inputs.at(1), background_and_auto, 16, "rgb16 background normalization and auto exposure");

  verify_metal(inputs.at(0), sharpen, 4, "rgb8 unsharp");
  verify_metal(inputs.at(1), sharpen, 16, "rgb16 unsharp");
  verify_metal(inputs.at(2), sharpen, 4, "gray8 unsharp");
  verify_metal(inputs.at(3), sharpen, 16, "gray16 unsharp");
  verify_metal(inputs.at(0), sharpen_k7, 4, "rgb8 unsharp k7");
  verify_metal(inputs.at(1), sharpen_k7, 16, "rgb16 unsharp k7");
  verify_metal(inputs.at(2), sharpen_k7, 4, "gray8 unsharp k7");
  verify_metal(inputs.at(3), sharpen_k7, 16, "gray16 unsharp k7");
  verify_metal(inputs.at(0), sharpen_generic, 4, "rgb8 unsharp generic kernel");
  verify_metal(inputs.at(1), sharpen_generic, 16, "rgb16 unsharp generic kernel");

  const auto edge_rgb8 = make_gpu_test_image(1, 1, PixelFormat::rgb8);
  const auto edge_rgb16 = make_gpu_test_image(2, 3, PixelFormat::rgb16);
  const auto edge_gray8 = make_gpu_test_image(1, 4, PixelFormat::gray8);
  const auto edge_gray16 = make_gpu_test_image(4, 1, PixelFormat::gray16);
  verify_metal(edge_rgb8, enhancements, 16, "1x1 rgb8 enhancement boundaries");
  verify_metal(edge_rgb16, enhancements, 16, "2x3 rgb16 enhancement boundaries");
  verify_metal(edge_gray8, enhancements, 4, "1x4 gray8 enhancement boundaries");
  verify_metal(edge_gray16, enhancements, 16, "4x1 gray16 enhancement boundaries");
  verify_metal(edge_rgb8, sharpen_k7, 4, "1x1 rgb8 unsharp k7");
  verify_metal(edge_rgb16, sharpen_k7, 16, "2x3 rgb16 unsharp k7");
  verify_metal(edge_gray8, sharpen_generic, 4, "1x4 gray8 unsharp generic kernel");
  verify_metal(edge_gray16, sharpen_generic, 16, "4x1 gray16 unsharp generic kernel");

  verify_metal(inputs.at(0), grayscale, 0, "rgb8 grayscale");
  verify_metal(inputs.at(1), grayscale, 0, "rgb16 grayscale");
  verify_metal(inputs.at(0), ordered_binary, 0, "rgb8 ordered binary");
  verify_metal(inputs.at(1), ordered_binary, 0, "rgb16 ordered binary");
  verify_metal(inputs.at(2), floyd_binary, 0, "gray8 Floyd-Steinberg binary");
  verify_metal(inputs.at(3), floyd_binary, 0, "gray16 Floyd-Steinberg binary");

  auto deterministic_first = apply_image_pipeline_with_backend(inputs.at(1), color, ProcessingBackend::metal);
  auto deterministic_second =
    apply_image_pipeline_with_backend(inputs.at(1), color, ProcessingBackend::metal);
  EXPECT_OK(deterministic_first);
  EXPECT_OK(deterministic_second);
  if (deterministic_first && deterministic_second) {
    expect_image_parity(deterministic_first->image, deterministic_second->image, 0, "Metal determinism");
  }

  PipelineOptions missing_white;
  missing_white.dark_levels = std::vector<std::uint16_t>{0, 0, 0};
  EXPECT_ERROR(apply_image_pipeline_with_backend(inputs.at(0), missing_white, ProcessingBackend::metal),
               SCANNER_STATUS_INVALID_ARGUMENT);

  auto binary_input = scanner::core::make_image(9, 5, PixelFormat::binary1);
  EXPECT_OK(binary_input);
  if (binary_input) {
    test_at(binary_input->row(0), 0) = make_byte(0xA0);
    EXPECT_ERROR(apply_image_pipeline_with_backend(*binary_input, {}, ProcessingBackend::metal),
                 SCANNER_STATUS_NOT_SUPPORTED);
    auto automatic = apply_image_pipeline_with_backend(*binary_input, {}, ProcessingBackend::automatic);
    EXPECT_OK(automatic);
    if (automatic) {
      EXPECT_EQ(automatic->backend_used, ProcessingBackend::cpu);
    }
  }

  cmsHPROFILE srgb_profile = cmsCreate_sRGBProfile();
  EXPECT_TRUE(srgb_profile != nullptr);
  if (srgb_profile != nullptr) {
    cmsUInt32Number icc_size = 0;
    EXPECT_TRUE(cmsSaveProfileToMem(srgb_profile, nullptr, &icc_size) != 0);
    std::vector<Byte> icc_bytes(icc_size);
    EXPECT_TRUE(cmsSaveProfileToMem(srgb_profile, icc_bytes.data(), &icc_size) != 0);
    cmsCloseProfile(srgb_profile);
    PipelineOptions icc;
    icc.icc_profile = std::move(icc_bytes);
    verify_metal(inputs.at(0), icc, 0, "rgb8 ICC download/apply/upload");
  }
}

auto make_c_scan_options() -> scanner_scan_options {
  return scanner_scan_options{
    .color_mode = SCANNER_COLOR_RGB,
    .bit_depth = 16,
    .x_dpi = 300,
    .y_dpi = 300,
    .left = 0,
    .top = 0,
    .width = 16,
    .height = 8,
    .block_lines = 2,
    .flags = SCANNER_SCAN_FLAG_NONE,
  };
}

struct CProgressContext {
  int calls{0};
  std::uint32_t rows{0};
  std::uint32_t total_rows{0};
  double fraction{0.0};
};

void c_progress_callback(const scanner_scan_progress* progress, void* user_data) {
  if (auto* const context = static_cast<CProgressContext*>(user_data);
      context != nullptr && progress != nullptr) {
    ++context->calls;
    context->rows = progress->rows_received;
    context->total_rows = progress->total_rows;
    context->fraction = progress->fraction;
  }
}

// NOLINTNEXTLINE(misc-const-correctness) -- C callback signature fixes the pointee type.
auto c_cancel_callback([[maybe_unused]] void* user_data) -> int {
  return 1;
}

// NOLINTNEXTLINE(misc-const-correctness) -- C callback signature fixes the pointee type.
auto c_no_cancel_callback([[maybe_unused]] void* user_data) -> int {
  return 0;
}

[[nodiscard]] auto result_status(scanner_result result) noexcept -> scanner_status {
  const scanner_status status = result.status;
  scanner_result_free(&result);
  return status;
}

void test_c_api_image_processing() {
  constexpr std::array<std::uint8_t, 12> postprocess_input{
    100,
    200,
    50,
    10,
    20,
    30,
    250,
    250,
    250,
    0,
    0,
    0,
  };
  scanner_image_view input_view{};
  input_view.width = 2;
  input_view.height = 2;
  input_view.bit_depth = 8;
  input_view.channels = 3;
  input_view.row_stride = 6;
  input_view.pixel_format[0] = SCANNER_PIXEL_FORMAT_RGB8;
  input_view.pixels = postprocess_input.data();
  input_view.pixels_size = postprocess_input.size();
  scanner_postprocess_options postprocess{};
  EXPECT_EQ(result_status(scanner_postprocess_options_default(nullptr)), SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(result_status(scanner_postprocess_options_default(&postprocess)), SCANNER_STATUS_OK);
  EXPECT_EQ(postprocess.crop_enabled, 1U);
  EXPECT_EQ(postprocess.scale_mode, static_cast<std::uint32_t>(SCANNER_SCALE_FILL));
  EXPECT_EQ(postprocess.output_color_mode, static_cast<std::uint32_t>(SCANNER_OUTPUT_COLOR_PRESERVE));
  EXPECT_EQ(postprocess.gamma, 1.0);
  EXPECT_EQ(postprocess.unsharp_radius, 1.0);
  const scanner_defaults* defaults = scanner_defaults_get();
  EXPECT_TRUE(defaults != nullptr);
  if (defaults != nullptr) {
    EXPECT_EQ(defaults->scan.color_mode, SCANNER_COLOR_RGB);
    EXPECT_EQ(defaults->scan.bit_depth, 8U);
    EXPECT_EQ(defaults->scan.x_dpi, 300U);
    EXPECT_EQ(defaults->scan.y_dpi, 300U);
    EXPECT_EQ(defaults->scan.width, 2480U);
    EXPECT_EQ(defaults->scan.height, 3508U);
    EXPECT_EQ(defaults->scan.left, 0U);
    EXPECT_EQ(defaults->scan.top, 0U);
    EXPECT_EQ(defaults->scan.block_lines, 2U);
    EXPECT_EQ(defaults->scan.flags, static_cast<std::uint32_t>(SCANNER_SCAN_FLAG_NONE));
    EXPECT_EQ(defaults->output_target, SCANNER_OUTPUT_TARGET_SOURCE);
    EXPECT_EQ(defaults->custom_output_width, 0U);
    EXPECT_EQ(defaults->custom_output_height, 0U);
    EXPECT_EQ(defaults->processing_backend, SCANNER_PROCESSING_BACKEND_AUTO);
    EXPECT_EQ(defaults->transport_backend, SCANNER_TRANSPORT_BACKEND_LIBUSB);
    EXPECT_EQ(defaults->remember_history, 1U);
    EXPECT_EQ(defaults->postprocess.crop_enabled, 1U);
    EXPECT_EQ(defaults->postprocess.scale_mode, static_cast<std::uint32_t>(SCANNER_SCALE_FILL));
    EXPECT_EQ(defaults->postprocess.output_color_mode, static_cast<std::uint32_t>(SCANNER_OUTPUT_COLOR_RGB));
    const auto scan_paper_id = c_string_view(std::span<const char>(defaults->scan_paper.id));
    const auto target_paper_id = c_string_view(std::span<const char>(defaults->target_paper.id));
    EXPECT_EQ(scan_paper_id, std::string_view("builtin.a4"));
    EXPECT_EQ(target_paper_id, std::string_view("builtin.a4"));
    EXPECT_TRUE(std::abs(defaults->scan_paper.width_inches - 8.267716535433071) < 1.0e-9);
    EXPECT_TRUE(std::abs(defaults->scan_paper.height_inches - 11.692913385826772) < 1.0e-9);
  }
  size_t builtin_paper_count = 0;
  const scanner_paper_defaults* builtin_papers = scanner_builtin_papers_get(&builtin_paper_count);
  EXPECT_TRUE(builtin_papers != nullptr);
  EXPECT_EQ(builtin_paper_count, std::size_t{3});
  if (builtin_papers != nullptr && builtin_paper_count == 3) {
    const std::span paper_span(builtin_papers, builtin_paper_count);
    EXPECT_EQ(c_string_view(std::span<const char>(test_at(paper_span, 0).id)),
              std::string_view("builtin.a4"));
    EXPECT_EQ(c_string_view(std::span<const char>(test_at(paper_span, 1).id)),
              std::string_view("builtin.letter"));
    EXPECT_EQ(c_string_view(std::span<const char>(test_at(paper_span, 2).id)),
              std::string_view("builtin.photo4x6"));
  }
  EXPECT_EQ(postprocess.background_normalization.enabled, 0U);
  EXPECT_EQ(postprocess.background_normalization.strength, 1.0);
  EXPECT_EQ(postprocess.background_normalization.scale, 1.0);
  EXPECT_EQ(postprocess.background_normalization.smoothing, 0.55);
  EXPECT_EQ(postprocess.background_normalization.ink_protection, 0.5);
  EXPECT_EQ(postprocess.background_normalization.color_tolerance, 0.5);
  postprocess.output_color_mode = SCANNER_OUTPUT_COLOR_GRAYSCALE;
  postprocess.crop_enabled = 0;
  scanner_image_view processed_view{};
  std::size_t processed_required = 0;
  EXPECT_EQ(result_status(scanner_image_process(
              &input_view, &postprocess, &processed_view, nullptr, 0, &processed_required)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(processed_required, std::size_t{4});
  EXPECT_EQ(processed_view.width, 2U);
  EXPECT_EQ(processed_view.height, 2U);
  EXPECT_EQ(processed_view.bit_depth, 8U);
  EXPECT_EQ(processed_view.channels, 1U);
  std::array<std::uint8_t, 4> processed_pixels{};
  EXPECT_EQ(result_status(scanner_image_process(&input_view,
                                                &postprocess,
                                                &processed_view,
                                                processed_pixels.data(),
                                                processed_pixels.size(),
                                                &processed_required)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(processed_view.pixels, processed_pixels.data());
  EXPECT_EQ(processed_view.pixels_size, std::size_t{4});
  EXPECT_EQ(processed_pixels.at(0), std::uint8_t{151});
  EXPECT_EQ(processed_pixels.at(1), std::uint8_t{20});
  EXPECT_EQ(processed_pixels.at(2), std::uint8_t{250});
  EXPECT_EQ(processed_pixels.at(3), std::uint8_t{0});

  auto binary_process_options = postprocess;
  binary_process_options.output_color_mode = SCANNER_OUTPUT_COLOR_BINARY;
  binary_process_options.ordered_dither = 1;
  scanner_image_view binary_view{};
  std::size_t binary_required = 0;
  EXPECT_EQ(result_status(scanner_image_process(
              &input_view, &binary_process_options, &binary_view, nullptr, 0, &binary_required)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(binary_required, std::size_t{2});
  EXPECT_EQ(binary_view.width, 2U);
  EXPECT_EQ(binary_view.height, 2U);
  EXPECT_EQ(binary_view.bit_depth, 1U);
  EXPECT_EQ(binary_view.channels, 1U);
  EXPECT_EQ(binary_view.row_stride, 1U);
  EXPECT_EQ(binary_view.pixel_format[0], std::uint32_t{SCANNER_PIXEL_FORMAT_BINARY1});
  std::array<std::uint8_t, 2> binary_pixels{};
  EXPECT_EQ(result_status(scanner_image_process(&input_view,
                                                &binary_process_options,
                                                &binary_view,
                                                binary_pixels.data(),
                                                binary_pixels.size(),
                                                &binary_required)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(binary_view.pixels_size, std::size_t{2});

  auto normalized_options = postprocess;
  normalized_options.background_normalization.enabled = 1;
  normalized_options.background_normalization.strength = 1.0;
  scanner_image_view normalized_view{};
  std::size_t normalized_required = 0;
  EXPECT_EQ(result_status(scanner_image_process(
              &input_view, &normalized_options, &normalized_view, nullptr, 0, &normalized_required)),
            SCANNER_STATUS_OK);
  std::array<std::uint8_t, 4> normalized_pixels{};
  EXPECT_EQ(result_status(scanner_image_process(&input_view,
                                                &normalized_options,
                                                &normalized_view,
                                                normalized_pixels.data(),
                                                normalized_pixels.size(),
                                                &normalized_required)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(normalized_view.pixels_size, std::size_t{4});

  auto invalid_normalization = postprocess;
  invalid_normalization.background_normalization.enabled = 1;
  invalid_normalization.background_normalization.strength = 1.5;
  std::array<std::uint8_t, 4> untouched_pixels{};
  EXPECT_EQ(result_status(scanner_image_process(&input_view,
                                                &invalid_normalization,
                                                &normalized_view,
                                                untouched_pixels.data(),
                                                untouched_pixels.size(),
                                                &normalized_required)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_TRUE(
    std::ranges::all_of(untouched_pixels, [](const std::uint8_t value) -> bool { return value == 0; }));

  int backend_available = -1;
  EXPECT_EQ(result_status(
              scanner_image_processing_backend_available(SCANNER_PROCESSING_BACKEND_CPU, &backend_available)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(backend_available, 1);
  EXPECT_EQ(result_status(scanner_image_processing_backend_available(SCANNER_PROCESSING_BACKEND_AUTO,
                                                                     &backend_available)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(result_status(scanner_image_processing_backend_available(SCANNER_PROCESSING_BACKEND_METAL,
                                                                     &backend_available)),
            SCANNER_STATUS_OK);
  const bool metal_backend_available = backend_available != 0;
  EXPECT_EQ(
    result_status(scanner_image_processing_backend_available(SCANNER_PROCESSING_BACKEND_CPU, nullptr)),
    SCANNER_STATUS_INVALID_ARGUMENT);

  scanner_processing_backend used_backend = SCANNER_PROCESSING_BACKEND_METAL;
  std::size_t backend_required = 0;
  EXPECT_EQ(result_status(scanner_image_process_with_backend(&input_view,
                                                             &postprocess,
                                                             &processed_view,
                                                             nullptr,
                                                             0,
                                                             &backend_required,
                                                             SCANNER_PROCESSING_BACKEND_CPU,
                                                             &used_backend)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(backend_required, std::size_t{4});
  EXPECT_EQ(used_backend, SCANNER_PROCESSING_BACKEND_AUTO);
  EXPECT_EQ(processed_view.width, 2U);
  EXPECT_EQ(processed_view.height, 2U);
  EXPECT_EQ(processed_view.pixels, nullptr);

  std::array<std::uint8_t, 4> backend_pixels{};
  used_backend = SCANNER_PROCESSING_BACKEND_AUTO;
  EXPECT_EQ(result_status(scanner_image_process_with_backend(&input_view,
                                                             &postprocess,
                                                             &processed_view,
                                                             backend_pixels.data(),
                                                             backend_pixels.size(),
                                                             &backend_required,
                                                             SCANNER_PROCESSING_BACKEND_CPU,
                                                             &used_backend)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(used_backend, SCANNER_PROCESSING_BACKEND_CPU);
  EXPECT_EQ(backend_pixels, processed_pixels);
  EXPECT_EQ(processed_view.pixels, backend_pixels.data());

  used_backend = SCANNER_PROCESSING_BACKEND_CPU;
  const auto metal_process =
    result_status(scanner_image_process_with_backend(&input_view,
                                                     &postprocess,
                                                     &processed_view,
                                                     backend_pixels.data(),
                                                     backend_pixels.size(),
                                                     &backend_required,
                                                     SCANNER_PROCESSING_BACKEND_METAL,
                                                     &used_backend));
  if (metal_backend_available) {
    EXPECT_EQ(metal_process, SCANNER_STATUS_OK);
    EXPECT_EQ(used_backend, SCANNER_PROCESSING_BACKEND_METAL);
    EXPECT_EQ(backend_pixels, processed_pixels);
  } else {
    EXPECT_EQ(metal_process, SCANNER_STATUS_NOT_SUPPORTED);
    EXPECT_EQ(used_backend, SCANNER_PROCESSING_BACKEND_AUTO);
    EXPECT_EQ(processed_view.width, 0U);
  }

  used_backend = SCANNER_PROCESSING_BACKEND_AUTO;
  EXPECT_EQ(result_status(scanner_image_process_with_backend(&input_view,
                                                             &postprocess,
                                                             &processed_view,
                                                             backend_pixels.data(),
                                                             backend_pixels.size(),
                                                             &backend_required,
                                                             SCANNER_PROCESSING_BACKEND_AUTO,
                                                             &used_backend)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(used_backend,
            metal_backend_available ? SCANNER_PROCESSING_BACKEND_METAL : SCANNER_PROCESSING_BACKEND_CPU);
  EXPECT_EQ(backend_pixels, processed_pixels);

  std::array<std::uint8_t, 4> sentinel_pixels{0xAA, 0xBB, 0xCC, 0xDD};
  used_backend = SCANNER_PROCESSING_BACKEND_CPU;
  EXPECT_EQ(result_status(scanner_image_process_with_backend(&input_view,
                                                             &postprocess,
                                                             &processed_view,
                                                             sentinel_pixels.data(),
                                                             1,
                                                             &backend_required,
                                                             SCANNER_PROCESSING_BACKEND_CPU,
                                                             &used_backend)),
            SCANNER_STATUS_BUFFER_TOO_SMALL);
  EXPECT_EQ(backend_required, std::size_t{4});
  EXPECT_EQ(used_backend, SCANNER_PROCESSING_BACKEND_AUTO);
  EXPECT_EQ(processed_view.width, 0U);
  EXPECT_EQ(sentinel_pixels, (std::array<std::uint8_t, 4>{0xAA, 0xBB, 0xCC, 0xDD}));

  EXPECT_EQ(result_status(scanner_image_process_with_backend(&input_view,
                                                             &postprocess,
                                                             &processed_view,
                                                             nullptr,
                                                             1,
                                                             &backend_required,
                                                             SCANNER_PROCESSING_BACKEND_CPU,
                                                             &used_backend)),
            SCANNER_STATUS_BUFFER_TOO_SMALL);
  EXPECT_EQ(result_status(scanner_image_process_with_backend(&input_view,
                                                             &postprocess,
                                                             nullptr,
                                                             nullptr,
                                                             0,
                                                             &backend_required,
                                                             SCANNER_PROCESSING_BACKEND_CPU,
                                                             &used_backend)),
            SCANNER_STATUS_INVALID_ARGUMENT);

  postprocess.output_color_mode = 99;
  EXPECT_EQ(result_status(scanner_image_process(
              &input_view, &postprocess, &processed_view, nullptr, 0, &processed_required)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(result_status(
              scanner_image_process(nullptr, &postprocess, &processed_view, nullptr, 0, &processed_required)),
            SCANNER_STATUS_INVALID_ARGUMENT);
}

void test_c_api() {
  EXPECT_EQ(scanner_test_c23_invalid_enum_paths(), 0);
  scanner_handle* handle = nullptr;
  EXPECT_EQ(result_status(scanner_handle_create(0, nullptr, 0, nullptr)), SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(result_status(scanner_handle_create(99, nullptr, 0, &handle)), SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(handle, nullptr);
  EXPECT_EQ(result_status(scanner_handle_create(0, nullptr, 0, &handle)), SCANNER_STATUS_OK);
  EXPECT_TRUE(handle != nullptr);
  if (handle == nullptr) {
    return;
  }

  scanner_device_info info{};
  EXPECT_EQ(result_status(scanner_handle_get_info(handle, &info)), SCANNER_STATUS_OK);
  EXPECT_EQ(info.vendor_id, std::uint16_t{0x04B8});
  EXPECT_EQ(info.product_id, std::uint16_t{0x0139});
  EXPECT_EQ(info.model_id, std::uint16_t{0x8B});
  EXPECT_EQ(fixed_string(std::span(info.name)), std::string("Epson Perfection V30 SE"));
  EXPECT_EQ(fixed_string(std::span(info.firmware_sha256)),
            std::string(scanner::core::kV30SeWindowsFirmwareSha256));
  EXPECT_EQ(result_status(scanner_handle_get_info(handle, nullptr)), SCANNER_STATUS_INVALID_ARGUMENT);

  auto const options = make_c_scan_options();
  scanner_image_view view{};
  view.width = 999;
  std::size_t required = 0;
  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &options, &view, nullptr, 0, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(required, std::size_t{16U} * 8U * 6U);
  EXPECT_EQ(view.width, 0U);
  EXPECT_EQ(view.pixels, nullptr);

  EXPECT_EQ(result_status(scanner_handle_open(handle)), SCANNER_STATUS_OK);
  EXPECT_EQ(result_status(scanner_handle_open(handle)), SCANNER_STATUS_INVALID_ARGUMENT);

  std::array<std::uint8_t, 8> tiny{};
  EXPECT_EQ(
    result_status(scanner_handle_scan(
      handle, &options, &view, tiny.data(), tiny.size(), &required, nullptr, nullptr, nullptr, nullptr)),
    SCANNER_STATUS_BUFFER_TOO_SMALL);
  EXPECT_EQ(required, std::size_t{16U} * 8U * 6U);
  EXPECT_EQ(view.width, 0U);
  EXPECT_EQ(view.pixels, nullptr);
  EXPECT_TRUE(std::ranges::all_of(tiny, [](const std::uint8_t value) -> bool { return value == 0; }));

  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &options, &view, nullptr, required, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_BUFFER_TOO_SMALL);

  std::uint8_t* pixels = nullptr;
  EXPECT_EQ(result_status(scanner_buffer_alloc(required, &pixels)), SCANNER_STATUS_OK);
  EXPECT_TRUE(pixels != nullptr);
  if (pixels == nullptr) {
    scanner_handle_destroy(handle);
    return;
  }

  CProgressContext progress_context;
  EXPECT_EQ(result_status(scanner_handle_scan(handle,
                                              &options,
                                              &view,
                                              pixels,
                                              required,
                                              &required,
                                              c_progress_callback,
                                              &progress_context,
                                              c_no_cancel_callback,
                                              nullptr)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(progress_context.calls, 8);
  EXPECT_EQ(progress_context.rows, 8U);
  EXPECT_EQ(progress_context.total_rows, 8U);
  EXPECT_EQ(progress_context.fraction, 1.0);
  EXPECT_EQ(view.width, 16U);
  EXPECT_EQ(view.height, 8U);
  EXPECT_EQ(view.bit_depth, 16U);
  EXPECT_EQ(view.channels, 3U);
  EXPECT_EQ(view.row_stride, 96U);
  EXPECT_EQ(view.pixel_format[0], std::uint32_t{SCANNER_PIXEL_FORMAT_RGB16});
  EXPECT_EQ(view.pixel_format[1], 0U);
  EXPECT_EQ(view.pixels, pixels);
  EXPECT_EQ(view.pixels_size, required);
  const auto pixel_bytes = std::as_bytes(std::span(pixels, required));
  EXPECT_EQ(read_le16(pixel_bytes.subspan(0, 2)), std::uint16_t{64});
  EXPECT_EQ(read_le16(pixel_bytes.subspan(2, 2)), std::uint16_t{4160});
  EXPECT_EQ(read_le16(pixel_bytes.subspan(4, 2)), std::uint16_t{8256});

  auto raw_options = options;
  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &raw_options, &view, pixels, required, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(view.width, 16U);
  EXPECT_EQ(view.height, 8U);
  auto bad_flags = options;
  bad_flags.flags = 0x80000000U;
  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &bad_flags, &view, pixels, required, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  scanner_shading_map_info shading_info{};
  std::size_t shading_samples = 0;
  EXPECT_EQ(result_status(
              scanner_handle_get_shading_map(handle, &shading_info, nullptr, nullptr, 0, &shading_samples)),
            SCANNER_STATUS_NOT_SUPPORTED);
  EXPECT_EQ(result_status(
              scanner_handle_get_shading_map(nullptr, &shading_info, nullptr, nullptr, 0, &shading_samples)),
            SCANNER_STATUS_INVALID_ARGUMENT);

  test_c_api_image_processing();

  auto cancelled_scan = scanner_handle_scan(
    handle, &options, &view, pixels, required, &required, nullptr, nullptr, c_cancel_callback, nullptr);
  EXPECT_EQ(cancelled_scan.status, SCANNER_STATUS_CANCELLED);
  EXPECT_EQ(cancelled_scan.diagnostic.id, SCANNER_DIAGNOSTIC_SCAN_CANCELLED);
  scanner_result_free(&cancelled_scan);
  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &options, &view, pixels, required, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_OK);

  auto binary_options = options;
  binary_options.color_mode = SCANNER_COLOR_BINARY;
  binary_options.bit_depth = 8;
  binary_options.height = 4;
  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &binary_options, &view, nullptr, 0, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(required, std::size_t{64});
  EXPECT_EQ(
    result_status(scanner_handle_scan(
      handle, &binary_options, &view, pixels, required, &required, nullptr, nullptr, nullptr, nullptr)),
    SCANNER_STATUS_OK);
  EXPECT_EQ(required, std::size_t{64});
  EXPECT_EQ(view.bit_depth, 8U);
  EXPECT_EQ(view.channels, 1U);
  EXPECT_EQ(view.row_stride, 16U);
  EXPECT_EQ(view.pixel_format[0], std::uint32_t{SCANNER_PIXEL_FORMAT_GRAY8});
  EXPECT_EQ(view.pixels_size, std::size_t{64});

  auto bad_options = options;
  bad_options.bit_depth = 7;
  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &bad_options, &view, pixels, required, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  bad_options = options;
  bad_options.block_lines = 256;
  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &bad_options, &view, pixels, required, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  bad_options = options;
  bad_options.x_dpi = 70000;
  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &bad_options, &view, pixels, required, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  bad_options = options;
  bad_options.x_dpi = 600;
  bad_options.y_dpi = 300;
  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &bad_options, &view, pixels, required, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_NOT_SUPPORTED);

  EXPECT_EQ(result_status(scanner_handle_scan(
              nullptr, &options, &view, pixels, required, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(result_status(scanner_handle_cancel(nullptr)), SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(result_status(scanner_handle_cancel(handle)), SCANNER_STATUS_OK);
  EXPECT_EQ(result_status(scanner_handle_scan(handle,
                                              &options,
                                              &view,
                                              pixels,
                                              std::size_t{16U} * 8U * 6U,
                                              &required,
                                              nullptr,
                                              nullptr,
                                              nullptr,
                                              nullptr)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(result_status(scanner_handle_close(handle)), SCANNER_STATUS_OK);
  EXPECT_EQ(result_status(scanner_handle_close(handle)), SCANNER_STATUS_OK);
  EXPECT_EQ(result_status(scanner_handle_scan(handle,
                                              &options,
                                              &view,
                                              pixels,
                                              std::size_t{16U} * 8U * 6U,
                                              &required,
                                              nullptr,
                                              nullptr,
                                              nullptr,
                                              nullptr)),
            SCANNER_STATUS_INVALID_ARGUMENT);

  scanner_buffer_free(pixels);
  scanner_buffer_free(nullptr);
  std::uint8_t sentinel = 0;
  std::uint8_t* zero_buffer = &sentinel;
  EXPECT_EQ(result_status(scanner_buffer_alloc(0, &zero_buffer)), SCANNER_STATUS_OK);
  EXPECT_EQ(zero_buffer, nullptr);
  EXPECT_EQ(result_status(scanner_buffer_alloc(16, nullptr)), SCANNER_STATUS_INVALID_ARGUMENT);
  scanner_handle_destroy(handle);
  scanner_handle_destroy(nullptr);

#if SCANNER_HAVE_LIBUSB
  EXPECT_EQ(scanner_libusb_install_transport_backend(), 0);
  EXPECT_TRUE(
    static_cast<bool>(scanner::core::registered_transport_factory(SCANNER_TRANSPORT_BACKEND_LIBUSB)));
  scanner_handle* libusb_handle = nullptr;
  EXPECT_EQ(result_status(scanner_handle_create(1, nullptr, 0, &libusb_handle)), SCANNER_STATUS_OK);
  EXPECT_TRUE(libusb_handle != nullptr);
  scanner_handle_destroy(libusb_handle);

  std::size_t device_count = 1;
  EXPECT_EQ(result_status(scanner_libusb_enumerate_devices(0xFFFF, 0xFFFF, nullptr, 0, nullptr)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(result_status(scanner_libusb_enumerate_devices(0xFFFF, 0xFFFF, nullptr, 1, &device_count)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(device_count, std::size_t{0});
  EXPECT_EQ(result_status(scanner_libusb_enumerate_devices(0xFFFF, 0xFFFF, nullptr, 0, &device_count)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(device_count, std::size_t{0});
  scanner_libusb_device_info probe{};
  EXPECT_EQ(result_status(scanner_libusb_enumerate_devices(0xFFFF, 0xFFFF, &probe, 1, &device_count)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(device_count, std::size_t{0});
#endif
}

void test_transport_registry_contract() {
  scanner::core::register_transport_factory(SCANNER_TRANSPORT_BACKEND_MOCK, {});
  scanner::core::register_transport_factory(SCANNER_TRANSPORT_BACKEND_LIBUSB, {});

  scanner_transport_backend_info info{
    .compiled = 1U,
    .installed = 1U,
    .available = 1U,
    .reserved = 1U,
  };
  auto null_query = scanner_transport_backend_get_info(SCANNER_TRANSPORT_BACKEND_MOCK, nullptr);
  EXPECT_EQ(null_query.status, SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(null_query.diagnostic.id, SCANNER_DIAGNOSTIC_NULL_POINTER);
  scanner_result_free(&null_query);

  auto query = scanner_transport_backend_get_info(SCANNER_TRANSPORT_BACKEND_MOCK, &info);
  EXPECT_EQ(query.status, SCANNER_STATUS_OK);
  EXPECT_EQ(info.compiled, SCANNER_ENABLE_MOCK ? std::uint8_t{1U} : std::uint8_t{0U});
  EXPECT_EQ(info.installed, std::uint8_t{0U});
  EXPECT_EQ(info.available, std::uint8_t{0U});
  scanner_result_free(&query);

  auto install = scanner_transport_backend_try_install(SCANNER_TRANSPORT_BACKEND_MOCK, &info);
  if constexpr (SCANNER_ENABLE_MOCK) {
    EXPECT_EQ(install.status, SCANNER_STATUS_OK);
    EXPECT_EQ(info.compiled, std::uint8_t{1U});
    EXPECT_EQ(info.installed, std::uint8_t{1U});
    EXPECT_EQ(info.available, std::uint8_t{1U});
    scanner_result_free(&install);
    auto repeat = scanner_transport_backend_try_install(SCANNER_TRANSPORT_BACKEND_MOCK, &info);
    EXPECT_EQ(repeat.status, SCANNER_STATUS_OK);
    EXPECT_EQ(info.available, std::uint8_t{1U});
    scanner_result_free(&repeat);
  } else {
    EXPECT_EQ(install.status, SCANNER_STATUS_NOT_SUPPORTED);
    EXPECT_EQ(install.diagnostic.id, SCANNER_DIAGNOSTIC_BACKEND_FACTORY_MISSING);
    EXPECT_EQ(info.compiled, std::uint8_t{0U});
    EXPECT_EQ(info.installed, std::uint8_t{0U});
    EXPECT_EQ(info.available, std::uint8_t{0U});
    scanner_result_free(&install);
  }

  auto libusb_query = scanner_transport_backend_get_info(SCANNER_TRANSPORT_BACKEND_LIBUSB, &info);
  EXPECT_EQ(libusb_query.status, SCANNER_STATUS_OK);
  EXPECT_EQ(info.compiled, SCANNER_HAVE_LIBUSB ? std::uint8_t{1U} : std::uint8_t{0U});
  EXPECT_EQ(info.installed, std::uint8_t{0U});
  EXPECT_EQ(info.available, std::uint8_t{0U});
  scanner_result_free(&libusb_query);

  auto libusb_install = scanner_transport_backend_try_install(SCANNER_TRANSPORT_BACKEND_LIBUSB, &info);
  if constexpr (SCANNER_HAVE_LIBUSB) {
    EXPECT_EQ(libusb_install.status, SCANNER_STATUS_OK);
    EXPECT_EQ(info.available, std::uint8_t{1U});
  } else {
    EXPECT_EQ(libusb_install.status, SCANNER_STATUS_NOT_SUPPORTED);
    EXPECT_EQ(info.available, std::uint8_t{0U});
  }
  scanner_result_free(&libusb_install);
}

void test_c_api_diagnostics() {
  scanner_handle* handle = nullptr;
  auto invalid_backend = scanner_handle_create(99, nullptr, 0, &handle);
  EXPECT_EQ(invalid_backend.status, SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(invalid_backend.diagnostic.id, SCANNER_DIAGNOSTIC_INVALID_BACKEND_KIND);
  EXPECT_EQ(invalid_backend.diagnostic.payload_kind, SCANNER_DIAGNOSTIC_PAYLOAD_RANGE);
  EXPECT_TRUE(invalid_backend.diagnostic.range.bounded != 0);
  EXPECT_EQ(invalid_backend.diagnostic.range.value, 99.0);
  EXPECT_EQ(invalid_backend.diagnostic.range.minimum, 0.0);
  EXPECT_EQ(invalid_backend.diagnostic.range.maximum, 1.0);
  scanner_result_free(&invalid_backend);
  EXPECT_EQ(invalid_backend.status, SCANNER_STATUS_OK);
  EXPECT_EQ(invalid_backend.diagnostic.id, SCANNER_DIAGNOSTIC_NONE);
  scanner_result_free(&invalid_backend);

  constexpr std::array<std::uint8_t, 12> source_pixels{
    100,
    200,
    50,
    10,
    20,
    30,
    250,
    250,
    250,
    0,
    0,
    0,
  };
  scanner_image_view input{};
  input.width = 2;
  input.height = 2;
  input.bit_depth = 8;
  input.channels = 3;
  input.row_stride = 6;
  input.pixel_format[0] = SCANNER_PIXEL_FORMAT_RGB8;
  input.pixels = source_pixels.data();
  input.pixels_size = source_pixels.size();

  scanner_postprocess_options options{};
  auto defaults = scanner_postprocess_options_default(&options);
  EXPECT_EQ(defaults.status, SCANNER_STATUS_OK);
  scanner_result_free(&defaults);
  options.output_color_mode = SCANNER_OUTPUT_COLOR_PRESERVE;

  std::array<int, 4> concurrent_checks{};
  {
    std::array<std::jthread, 4> workers;
    for (std::size_t index = 0; index < workers.size(); ++index) {
      workers.at(index) = std::jthread([&, index] -> void {
        scanner_image_view local_output{};
        std::size_t local_required = 0;
        auto result = scanner_image_process(&input, &options, &local_output, nullptr, 0, &local_required);
        const bool valid = result.status == SCANNER_STATUS_OK &&
                           result.diagnostic.id == SCANNER_DIAGNOSTIC_NONE && local_required > 0;
        scanner_result_free(&result);
        concurrent_checks.at(index) = valid ? 1 : 0;
      });
    }
  }
  EXPECT_TRUE(std::ranges::all_of(concurrent_checks, [](const int value) -> bool { return value == 1; }));

  scanner_image_view output{};
  std::size_t required = 0;
  auto size_query = scanner_image_process(&input, &options, &output, nullptr, 0, &required);
  EXPECT_EQ(size_query.status, SCANNER_STATUS_OK);
  EXPECT_EQ(size_query.diagnostic.id, SCANNER_DIAGNOSTIC_NONE);
  scanner_result_free(&size_query);

  std::array<std::uint8_t, 1> too_small{};
  auto too_small_result =
    scanner_image_process(&input, &options, &output, too_small.data(), too_small.size(), &required);
  EXPECT_EQ(too_small_result.status, SCANNER_STATUS_BUFFER_TOO_SMALL);
  EXPECT_EQ(too_small_result.diagnostic.id, SCANNER_DIAGNOSTIC_OUTPUT_BUFFER_TOO_SMALL);
  EXPECT_EQ(too_small_result.diagnostic.payload_kind, SCANNER_DIAGNOSTIC_PAYLOAD_SIZE);
  EXPECT_EQ(too_small_result.diagnostic.size.expected, std::uint64_t{required});
  EXPECT_EQ(too_small_result.diagnostic.size.actual, std::uint64_t{1});
  scanner_result_free(&too_small_result);

  options.background_normalization.enabled = 1;
  options.background_normalization.strength = 1.5;
  std::array<std::uint8_t, 12> output_pixels{};
  auto invalid_strength =
    scanner_image_process(&input, &options, &output, output_pixels.data(), output_pixels.size(), &required);
  EXPECT_EQ(invalid_strength.status, SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(invalid_strength.diagnostic.id, SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_STRENGTH_INVALID);
  EXPECT_EQ(invalid_strength.diagnostic.payload_kind, SCANNER_DIAGNOSTIC_PAYLOAD_RANGE);
  EXPECT_EQ(invalid_strength.diagnostic.range.value, 1.5);
  EXPECT_TRUE(invalid_strength.diagnostic.range.bounded != 0);
  scanner_result_free(&invalid_strength);

  options.background_normalization.strength = 1.0;
  options.background_normalization.scale = 2.5;
  auto invalid_scale =
    scanner_image_process(&input, &options, &output, output_pixels.data(), output_pixels.size(), &required);
  EXPECT_EQ(invalid_scale.status, SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(invalid_scale.diagnostic.id, SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_SCALE_INVALID);
  EXPECT_EQ(invalid_scale.diagnostic.payload_kind, SCANNER_DIAGNOSTIC_PAYLOAD_RANGE);
  EXPECT_EQ(invalid_scale.diagnostic.range.value, 2.5);
  scanner_result_free(&invalid_scale);

  options.background_normalization.scale = 1.0;
  options.background_normalization.smoothing = 1.5;
  auto invalid_smoothing =
    scanner_image_process(&input, &options, &output, output_pixels.data(), output_pixels.size(), &required);
  EXPECT_EQ(invalid_smoothing.status, SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(invalid_smoothing.diagnostic.id, SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_SMOOTHING_INVALID);
  EXPECT_EQ(invalid_smoothing.diagnostic.payload_kind, SCANNER_DIAGNOSTIC_PAYLOAD_RANGE);
  EXPECT_EQ(invalid_smoothing.diagnostic.range.value, 1.5);
  scanner_result_free(&invalid_smoothing);

  options.background_normalization.smoothing = 0.55;
  options.background_normalization.ink_protection = -0.1;
  auto invalid_ink_protection =
    scanner_image_process(&input, &options, &output, output_pixels.data(), output_pixels.size(), &required);
  EXPECT_EQ(invalid_ink_protection.status, SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(invalid_ink_protection.diagnostic.id,
            SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_INK_PROTECTION_INVALID);
  EXPECT_EQ(invalid_ink_protection.diagnostic.payload_kind, SCANNER_DIAGNOSTIC_PAYLOAD_RANGE);
  EXPECT_EQ(invalid_ink_protection.diagnostic.range.value, -0.1);
  scanner_result_free(&invalid_ink_protection);

  options.background_normalization.ink_protection = 0.5;
  options.background_normalization.color_tolerance = 1.5;
  auto invalid_color_tolerance =
    scanner_image_process(&input, &options, &output, output_pixels.data(), output_pixels.size(), &required);
  EXPECT_EQ(invalid_color_tolerance.status, SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(invalid_color_tolerance.diagnostic.id,
            SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_COLOR_TOLERANCE_INVALID);
  EXPECT_EQ(invalid_color_tolerance.diagnostic.payload_kind, SCANNER_DIAGNOSTIC_PAYLOAD_RANGE);
  EXPECT_EQ(invalid_color_tolerance.diagnostic.range.value, 1.5);
  scanner_result_free(&invalid_color_tolerance);

  std::uint8_t* allocation = nullptr;
  constexpr auto huge = std::numeric_limits<std::size_t>::max();
  auto allocation_result = scanner_buffer_alloc(huge, &allocation);
  EXPECT_EQ(allocation_result.status, SCANNER_STATUS_OUT_OF_MEMORY);
  EXPECT_EQ(allocation_result.diagnostic.id, SCANNER_DIAGNOSTIC_OUT_OF_MEMORY);
  EXPECT_EQ(allocation, nullptr);
  scanner_result_free(&allocation_result);

  const auto missing_firmware =
    std::filesystem::temp_directory_path() /
    ("v30se_missing_firmware_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  FirmwarePolicy policy;
  const auto firmware_error = scanner::core::load_firmware_file(missing_firmware, policy);
  EXPECT_FALSE(static_cast<bool>(firmware_error));
  if (!firmware_error) {
    auto path_result = scanner::core::make_c_result(firmware_error.error());
    EXPECT_EQ(path_result.status, SCANNER_STATUS_IO);
    EXPECT_EQ(path_result.diagnostic.id, SCANNER_DIAGNOSTIC_FIRMWARE_OPEN_FAILED);
    EXPECT_EQ(path_result.diagnostic.payload_kind, SCANNER_DIAGNOSTIC_PAYLOAD_PATH);
    EXPECT_TRUE(path_result.owned_text != nullptr);
    EXPECT_EQ(path_result.diagnostic.path.length, missing_firmware.string().size());
    EXPECT_EQ(std::string(path_result.diagnostic.path.data, path_result.diagnostic.path.length),
              missing_firmware.string());
    scanner_result_free(&path_result);
    EXPECT_EQ(path_result.owned_text, nullptr);
    EXPECT_EQ(path_result.diagnostic.payload_kind, SCANNER_DIAGNOSTIC_PAYLOAD_NONE);
  }
}

#if SCANNER_HAVE_CLI_COMMON
#if SCANNER_ENABLE_MOCK
[[nodiscard]] auto make_test_cli_services() -> scanner::cli::PlatformServices {
  scanner::cli::PlatformServices services;
  services.transport_backend_available = [](const scanner_transport_backend backend) -> bool {
    scanner_transport_backend_info info{};
    auto result = scanner_transport_backend_get_info(backend, &info);
    const bool available = result.status == SCANNER_STATUS_OK && info.available != 0U;
    scanner_result_free(&result);
    return available;
  };
  services.create_transport =
    [](const scanner_transport_backend backend) -> std::shared_ptr<scanner::core::Transport> {
    return scanner::transport::create_transport(backend);
  };
  return services;
}
#endif

void test_cli_custom_paper_persistence() {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto directory =
    std::filesystem::temp_directory_path() / ("v30se_cli_papers_" + std::to_string(stamp));
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  EXPECT_FALSE(static_cast<bool>(error));

  constexpr double width_inches = 100.0 / 25.4;
  constexpr double height_inches = 200.0 / 25.4;
  const std::vector papers{
    scanner::cli::PaperSpec{
      .id = "custom.exact",
      .name = "Exact Paper",
      .width_inches = width_inches,
      .height_inches = height_inches,
      .source = scanner::cli::PaperSource::custom,
    },
    scanner::cli::PaperSpec{
      .id = "custom.invalid",
      .name = "Invalid Paper",
      .width_inches = 0.1,
      .height_inches = 12.0,
      .source = scanner::cli::PaperSource::custom,
    },
  };
  EXPECT_OK(scanner::cli::save_custom_papers(directory, papers));

  const auto loaded = scanner::cli::load_custom_papers(directory);
  EXPECT_EQ(loaded.size(), std::size_t{1});
  if (!loaded.empty()) {
    EXPECT_EQ(loaded.front().id, std::string("custom.exact"));
    EXPECT_EQ(loaded.front().name, std::string("Exact Paper"));
    EXPECT_EQ(std::bit_cast<std::uint64_t>(loaded.front().width_inches),
              std::bit_cast<std::uint64_t>(width_inches));
    EXPECT_EQ(std::bit_cast<std::uint64_t>(loaded.front().height_inches),
              std::bit_cast<std::uint64_t>(height_inches));
    EXPECT_EQ(loaded.front().source, scanner::cli::PaperSource::custom);
  }

  {
    const auto paper_path = directory / "custom-papers.v30";
    std::ofstream swift_written(paper_path, std::ios::trunc);
    swift_written << "V30Scan-CustomPapers-1\n"
                     "custom.swift\tSwift Paper\t3.937007874015748\t7.874015748031496\n";
  }
  const auto swift_loaded = scanner::cli::load_custom_papers(directory);
  EXPECT_EQ(swift_loaded.size(), std::size_t{1});
  if (!swift_loaded.empty()) {
    EXPECT_EQ(std::bit_cast<std::uint64_t>(swift_loaded.front().width_inches),
              std::bit_cast<std::uint64_t>(width_inches));
    EXPECT_EQ(std::bit_cast<std::uint64_t>(swift_loaded.front().height_inches),
              std::bit_cast<std::uint64_t>(height_inches));
  }

  std::filesystem::remove_all(directory, error);
  EXPECT_FALSE(static_cast<bool>(error));
}

#if SCANNER_ENABLE_MOCK
[[nodiscard]] auto read_recipe_value(const std::filesystem::path& path, const std::string_view key)
  -> std::string {
  std::ifstream input(path);
  std::string line;
  const std::string prefix = std::string(key) + '=';
  while (std::getline(input, line)) {
    if (line.starts_with(prefix)) {
      return line.substr(prefix.size());
    }
  }
  return {};
}

[[nodiscard]] auto parse_exact_double(const std::string_view text, double& value) -> bool {
  if (text.empty()) {
    return false;
  }
  const auto* const begin = std::to_address(text.begin());
  const auto* const end = std::to_address(text.end());
  const auto [ptr, ec] = std::from_chars(begin, end, value);
  return ec == std::errc{} && ptr == end;
}

void test_cli_recipe_persistence_and_diagnostics() {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto directory =
    std::filesystem::temp_directory_path() / ("v30se_cli_recipe_" + std::to_string(stamp));
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  EXPECT_FALSE(static_cast<bool>(error));
  const scanner::cli::PlatformServices services = make_test_cli_services();

  double empty_recipe_value = 0.0;
  EXPECT_FALSE(parse_exact_double({}, empty_recipe_value));
  EXPECT_FALSE(parse_exact_double(" ", empty_recipe_value));

  const auto gamma_recipe = directory / "gamma.v30";
  EXPECT_EQ(scanner::cli::run_cli({"mock-scan",
                                   "--output",
                                   (directory / "gamma.png").string(),
                                   "--width",
                                   "64",
                                   "--height",
                                   "64",
                                   "--processing",
                                   "cpu",
                                   "--gamma",
                                   "0.00001",
                                   "--recipe-save",
                                   gamma_recipe.string()},
                                  services),
            0);
  double persisted_gamma = 0.0;
  EXPECT_TRUE(parse_exact_double(read_recipe_value(gamma_recipe, "gamma"), persisted_gamma));
  EXPECT_EQ(std::bit_cast<std::uint64_t>(persisted_gamma), std::bit_cast<std::uint64_t>(0.00001));
  EXPECT_EQ(scanner::cli::run_cli({"mock-scan",
                                   "--output",
                                   (directory / "gamma_reloaded.png").string(),
                                   "--processing",
                                   "cpu",
                                   "--recipe-load",
                                   gamma_recipe.string()},
                                  services),
            0);

  const auto crop_recipe = directory / "crop.v30";
  EXPECT_EQ(scanner::cli::run_cli({"mock-scan",
                                   "--output",
                                   (directory / "crop.png").string(),
                                   "--width",
                                   "64",
                                   "--height",
                                   "64",
                                   "--processing",
                                   "cpu",
                                   "--crop",
                                   "0,0,0.00001,1",
                                   "--recipe-save",
                                   crop_recipe.string()},
                                  services),
            0);
  double persisted_crop_width = 0.0;
  EXPECT_TRUE(parse_exact_double(read_recipe_value(crop_recipe, "crop.width"), persisted_crop_width));
  EXPECT_EQ(std::bit_cast<std::uint64_t>(persisted_crop_width), std::bit_cast<std::uint64_t>(0.00001));
  EXPECT_EQ(scanner::cli::run_cli({"mock-scan",
                                   "--output",
                                   (directory / "crop_reloaded.png").string(),
                                   "--processing",
                                   "cpu",
                                   "--recipe-load",
                                   crop_recipe.string()},
                                  services),
            0);

  const auto inline_one = directory / "inline_one.v30";
  const auto inline_two = directory / "inline_two.v30";
  EXPECT_EQ(scanner::cli::run_cli({"mock-scan",
                                   "--output",
                                   (directory / "inline_one.png").string(),
                                   "--width",
                                   "64",
                                   "--height",
                                   "64",
                                   "--processing",
                                   "cpu",
                                   "--paper",
                                   "1.001x1.001",
                                   "--recipe-save",
                                   inline_one.string()},
                                  services),
            0);
  EXPECT_EQ(scanner::cli::run_cli({"mock-scan",
                                   "--output",
                                   (directory / "inline_two.png").string(),
                                   "--width",
                                   "64",
                                   "--height",
                                   "64",
                                   "--processing",
                                   "cpu",
                                   "--paper",
                                   "1.002x1.002",
                                   "--recipe-save",
                                   inline_two.string()},
                                  services),
            0);
  const auto inline_one_id = read_recipe_value(inline_one, "scan.paper.id");
  const auto inline_two_id = read_recipe_value(inline_two, "scan.paper.id");
  EXPECT_TRUE(inline_one_id.starts_with("inline."));
  EXPECT_TRUE(inline_two_id.starts_with("inline."));
  EXPECT_TRUE(inline_one_id != inline_two_id);

  std::filesystem::remove_all(directory, error);
  EXPECT_FALSE(static_cast<bool>(error));
}
#endif

auto run_paper_fixture_command(const int argc, char* const* argv) -> int {
  const std::span arguments(argv, static_cast<std::size_t>(argc > 0 ? argc : 0));
  if (arguments.size() < 2) {
    return -1;
  }
  const std::string_view command = arguments.subspan(1, 1).front();
  if (command != "--write-paper-fixture" && command != "--verify-paper-fixture") {
    return -1;
  }
  if (arguments.size() != 3) {
    std::println(stderr, "{} requires a directory argument", command);
    return 2;
  }

  constexpr double width_inches = 100.0 / 25.4;
  constexpr double height_inches = 200.0 / 25.4;
  const std::filesystem::path directory = arguments.subspan(2, 1).front();
  if (command == "--write-paper-fixture") {
    const std::vector papers{
      scanner::cli::PaperSpec{
        .id = "custom.cpp",
        .name = "C++ Paper",
        .width_inches = width_inches,
        .height_inches = height_inches,
        .source = scanner::cli::PaperSource::custom,
      },
    };
    if (const auto saved = scanner::cli::save_custom_papers(directory, papers); !saved) {
      std::println(stderr, "paper fixture write failed: {}", saved.error().message);
      return 1;
    }
    return 0;
  }

  const auto loaded = scanner::cli::load_custom_papers(directory);
  if (loaded.size() != 1) {
    std::println(stderr, "paper fixture read failed: expected 1 entry, got {}", loaded.size());
    return 1;
  }
  if (const auto& paper = loaded.front();
      paper.id != "custom.swift" || paper.name != "Swift Paper" ||
      std::bit_cast<std::uint64_t>(paper.width_inches) != std::bit_cast<std::uint64_t>(width_inches) ||
      std::bit_cast<std::uint64_t>(paper.height_inches) != std::bit_cast<std::uint64_t>(height_inches)) {
    std::println(stderr, "paper fixture read failed: Swift values did not round-trip exactly");
    return 1;
  }
  return 0;
}
#endif

} // namespace

auto main(const int argc, char* const* argv) -> int {
  try {
#if SCANNER_HAVE_CLI_COMMON
    if (const int fixture_result = run_paper_fixture_command(argc, argv); fixture_result >= 0) {
      return fixture_result;
    }
#endif
    test_transport_registry_contract();
    (void)scanner_mock_install_transport_backend();
    test_little_endian_decoders();
    test_boundary_arithmetic_helpers();
    test_background_tile_refinement_contract();
    test_sha256_and_firmware();
    test_scan_options_and_plan();
    test_windows_official_plan_details();
    test_v30se_real_info_block_plan();
    test_mock_end_to_end();
    test_v30se_info_mock_wiring();
    test_image_pipeline();
    test_gpu_image_pipeline();
    test_c_api();
    test_c_api_diagnostics();
#if SCANNER_HAVE_CLI_COMMON
    test_cli_custom_paper_persistence();
#if SCANNER_ENABLE_MOCK
    test_cli_recipe_persistence_and_diagnostics();
#endif
#endif

    if (test_counters().failures == 0) {
      std::println("scanner_tests: all {} checks passed", test_counters().checks);
      return 0;
    }
    std::println(
      stderr, "scanner_tests: {} of {} checks failed", test_counters().failures, test_counters().checks);
    return 1;
  } catch (const std::exception& error) {
    return report_fatal("scanner_tests: fatal exception", error.what());
  } catch (...) {
    return report_fatal("scanner_tests", "fatal unknown exception");
  }
}
