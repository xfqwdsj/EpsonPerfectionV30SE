#include "test_cases.hpp"

#include "scanner/core/error.hpp"
#include "scanner/core/firmware.hpp"
#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "scanner/scanner_transport_support.h"
#include "test_support.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <span>
#include <string>
#include <thread>

using namespace scanner_test;

using scanner::core::FirmwarePolicy;

namespace {

#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
constexpr std::array<std::int64_t, 2U> kAllowedTransportBackendIds{0, 2};
#else
constexpr std::array<std::int64_t, 2U> kAllowedTransportBackendIds{0, 1};
#endif

void expect_invalid_transport_backend(scanner_result result,
                                      const std::int64_t expected_value,
                                      scanner_handle* const handle) {
  EXPECT_EQ(result.status, SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(result.diagnostic.id, SCANNER_DIAGNOSTIC_INVALID_BACKEND_KIND);
  EXPECT_EQ(result.diagnostic.payload_kind, SCANNER_DIAGNOSTIC_PAYLOAD_ALLOWED_VALUES);
  EXPECT_EQ(result.diagnostic.allowed_values.value, expected_value);
  EXPECT_EQ(result.diagnostic.allowed_values.count, kAllowedTransportBackendIds.size());
  EXPECT_TRUE(result.diagnostic.allowed_values.values != nullptr);
  if (result.diagnostic.allowed_values.values != nullptr) {
    const std::span actual{result.diagnostic.allowed_values.values, result.diagnostic.allowed_values.count};
    EXPECT_TRUE(std::ranges::equal(actual, kAllowedTransportBackendIds));
  }
  EXPECT_EQ(handle, nullptr);
  scanner_result_free(&result);
  EXPECT_EQ(result.status, SCANNER_STATUS_OK);
  EXPECT_EQ(result.diagnostic.id, SCANNER_DIAGNOSTIC_NONE);
  EXPECT_EQ(result.diagnostic.payload_kind, SCANNER_DIAGNOSTIC_PAYLOAD_NONE);
  EXPECT_EQ(result.diagnostic.allowed_values.values, nullptr);
  EXPECT_EQ(result.diagnostic.allowed_values.count, std::size_t{0});
  scanner_result_free(&result);
}

} // namespace

void test_c_api_diagnostics() {
  scanner_handle* handle = nullptr;
  expect_invalid_transport_backend(scanner_handle_create(99, nullptr, 0, &handle), 99, handle);
  handle = nullptr;
  constexpr int unsupported_platform_backend = SCANNER_TRANSPORT_SUPPORTS_USBSCAN ? 1 : 2;
  expect_invalid_transport_backend(scanner_handle_create(unsupported_platform_backend, nullptr, 0, &handle),
                                   unsupported_platform_backend,
                                   handle);
  handle = nullptr;
  expect_invalid_transport_backend(scanner_handle_create(-1, nullptr, 0, &handle), -1, handle);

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
