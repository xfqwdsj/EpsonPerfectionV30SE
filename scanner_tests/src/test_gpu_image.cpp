#include "scanner/core/error.hpp"
#include "scanner/core/gpu_backend_support.hpp"
#include "scanner/core/scan_options.hpp"
#include "scanner/core/types.hpp"
#include "scanner/scanner_diagnostics.h"
#include "scanner/scanner_gpu_support.h"
#include "test_cases.hpp"
#include "test_support.hpp"

#include "scanner/core/image.hpp"
#include "scanner/core/image_gpu.hpp"
#include "scanner/core/image_pipeline.hpp"

#include <lcms2.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

using namespace scanner_test;

using scanner::core::ColorMatrix;
using scanner::core::ColorMode;
using scanner::core::Image;
using scanner::core::PipelineOptions;
using scanner::core::PixelFormat;
using scanner::core::ProcessingBackend;

namespace {

struct GpuBackendCase {
  ProcessingBackend backend;
  std::string_view name;
  bool compiled;
};

constexpr std::array gpu_backendCases{
#if SCANNER_GPU_SUPPORTS_METAL
  GpuBackendCase{
    .backend = ProcessingBackend::metal,
    .name = "metal",
    .compiled = SCANNER_HAVE_METAL != 0,
  },
#endif
#if SCANNER_GPU_SUPPORTS_VULKAN
  GpuBackendCase{
    .backend = ProcessingBackend::vulkan,
    .name = "vulkan",
    .compiled = SCANNER_HAVE_VULKAN != 0,
  },
#endif
};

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
                         const std::source_location& location = std::source_location::current()) {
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

// GPU coverage exercises every stage and backend-selection branch in one scenario matrix.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- Full GPU stage/backend matrix.
void run_gpu_image_pipeline(const GpuBackendCase& backend) {
  const ProcessingBackend gpu_backend = backend.backend;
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
  EXPECT_EQ(processing_backend_name(ProcessingBackend::automatic), std::string_view("auto"));
  EXPECT_EQ(processing_backend_name(gpu_backend), backend.name);
  const auto [gpu_compiled, gpu_available] = processing_backend_info(gpu_backend);
  EXPECT_EQ(gpu_compiled, backend.compiled);
  EXPECT_FALSE(gpu_available && !gpu_compiled);
  const auto [automatic_compiled, automatic_available] =
    processing_backend_info(ProcessingBackend::automatic);
  EXPECT_TRUE(!automatic_available || automatic_compiled);
  if (gpu_compiled) {
    EXPECT_TRUE(automatic_compiled);
  }
  if (gpu_available) {
    EXPECT_TRUE(automatic_available);
  }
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
    const auto cpu = apply_image_pipeline(input, options);
    EXPECT_OK(cpu);
    const auto automatic = apply_image_pipeline_with_backend(input, options, ProcessingBackend::automatic);
    EXPECT_OK(automatic);
    if (cpu && automatic) {
      EXPECT_EQ(automatic->backend_used, ProcessingBackend::cpu);
      EXPECT_EQ(compare_images(*cpu, automatic->image).max_difference, std::size_t{0});
    }
    auto const gpu_result = apply_image_pipeline_with_backend(input, options, gpu_backend);
    EXPECT_ERROR(gpu_result, SCANNER_STATUS_NOT_SUPPORTED);
  };

  if (!gpu_available) {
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

  const auto verify_gpu = [&](const Image& input,
                              const PipelineOptions& options,
                              const std::size_t tolerance,
                              const std::string_view label,
                              const std::source_location& location =
                                std::source_location::current()) -> void {
    const auto cpu = apply_image_pipeline(input, options);
    EXPECT_OK(cpu);
    const auto gpu_result = apply_image_pipeline_with_backend(input, options, gpu_backend);
    EXPECT_OK(gpu_result);
    if (cpu && gpu_result) {
      EXPECT_EQ(gpu_result->backend_used, gpu_backend);
      expect_image_parity(*cpu, gpu_result->image, tolerance, label, location);
    }
    const auto automatic = apply_image_pipeline_with_backend(input, options, ProcessingBackend::automatic);
    EXPECT_OK(automatic);
    if (automatic) {
      EXPECT_EQ(automatic->backend_used, gpu_backend);
      if (cpu) {
        expect_image_parity(*cpu, automatic->image, tolerance, label, location);
      }
    }
  };

  verify_gpu(inputs.at(0), calibration, 1, "rgb8 calibration and shading");
  verify_gpu(inputs.at(1), calibration, 1, "rgb16 calibration and shading");
  verify_gpu(inputs.at(2), gray_calibration, 1, "gray8 calibration and shading");
  verify_gpu(inputs.at(3), gray_calibration, 1, "gray16 calibration and shading");

  verify_gpu(inputs.at(0), descreen_only, 1, "rgb8 descreen");
  verify_gpu(inputs.at(0), dust_only, 1, "rgb8 dust removal");

  verify_gpu(inputs.at(0), geometry, 1, "rgb8 fill resize");
  verify_gpu(inputs.at(1), geometry_fit, 1, "rgb16 fit resize");
  verify_gpu(inputs.at(2), geometry_stretch, 1, "gray8 stretch resize");
  verify_gpu(inputs.at(3), cropped_only, 0, "gray16 crop copy");

  verify_gpu(inputs.at(0), color, 4, "rgb8 color and tone");
  verify_gpu(inputs.at(1), color, 16, "rgb16 color and tone");
  verify_gpu(inputs.at(2), gray_color, 4, "gray8 tone and adjustments");
  verify_gpu(inputs.at(3), gray_color, 16, "gray16 tone and adjustments");

  // A 1-LSB float rounding difference before dust removal can cross its threshold and
  // legitimately change the local median blend by up to 16 levels in the combined pipeline.
  verify_gpu(inputs.at(0), enhancements, 16, "rgb8 enhancement filters");
  verify_gpu(inputs.at(1), enhancements, 4, "rgb16 enhancement filters");
  verify_gpu(inputs.at(2), enhancements, 2, "gray8 enhancement filters");
  verify_gpu(inputs.at(3), enhancements, 2, "gray16 enhancement filters");

  verify_gpu(inputs.at(0), background_normalization, 2, "rgb8 background normalization");
  verify_gpu(inputs.at(1), background_normalization, 8, "rgb16 background normalization");
  verify_gpu(inputs.at(2), background_normalization, 2, "gray8 background normalization");
  verify_gpu(inputs.at(3), background_normalization, 8, "gray16 background normalization");
  verify_gpu(inputs.at(0), background_and_auto, 4, "rgb8 background normalization and auto exposure");
  verify_gpu(inputs.at(1), background_and_auto, 16, "rgb16 background normalization and auto exposure");

  verify_gpu(inputs.at(0), sharpen, 4, "rgb8 unsharp");
  verify_gpu(inputs.at(1), sharpen, 16, "rgb16 unsharp");
  verify_gpu(inputs.at(2), sharpen, 4, "gray8 unsharp");
  verify_gpu(inputs.at(3), sharpen, 16, "gray16 unsharp");
  verify_gpu(inputs.at(0), sharpen_k7, 4, "rgb8 unsharp k7");
  verify_gpu(inputs.at(1), sharpen_k7, 16, "rgb16 unsharp k7");
  verify_gpu(inputs.at(2), sharpen_k7, 4, "gray8 unsharp k7");
  verify_gpu(inputs.at(3), sharpen_k7, 16, "gray16 unsharp k7");
  verify_gpu(inputs.at(0), sharpen_generic, 4, "rgb8 unsharp generic kernel");
  verify_gpu(inputs.at(1), sharpen_generic, 16, "rgb16 unsharp generic kernel");

  const auto edge_rgb8 = make_gpu_test_image(1, 1, PixelFormat::rgb8);
  const auto edge_rgb16 = make_gpu_test_image(2, 3, PixelFormat::rgb16);
  const auto edge_gray8 = make_gpu_test_image(1, 4, PixelFormat::gray8);
  const auto edge_gray16 = make_gpu_test_image(4, 1, PixelFormat::gray16);
  verify_gpu(edge_rgb8, enhancements, 16, "1x1 rgb8 enhancement boundaries");
  verify_gpu(edge_rgb16, enhancements, 16, "2x3 rgb16 enhancement boundaries");
  verify_gpu(edge_gray8, enhancements, 4, "1x4 gray8 enhancement boundaries");
  verify_gpu(edge_gray16, enhancements, 16, "4x1 gray16 enhancement boundaries");
  verify_gpu(edge_rgb8, sharpen_k7, 4, "1x1 rgb8 unsharp k7");
  verify_gpu(edge_rgb16, sharpen_k7, 16, "2x3 rgb16 unsharp k7");
  verify_gpu(edge_gray8, sharpen_generic, 4, "1x4 gray8 unsharp generic kernel");
  verify_gpu(edge_gray16, sharpen_generic, 16, "4x1 gray16 unsharp generic kernel");

  verify_gpu(inputs.at(0), grayscale, 0, "rgb8 grayscale");
  verify_gpu(inputs.at(1), grayscale, 0, "rgb16 grayscale");
  verify_gpu(inputs.at(0), ordered_binary, 0, "rgb8 ordered binary");
  verify_gpu(inputs.at(1), ordered_binary, 0, "rgb16 ordered binary");
  verify_gpu(inputs.at(2), floyd_binary, 0, "gray8 Floyd-Steinberg binary");
  verify_gpu(inputs.at(3), floyd_binary, 0, "gray16 Floyd-Steinberg binary");

  auto deterministic_first = apply_image_pipeline_with_backend(inputs.at(1), color, gpu_backend);
  auto deterministic_second = apply_image_pipeline_with_backend(inputs.at(1), color, gpu_backend);
  EXPECT_OK(deterministic_first);
  EXPECT_OK(deterministic_second);
  if (deterministic_first && deterministic_second) {
    expect_image_parity(deterministic_first->image, deterministic_second->image, 0, "GPU determinism");
  }

  PipelineOptions missing_white;
  missing_white.dark_levels = std::vector<std::uint16_t>{0, 0, 0};
  EXPECT_ERROR(apply_image_pipeline_with_backend(inputs.at(0), missing_white, gpu_backend),
               SCANNER_STATUS_INVALID_ARGUMENT);

  auto binary_input = scanner::core::make_image(9, 5, PixelFormat::binary1);
  EXPECT_OK(binary_input);
  if (binary_input) {
    test_at(binary_input->row(0), 0) = make_byte(0xA0);
    EXPECT_ERROR(apply_image_pipeline_with_backend(*binary_input, {}, gpu_backend),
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
    verify_gpu(inputs.at(0), icc, 0, "rgb8 ICC download/apply/upload");
  }
}

void run_gpu_image_large_dispatch(const GpuBackendCase& backend) {
  using scanner::core::apply_image_pipeline;
  using scanner::core::apply_image_pipeline_with_backend;

  const ProcessingBackend gpu_backend = backend.backend;
  const auto [compiled, available] = scanner::core::processing_backend_info(gpu_backend);
  EXPECT_EQ(compiled, backend.compiled);
  EXPECT_TRUE(!available || compiled);
  if (!available) {
    return;
  }

  constexpr std::uint32_t width = 2480U;
  constexpr std::uint32_t height = 3508U;
  const auto input = make_gpu_test_image(width, height, PixelFormat::rgb16);
  if (input.pixels.empty()) {
    return;
  }
  PipelineOptions grayscale;
  grayscale.output_color_mode = ColorMode::grayscale;

  const auto cpu = apply_image_pipeline(input, grayscale);
  EXPECT_OK(cpu);
  const auto gpu = apply_image_pipeline_with_backend(input, grayscale, gpu_backend);
  EXPECT_OK(gpu);
  if (!cpu || !gpu) {
    return;
  }
  EXPECT_EQ(gpu->backend_used, gpu_backend);
  EXPECT_EQ(gpu->image.width, width);
  EXPECT_EQ(gpu->image.height, height);
  EXPECT_EQ(gpu->image.format, PixelFormat::gray16);
  expect_image_parity(*cpu, gpu->image, 0, "A4 300 DPI RGB16 grayscale dispatch");
}

void test_invalid_processing_backend_ids() {
  using scanner::core::AllowedValuesPayload;
  using scanner::core::apply_image_pipeline_with_backend;

  const auto input = make_gpu_test_image(2, 2, PixelFormat::rgb8);
  EXPECT_FALSE(input.pixels.empty());
  constexpr auto expected_ids = scanner::core::supported_processing_backend_ids();
  const auto verify_invalid = [&](const std::uint32_t raw) -> void {
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) -- Intentional invalid ABI value.
    const auto requested = static_cast<ProcessingBackend>(raw);
    auto result = apply_image_pipeline_with_backend(input, {}, requested);
    EXPECT_FALSE(result.has_value());
    if (!result) {
      EXPECT_EQ(result.error().status, SCANNER_STATUS_INVALID_ARGUMENT);
      EXPECT_EQ(result.error().id, SCANNER_DIAGNOSTIC_UNKNOWN_PROCESSING_BACKEND);
      const auto* const payload = std::get_if<AllowedValuesPayload>(&result.error().payload);
      EXPECT_TRUE(payload != nullptr);
      if (payload != nullptr) {
        EXPECT_EQ(payload->value, static_cast<std::int64_t>(raw));
        EXPECT_TRUE(std::ranges::equal(payload->values, expected_ids));
      }
    }
    const auto [compiled, available] = scanner::core::processing_backend_info(requested);
    EXPECT_FALSE(compiled);
    EXPECT_FALSE(available);
  };

  verify_invalid(99U);
#if SCANNER_GPU_SUPPORTS_METAL && !SCANNER_GPU_SUPPORTS_VULKAN
  verify_invalid(3U);
#elif SCANNER_GPU_SUPPORTS_VULKAN && !SCANNER_GPU_SUPPORTS_METAL
  verify_invalid(2U);
#endif
}

} // namespace

void test_gpu_image_pipeline() {
  for (const auto& backend : gpu_backendCases) {
    run_gpu_image_pipeline(backend);
  }
  test_invalid_processing_backend_ids();
}

void test_gpu_image_large_dispatch() {
  for (const auto& backend : gpu_backendCases) {
    run_gpu_image_large_dispatch(backend);
  }
}
