#include "scanner/core/error.hpp"
#include "scanner/core/image.hpp"
#include "scanner/core/image_gpu.hpp"
#include "scanner/core/image_pipeline.hpp"
#include "scanner/core/types.hpp"
#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <print>
#include <string_view>
#include <utility>
#include <variant>

namespace {

constexpr std::int64_t kVkErrorIncompatibleDriver = -9;
constexpr std::uint32_t kTestWidth = 2U;
constexpr std::uint32_t kTestHeight = 2U;
constexpr std::uint32_t kRgb8Channels = 3U;
constexpr std::uint32_t kRgb8RowStride = kTestWidth * kRgb8Channels;
constexpr std::size_t kRgb8Bytes = static_cast<std::size_t>(kRgb8RowStride) * kTestHeight;

class Checks {
public:
  void expect(const bool condition, const std::string_view message) {
    if (!condition) {
      std::println(stderr, "scanner_vulkan_no_icd_regression: {}", message);
      failed_ = true;
    }
  }

  [[nodiscard]] auto failed() const noexcept -> bool { return failed_; }

private:
  bool failed_{false};
};

} // namespace

auto main() -> int {
  try {
    Checks checks;

    const auto [vulkan_compiled, vulkan_available] =
      scanner::core::processing_backend_info(scanner::core::ProcessingBackend::vulkan);
    checks.expect(vulkan_compiled, "Vulkan backend must be compiled in this test target");
    checks.expect(!vulkan_available, "Vulkan backend must be unavailable when no ICD is visible");

    auto image_result = scanner::core::make_image(kTestWidth, kTestHeight, scanner::core::PixelFormat::rgb8);
    checks.expect(image_result.has_value(), "test image allocation must succeed");
    if (!image_result) {
      return 1;
    }
    auto fallback_image = *image_result;
    const scanner::core::PipelineOptions options{};

    const auto explicit_result = scanner::core::apply_image_pipeline_with_backend(
      std::move(*image_result), options, scanner::core::ProcessingBackend::vulkan);
    checks.expect(!explicit_result.has_value(), "explicit Vulkan request must fail when no ICD is visible");
    if (!explicit_result) {
      const auto& [error_status, error_id, error_payload] = explicit_result.error();
      checks.expect(error_status == SCANNER_STATUS_NOT_SUPPORTED,
                    "no-ICD explicit request must report NOT_SUPPORTED");
      checks.expect(error_id == SCANNER_DIAGNOSTIC_GPU_VULKAN_INSTANCE_FAILED,
                    "no-ICD explicit request must retain the instance failure diagnostic");
      const auto* const platform_payload = std::get_if<scanner::core::PlatformErrorPayload>(&error_payload);
      checks.expect(platform_payload != nullptr, "no-ICD explicit request must carry a platform payload");
      if (platform_payload != nullptr) {
        checks.expect(platform_payload->code == kVkErrorIncompatibleDriver,
                      "no-ICD explicit request must retain VK_ERROR_INCOMPATIBLE_DRIVER (-9)");
      }
    }

    auto automatic_result = scanner::core::apply_image_pipeline_with_backend(
      std::move(fallback_image), options, scanner::core::ProcessingBackend::automatic);
    checks.expect(automatic_result.has_value(), "automatic processing must fall back to CPU");
    if (automatic_result) {
      checks.expect(automatic_result->backend_used == scanner::core::ProcessingBackend::cpu,
                    "automatic processing must report CPU when Vulkan has no ICD");
    }

    std::array<std::uint8_t, kRgb8Bytes> input_pixels{
      10,
      20,
      30,
      40,
      50,
      60,
      70,
      80,
      90,
      100,
      110,
      120,
    };
    scanner_image_view input_view{};
    input_view.width = kTestWidth;
    input_view.height = kTestHeight;
    input_view.bit_depth = 8U;
    input_view.channels = kRgb8Channels;
    input_view.row_stride = kRgb8RowStride;
    input_view.pixel_format[0] = SCANNER_PIXEL_FORMAT_RGB8;
    input_view.pixels = input_pixels.data();
    input_view.pixels_size = input_pixels.size();

    scanner_postprocess_options c_options{};
    scanner_result options_result = scanner_postprocess_options_default(&c_options);
    checks.expect(options_result.status == SCANNER_STATUS_OK, "C ABI default postprocess options must load");
    scanner_result_free(&options_result);

    int c_api_available = -1;
    scanner_result c_api_availability =
      scanner_image_processing_backend_available(SCANNER_PROCESSING_BACKEND_VULKAN, &c_api_available);
    checks.expect(c_api_availability.status == SCANNER_STATUS_OK,
                  "C ABI Vulkan availability query must succeed");
    checks.expect(c_api_available == 0,
                  "C ABI Vulkan availability query must report unavailable without an ICD");
    scanner_result_free(&c_api_availability);

    std::array<std::uint8_t, kRgb8Bytes> output_pixels{};
    scanner_image_view output_view{};
    std::size_t required_size = 0;
    scanner_processing_backend used_backend = SCANNER_PROCESSING_BACKEND_CPU;
    scanner_result explicit_vulkan_result =
      scanner_image_process_with_backend(&input_view,
                                         &c_options,
                                         &output_view,
                                         output_pixels.data(),
                                         output_pixels.size(),
                                         &required_size,
                                         SCANNER_PROCESSING_BACKEND_VULKAN,
                                         &used_backend);
    checks.expect(explicit_vulkan_result.status == SCANNER_STATUS_NOT_SUPPORTED,
                  "C ABI no-ICD explicit request must report NOT_SUPPORTED");
    checks.expect(explicit_vulkan_result.diagnostic.id == SCANNER_DIAGNOSTIC_GPU_VULKAN_INSTANCE_FAILED,
                  "C ABI no-ICD explicit request must retain the instance failure diagnostic");
    checks.expect(explicit_vulkan_result.diagnostic.payload_kind == SCANNER_DIAGNOSTIC_PAYLOAD_PLATFORM,
                  "C ABI no-ICD explicit request must carry a platform payload");
    checks.expect(explicit_vulkan_result.diagnostic.platform.code == kVkErrorIncompatibleDriver,
                  "C ABI no-ICD explicit request must retain VK_ERROR_INCOMPATIBLE_DRIVER (-9)");
    checks.expect(used_backend == SCANNER_PROCESSING_BACKEND_AUTO,
                  "C ABI explicit request must leave the used backend as AUTO on failure");
    scanner_result_free(&explicit_vulkan_result);

    std::array<std::uint8_t, kRgb8Bytes> automatic_pixels{};
    scanner_image_view automatic_view{};
    required_size = 0;
    used_backend = SCANNER_PROCESSING_BACKEND_AUTO;
    scanner_result automatic_c_result = scanner_image_process_with_backend(&input_view,
                                                                           &c_options,
                                                                           &automatic_view,
                                                                           automatic_pixels.data(),
                                                                           automatic_pixels.size(),
                                                                           &required_size,
                                                                           SCANNER_PROCESSING_BACKEND_AUTO,
                                                                           &used_backend);
    checks.expect(automatic_c_result.status == SCANNER_STATUS_OK,
                  "C ABI automatic processing must fall back to CPU without an ICD");
    checks.expect(used_backend == SCANNER_PROCESSING_BACKEND_CPU,
                  "C ABI automatic processing must report CPU without an ICD");
    checks.expect(automatic_view.width == kTestWidth && automatic_view.height == kTestHeight,
                  "C ABI automatic CPU fallback must produce the requested output shape");
    checks.expect(required_size == automatic_pixels.size(),
                  "C ABI automatic CPU fallback must report the required byte count");
    scanner_result_free(&automatic_c_result);

    return checks.failed() ? 1 : 0;
  } catch (...) {
    return 1;
  }
}
