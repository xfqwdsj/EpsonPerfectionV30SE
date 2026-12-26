#include "scanner/scanner_diagnostics.h"
#include "test_cases.hpp"
#include "test_support.hpp"

#include "scanner/core/image.hpp"
#include "scanner/core/image_pipeline.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

using namespace scanner_test;

using scanner::core::PixelFormat;

// Enhancement filters share a compact generated-image fixture.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_image_enhancements() {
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
}
