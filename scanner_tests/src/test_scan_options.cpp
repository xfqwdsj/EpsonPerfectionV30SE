#include "scanner/core/types.hpp"
#include "scanner/scanner_diagnostics.h"
#include "test_cases.hpp"
#include "test_support.hpp"

#include "native_profile.hpp"
#include "scanner/core/scan_options.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

using namespace scanner_test;

using scanner::core::BitDepth;
using scanner::core::ColorMode;
using scanner::core::ScanOptions;

// This scenario checks related scan-option and plan branches in sequence.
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
