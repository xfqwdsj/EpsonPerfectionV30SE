#include "scanner/core/types.hpp"
#include "test_cases.hpp"
#include "test_support.hpp"

#include "native_profile.hpp"
#include "scanner/core/scan_options.hpp"
#include "scanner/core/v30se_driver.hpp"
#include "scanner/transport/mock_transport.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

using namespace scanner_test;

using scanner::core::BitDepth;
using scanner::core::ColorMode;
using scanner::core::MockScannerOptions;
using scanner::core::MockTransport;
using scanner::core::ScanOptions;
using scanner::core::V30SeDevice;

// Calibration layout cases share synthetic profile streams and one driver fixture.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_image_calibration_layout() {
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
}
