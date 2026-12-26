#include "scanner/core/scan_options.hpp"
#include "scanner/core/types.hpp"
#include "scanner/scanner_diagnostics.h"
#include "test_cases.hpp"
#include "test_support.hpp"

#include "scanner/core/image.hpp"
#include "scanner/core/image_pipeline.hpp"

#include <lcms2.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <utility>
#include <vector>

using namespace scanner_test;

using scanner::core::ColorMatrix;
using scanner::core::ColorMode;
using scanner::core::PipelineOptions;
using scanner::core::PixelFormat;

// Pixel-transform cases share generated images and cover every format in one sequence.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_image_pixel_transforms() {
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

  auto* const srgb_profile = cmsCreate_sRGBProfile();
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
    const auto pipeline_result =
      scanner::core::apply_image_pipeline(std::move(*pipeline_image), pipeline_options);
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
}
