#include "scanner/core/types.hpp"
#include "scanner/scanner_diagnostics.h"
#include "test_cases.hpp"
#include "test_support.hpp"

#include "scanner/core/image.hpp"
#include "scanner/core/image_pipeline.hpp"

#include <cstddef>
#include <cstdint>
#include <utility>

using namespace scanner_test;

using scanner::core::ColorMode;
using scanner::core::PipelineOptions;
using scanner::core::PixelFormat;

void test_image_geometry() {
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
