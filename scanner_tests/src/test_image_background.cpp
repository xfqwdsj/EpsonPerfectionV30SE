#include "scanner/scanner_diagnostics.h"
#include "test_cases.hpp"
#include "test_support.hpp"

#include "scanner/core/image.hpp"
#include "scanner/core/image_pipeline.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

using namespace scanner_test;

using scanner::core::Image;
using scanner::core::PixelFormat;

namespace {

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

} // namespace

// Background normalization uses one synthetic document scene across its contract branches.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_image_background_normalization() {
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
}
