#include "scanner/core/types.hpp"
#include "scanner/scanner_diagnostics.h"
#include "test_cases.hpp"
#include "test_fixtures.hpp"
#include "test_support.hpp"

#include "scanner/core/image.hpp"
#include "scanner/core/image_pipeline.hpp"
#include "scanner/core/scan_options.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <ios>
#include <limits>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

using namespace scanner_test;

using scanner::core::BitDepth;
using scanner::core::ColorMode;
using scanner::core::Image;
using scanner::core::OutputFormat;
using scanner::core::PixelFormat;
using scanner::core::ScanOptions;

// Encoding and layout cases share generated images and output fixtures.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_image_encoding_and_layout() {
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
}
