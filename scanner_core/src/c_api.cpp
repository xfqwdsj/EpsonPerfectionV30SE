#include "scanner/core/detail/numeric.hpp"
#include "scanner/core/transport.hpp"
#include "scanner/scanner_c_api.h"

#include "scanner/core/backend_registry.hpp"
#include "scanner/core/configuration_defaults.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/gpu_backend_support.hpp"
#include "scanner/core/image.hpp"
#include "scanner/core/image_gpu.hpp"
#include "scanner/core/image_pipeline.hpp"
#include "scanner/core/scan_options.hpp"
#include "scanner/core/transport_backend_support.hpp"
#include "scanner/core/transport_policy.hpp"
#include "scanner/core/types.hpp"
#include "scanner/core/v30se_driver.hpp"
#include "scanner/scanner_diagnostics.h"
#include "scanner/scanner_gpu_support.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <filesystem>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

using scanner::core::make_allowed_values_error;
using scanner::core::make_c_error;
using scanner::core::make_c_result;
using scanner::core::make_c_success;
using scanner::core::make_error;
using scanner::core::make_image_error;
using scanner::core::make_range_error;
using scanner::core::make_scan_geometry_error;
using scanner::core::make_size_error;

void copy_c_string(const std::span<char> destination, const std::string_view source) noexcept {
  if (destination.empty()) {
    return;
  }
  const auto length = std::min(source.size(), destination.size() - 1U);
  if (length != 0U) {
    std::memcpy(destination.data(), source.data(), length);
  }
  scanner::core::detail::precondition_at(destination, length) = '\0';
}

template <typename Fn> auto guarded(Fn&& fn) noexcept -> scanner_result {
  try {
    return std::forward<Fn>(fn)();
  } catch (const std::bad_alloc&) {
    return make_c_error(SCANNER_STATUS_OUT_OF_MEMORY, SCANNER_DIAGNOSTIC_OUT_OF_MEMORY);
  } catch (...) {
    return make_c_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_UNEXPECTED_EXCEPTION);
  }
}

template <typename Enum>
[[nodiscard]] auto raw_enum_storage(const Enum& value) noexcept -> std::underlying_type_t<Enum> {
  using Underlying = std::underlying_type_t<Enum>;
  static_assert(std::is_trivially_copyable_v<Enum>);
  static_assert(sizeof(Enum) == sizeof(Underlying));
  Underlying raw{};
  std::memcpy(&raw, &value, sizeof(raw));
  return raw;
}

[[nodiscard]] auto to_scan_options(const scanner_scan_options& input)
  -> scanner::core::Result<scanner::core::ScanOptions> {
  scanner::core::ScanOptions options;
  if (const auto raw_color_mode = raw_enum_storage(input.color_mode);
      raw_color_mode == std::to_underlying(SCANNER_COLOR_RGB)) {
    options.mode = scanner::core::ColorMode::rgb;
  } else if (raw_color_mode == std::to_underlying(SCANNER_COLOR_GRAYSCALE)) {
    options.mode = scanner::core::ColorMode::grayscale;
  } else if (raw_color_mode == std::to_underlying(SCANNER_COLOR_BINARY)) {
    options.mode = scanner::core::ColorMode::binary;
  } else {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_UNKNOWN_COLOR_MODE,
                                            static_cast<double>(raw_color_mode)));
  }
  if (input.bit_depth == scanner::core::detail::kEightBitDepth) {
    options.bit_depth = scanner::core::BitDepth::eight;
  } else if (input.bit_depth == scanner::core::detail::kSixteenBitDepth) {
    options.bit_depth = scanner::core::BitDepth::sixteen;
  } else {
    return std::unexpected(make_range_error(
      SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_INVALID_BIT_DEPTH, input.bit_depth));
  }
  if (input.x_dpi == 0 || input.x_dpi > std::numeric_limits<std::uint16_t>::max() || input.y_dpi == 0 ||
      input.y_dpi > std::numeric_limits<std::uint16_t>::max()) {
    return std::unexpected(make_scan_geometry_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                                    SCANNER_DIAGNOSTIC_DPI_OUT_OF_RANGE,
                                                    input.x_dpi,
                                                    input.y_dpi,
                                                    input.left,
                                                    input.top,
                                                    input.width,
                                                    input.height));
  }
  if (input.block_lines == 0 || input.block_lines > std::numeric_limits<std::uint8_t>::max()) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_INVALID_BLOCK_LINES,
                                            input.block_lines,
                                            1.0,
                                            scanner::core::detail::kU8MaxReal,
                                            true));
  }
  options.x_dpi = static_cast<std::uint16_t>(input.x_dpi);
  options.y_dpi = static_cast<std::uint16_t>(input.y_dpi);
  options.left = input.left;
  options.top = input.top;
  options.width = input.width;
  options.height = input.height;
  options.block_lines = static_cast<std::uint8_t>(input.block_lines);
  if (input.flags != 0U) {
    return std::unexpected(
      make_range_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_UNKNOWN_SCAN_FLAGS, input.flags));
  }
  return options;
}

[[nodiscard]] auto required_pixel_bytes(const scanner_scan_options& input)
  -> scanner::core::Result<std::size_t> {
  auto options_result = to_scan_options(input);
  if (!options_result) {
    return std::unexpected(options_result.error());
  }
  if (auto valid = scanner::core::validate_scan_options(*options_result); !valid) {
    return std::unexpected(valid.error());
  }
  const auto format = scanner::core::pixel_format_for(*options_result);
  const std::size_t row_bytes =
    format == scanner::core::PixelFormat::binary1
      ? (static_cast<std::size_t>(input.width) + 7U) / 8U
      : static_cast<std::size_t>(input.width) * scanner::core::bytes_per_pixel(format);
  if (row_bytes > std::numeric_limits<std::size_t>::max() / input.height) {
    return std::unexpected(make_image_error(
      SCANNER_STATUS_IMAGE, SCANNER_DIAGNOSTIC_IMAGE_SIZE_OVERFLOW, input.width, input.height, 0, 0));
  }
  return row_bytes * input.height;
}

void fill_image_view(const scanner::core::Image& image,
                     const uint8_t* pixels,
                     const std::size_t pixels_size,
                     scanner_image_view* view) {
  view->width = image.width;
  view->height = image.height;
  view->channels = scanner::core::channels(image.format);
  view->row_stride = static_cast<uint32_t>(image.stride());
  switch (image.format) {
  case scanner::core::PixelFormat::gray8:
  case scanner::core::PixelFormat::rgb8:
    view->bit_depth = scanner::core::detail::kEightBitDepth;
    break;
  case scanner::core::PixelFormat::gray16:
  case scanner::core::PixelFormat::rgb16:
    view->bit_depth = scanner::core::detail::kSixteenBitDepth;
    break;
  case scanner::core::PixelFormat::binary1:
    view->bit_depth = 1;
    break;
  }
  view->pixel_format[0] = std::to_underlying(image.format);
  view->pixel_format[1] = 0;
  view->pixels = pixels;
  view->pixels_size = pixels_size;
}

[[nodiscard]] constexpr auto to_c_tone(const scanner::core::defaults::ToneDefaults& tone) noexcept
  -> scanner_channel_tone {
  return scanner_channel_tone{
    .shadow_input = tone.shadow_input,
    .highlight_input = tone.highlight_input,
    .shadow_output = tone.shadow_output,
    .highlight_output = tone.highlight_output,
    .gamma = tone.gamma,
  };
}

[[nodiscard]] constexpr auto color_mode_to_c(const scanner::core::ColorMode mode) noexcept
  -> scanner_color_mode {
  using scanner::core::ColorMode;
  switch (mode) {
  case ColorMode::rgb:
    return SCANNER_COLOR_RGB;
  case ColorMode::grayscale:
    return SCANNER_COLOR_GRAYSCALE;
  case ColorMode::binary:
    return SCANNER_COLOR_BINARY;
  }
  return SCANNER_COLOR_RGB;
}

[[nodiscard]] constexpr auto output_color_mode_to_c(const scanner::core::ColorMode mode) noexcept
  -> scanner_output_color_mode {
  using scanner::core::ColorMode;
  switch (mode) {
  case ColorMode::rgb:
    return SCANNER_OUTPUT_COLOR_RGB;
  case ColorMode::grayscale:
    return SCANNER_OUTPUT_COLOR_GRAYSCALE;
  case ColorMode::binary:
    return SCANNER_OUTPUT_COLOR_BINARY;
  }
  return SCANNER_OUTPUT_COLOR_RGB;
}

[[nodiscard]] constexpr auto scale_mode_to_c(const scanner::core::ScaleMode mode) noexcept
  -> scanner_scale_mode {
  using scanner::core::ScaleMode;
  switch (mode) {
  case ScaleMode::none:
    return SCANNER_SCALE_NONE;
  case ScaleMode::fit:
    return SCANNER_SCALE_FIT;
  case ScaleMode::fill:
    return SCANNER_SCALE_FILL;
  case ScaleMode::stretch:
    return SCANNER_SCALE_STRETCH;
  }
  return SCANNER_SCALE_NONE;
}

[[nodiscard]] constexpr auto output_target_to_c(const scanner::core::OutputTarget target) noexcept
  -> scanner_output_target {
  using scanner::core::OutputTarget;
  switch (target) {
  case OutputTarget::source:
    return SCANNER_OUTPUT_TARGET_SOURCE;
  case OutputTarget::paper:
    return SCANNER_OUTPUT_TARGET_PAPER;
  case OutputTarget::custom_pixels:
    return SCANNER_OUTPUT_TARGET_CUSTOM_PIXELS;
  }
  return SCANNER_OUTPUT_TARGET_SOURCE;
}

[[nodiscard]] constexpr auto processing_backend_to_c(const scanner::core::ProcessingBackend backend) noexcept
  -> scanner_processing_backend {
  using scanner::core::ProcessingBackend;
  switch (backend) {
  case ProcessingBackend::automatic:
    return SCANNER_PROCESSING_BACKEND_AUTO;
  case ProcessingBackend::cpu:
    return SCANNER_PROCESSING_BACKEND_CPU;
#if SCANNER_GPU_SUPPORTS_METAL
  case ProcessingBackend::metal:
    return SCANNER_PROCESSING_BACKEND_METAL;
#endif
#if SCANNER_GPU_SUPPORTS_VULKAN
  case ProcessingBackend::vulkan:
    return SCANNER_PROCESSING_BACKEND_VULKAN;
#endif
  }
  return SCANNER_PROCESSING_BACKEND_AUTO;
}

[[nodiscard]] auto to_c_paper_defaults(const scanner::core::defaults::PaperDefaults& paper) noexcept
  -> scanner_paper_defaults {
  scanner_paper_defaults out{};
  copy_c_string(std::span(out.id), paper.id);
  copy_c_string(std::span(out.name), paper.name);
  out.width_inches = scanner::core::defaults::paper_mm_tenths_to_inches(paper.width_mm_tenths);
  out.height_inches = scanner::core::defaults::paper_mm_tenths_to_inches(paper.height_mm_tenths);
  return out;
}

[[nodiscard]] auto make_builtin_papers()
  -> std::array<scanner_paper_defaults, scanner::core::defaults::kBuiltinPapers.size()> {
  std::array<scanner_paper_defaults, scanner::core::defaults::kBuiltinPapers.size()> result{};
  for (std::size_t i = 0; i < result.size(); ++i) {
    result.at(i) = to_c_paper_defaults(scanner::core::defaults::kBuiltinPapers.at(i));
  }
  return result;
}

void fill_postprocess_defaults(scanner_postprocess_options* out) noexcept {
  using scanner::core::defaults::kPostprocessDefaults;
  std::memset(out, 0, sizeof(*out));
  constexpr const auto& d = kPostprocessDefaults;
  out->calibration_enabled = d.calibration_enabled ? 1U : 0U;
  out->calibration_strength = d.calibration_strength;
  out->crop_enabled = d.crop_enabled ? 1U : 0U;
  out->crop_left = d.crop_left;
  out->crop_top = d.crop_top;
  out->crop_width = d.crop_width;
  out->crop_height = d.crop_height;
  out->output_width = d.output_width;
  out->output_height = d.output_height;
  out->scale_mode = scale_mode_to_c(d.scale_mode);
  out->output_color_mode = SCANNER_OUTPUT_COLOR_PRESERVE;
  out->ordered_dither = d.ordered_dither ? 1U : 0U;
  out->gamma = d.gamma;
  out->tone_r = to_c_tone(std::get<0>(d.tone));
  out->tone_g = to_c_tone(std::get<1>(d.tone));
  out->tone_b = to_c_tone(std::get<2>(d.tone));
  out->brightness = d.brightness;
  out->contrast = d.contrast;
  out->saturation = d.saturation;
  out->color_balance_r = std::get<0>(d.color_balance);
  out->color_balance_g = std::get<1>(d.color_balance);
  out->color_balance_b = std::get<2>(d.color_balance);
  out->descreen = d.descreen;
  out->dust_removal = d.dust_removal;
  out->backlight_correction = d.backlight_correction;
  out->grain_reduction = d.grain_reduction;
  out->color_restoration = d.color_restoration;
  out->auto_exposure = d.auto_exposure;
  out->ade = d.ade;
  out->unsharp_amount = d.unsharp_amount;
  out->unsharp_radius = d.unsharp_radius;
  out->icc_rendering_intent = d.icc_rendering_intent;
  out->background_normalization.enabled = d.background_normalization_enabled ? 1U : 0U;
  out->background_normalization.strength = d.background_normalization_strength;
  out->background_normalization.scale = d.background_normalization_scale;
  out->background_normalization.smoothing = d.background_normalization_smoothing;
  out->background_normalization.ink_protection = d.background_normalization_ink_protection;
  out->background_normalization.color_tolerance = d.background_normalization_color_tolerance;
}

[[nodiscard]] auto make_product_defaults() noexcept -> scanner_defaults {
  const auto& [color_mode, bit_depth, dpi, paper, width, height, left, top, block_lines] =
    scanner::core::defaults::kScanDefaults;
  constexpr const auto& postprocess = scanner::core::defaults::kPostprocessDefaults;
  scanner_defaults out{};
  out.scan.color_mode = color_mode_to_c(color_mode);
  out.scan.bit_depth = static_cast<std::uint32_t>(std::to_underlying(bit_depth));
  out.scan.x_dpi = dpi;
  out.scan.y_dpi = dpi;
  out.scan.left = left;
  out.scan.top = top;
  out.scan.width = width;
  out.scan.height = height;
  out.scan.block_lines = block_lines;
  out.scan.flags = SCANNER_SCAN_FLAG_NONE;
  fill_postprocess_defaults(&out.postprocess);
  out.postprocess.output_color_mode = output_color_mode_to_c(postprocess.output_color_mode);
  out.scan_paper = to_c_paper_defaults(paper);
  out.target_paper = to_c_paper_defaults(postprocess.target_paper);
  out.output_target = output_target_to_c(postprocess.output_target);
  out.custom_output_width = postprocess.custom_output_width;
  out.custom_output_height = postprocess.custom_output_height;
  out.processing_backend = processing_backend_to_c(scanner::core::defaults::kProcessingBackend);
  out.transport_backend = scanner::core::default_transport_backend();
  out.remember_history = scanner::core::defaults::kRememberHistory ? 1U : 0U;
  return out;
}

[[nodiscard]] auto pixel_format_from_view(const scanner_image_view& view, const bool require_pixels)
  -> scanner::core::Result<scanner::core::PixelFormat> {
  using scanner::core::make_error;
  using scanner::core::PixelFormat;
  const auto raw_format = view.pixel_format[0];
  if (view.pixel_format[1] != 0 || raw_format > std::to_underlying(PixelFormat::binary1)) {
    return std::unexpected(
      make_range_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_INVALID_PIXEL_FORMAT, raw_format));
  }
  const auto format = static_cast<PixelFormat>(raw_format);
  if (view.width == 0 || view.height == 0) {
    return std::unexpected(make_image_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_INVALID_IMAGE_DIMENSIONS,
                                            view.width,
                                            view.height,
                                            view.channels,
                                            view.bit_depth));
  }
  if (const auto expected_channels = scanner::core::channels(format); view.channels != expected_channels) {
    return std::unexpected(make_image_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_IMAGE_CHANNELS_MISMATCH,
                                            view.width,
                                            view.height,
                                            view.channels,
                                            view.bit_depth));
  }
  if (const auto expected_depth = scanner::core::bit_depth(format); view.bit_depth != expected_depth) {
    return std::unexpected(make_image_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_IMAGE_BIT_DEPTH_MISMATCH,
                                            view.width,
                                            view.height,
                                            view.channels,
                                            view.bit_depth));
  }
  const auto natural_stride =
    format == PixelFormat::binary1
      ? (static_cast<std::size_t>(view.width) + 7U) / 8U
      : static_cast<std::size_t>(view.width) * scanner::core::bytes_per_pixel(format);
  if (view.row_stride < natural_stride) {
    return std::unexpected(make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                           SCANNER_DIAGNOSTIC_IMAGE_ROW_STRIDE_TOO_SMALL,
                                           natural_stride,
                                           view.row_stride));
  }
  if (static_cast<std::size_t>(view.row_stride) >
      std::numeric_limits<std::size_t>::max() / static_cast<std::size_t>(view.height)) {
    return std::unexpected(make_image_error(SCANNER_STATUS_IMAGE,
                                            SCANNER_DIAGNOSTIC_IMAGE_SIZE_OVERFLOW,
                                            view.width,
                                            view.height,
                                            view.channels,
                                            view.bit_depth));
  }
  if (require_pixels) {
    if (view.pixels == nullptr) {
      return std::unexpected(make_image_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                              SCANNER_DIAGNOSTIC_IMAGE_PIXELS_NULL,
                                              view.width,
                                              view.height,
                                              view.channels,
                                              view.bit_depth));
    }
    if (view.pixels_size < static_cast<std::size_t>(view.row_stride) * view.height) {
      return std::unexpected(make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                             SCANNER_DIAGNOSTIC_IMAGE_BUFFER_TOO_SMALL,
                                             static_cast<std::size_t>(view.row_stride) * view.height,
                                             view.pixels_size));
    }
  }
  return format;
}

[[nodiscard]] auto image_from_view(const scanner_image_view& view)
  -> scanner::core::Result<scanner::core::Image> {
  auto format_result = pixel_format_from_view(view, true);
  if (!format_result) {
    return std::unexpected(format_result.error());
  }
  auto image = scanner::core::make_image(view.width, view.height, *format_result);
  if (!image) {
    return std::unexpected(image.error());
  }
  const auto natural_stride = image->stride();
  const std::span pixels(view.pixels, static_cast<std::size_t>(view.height) * view.row_stride);
  for (std::uint32_t y = 0; y < view.height; ++y) {
    const auto source = pixels.subspan(static_cast<std::size_t>(y) * view.row_stride, natural_stride);
    std::memcpy(image->row(y).data(), source.data(), natural_stride);
  }
  return std::move(*image);
}

void fill_image_view_shape(const scanner::core::ImageSize size,
                           const scanner::core::PixelFormat format,
                           scanner_image_view* view) noexcept {
  std::memset(view, 0, sizeof(*view));
  view->width = size.width;
  view->height = size.height;
  view->channels = scanner::core::channels(format);
  const auto row_bytes = format == scanner::core::PixelFormat::binary1
                           ? (static_cast<std::size_t>(size.width) + 7U) / 8U
                           : static_cast<std::size_t>(size.width) * scanner::core::bytes_per_pixel(format);
  view->row_stride = static_cast<std::uint32_t>(row_bytes);
  switch (format) {
  case scanner::core::PixelFormat::gray8:
  case scanner::core::PixelFormat::rgb8:
    view->bit_depth = scanner::core::detail::kEightBitDepth;
    break;
  case scanner::core::PixelFormat::gray16:
  case scanner::core::PixelFormat::rgb16:
    view->bit_depth = scanner::core::detail::kSixteenBitDepth;
    break;
  case scanner::core::PixelFormat::binary1:
    view->bit_depth = 1;
    break;
  }
  view->pixel_format[0] = std::to_underlying(format);
  view->pixel_format[1] = 0;
  view->pixels = nullptr;
  view->pixels_size = 0;
}

[[nodiscard]] constexpr auto to_core_tone(const scanner_channel_tone& tone) noexcept
  -> scanner::core::ChannelTone {
  return scanner::core::ChannelTone{
    .shadow_input = tone.shadow_input,
    .highlight_input = tone.highlight_input,
    .shadow_output = tone.shadow_output,
    .highlight_output = tone.highlight_output,
    .gamma = tone.gamma,
  };
}

[[nodiscard]] auto pipeline_options_from_c(const scanner_postprocess_options& input)
  -> scanner::core::Result<scanner::core::PipelineOptions> {
  using scanner::core::ColorMode;
  using scanner::core::GeometryOptions;
  using scanner::core::make_error;
  using scanner::core::PipelineOptions;
  using scanner::core::ScaleMode;
  using scanner::core::ShadingMap;

  PipelineOptions options;
  options.calibration_enabled = input.calibration_enabled != 0;
  options.calibration_strength = input.calibration_strength;
  if (input.shading_dark != nullptr || input.shading_gain != nullptr) {
    if (input.shading_dark == nullptr || input.shading_gain == nullptr || input.shading_width == 0 ||
        (input.shading_channels != 1 && input.shading_channels != 3)) {
      return std::unexpected(
        make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_SHADING_PARAMETERS_INCONSISTENT));
    }
    const auto sample_count =
      static_cast<std::size_t>(input.shading_width) * static_cast<std::size_t>(input.shading_channels);
    if (sample_count > std::numeric_limits<std::size_t>::max() / sizeof(double)) {
      return std::unexpected(make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                             SCANNER_DIAGNOSTIC_SHADING_SIZE_OVERFLOW,
                                             std::numeric_limits<std::size_t>::max() / sizeof(double),
                                             sample_count));
    }
    ShadingMap map;
    map.width = input.shading_width;
    map.channels = input.shading_channels;
    const std::span dark_samples(input.shading_dark, sample_count);
    const std::span gain_samples(input.shading_gain, sample_count);
    map.dark.assign(dark_samples.begin(), dark_samples.end());
    map.gain.assign(gain_samples.begin(), gain_samples.end());
    options.shading_map = std::move(map);
  } else if (input.shading_width != 0 || input.shading_channels != 0) {
    return std::unexpected(
      make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_SHADING_ARRAYS_REQUIRED));
  }

  if (input.crop_enabled != 0) {
    options.geometry.crop = scanner::core::NormalizedCrop{
      .left = input.crop_left,
      .top = input.crop_top,
      .width = input.crop_width,
      .height = input.crop_height,
    };
  }
  options.geometry.output_width = input.output_width;
  options.geometry.output_height = input.output_height;
  if (input.scale_mode > std::to_underlying(ScaleMode::stretch)) {
    return std::unexpected(make_range_error(
      SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_UNKNOWN_SCALE_MODE, input.scale_mode));
  }
  options.geometry.scale_mode = static_cast<ScaleMode>(input.scale_mode);

  switch (input.output_color_mode) {
  case SCANNER_OUTPUT_COLOR_PRESERVE:
    options.output_color_mode.reset();
    break;
  case SCANNER_OUTPUT_COLOR_RGB:
    options.output_color_mode = ColorMode::rgb;
    break;
  case SCANNER_OUTPUT_COLOR_GRAYSCALE:
    options.output_color_mode = ColorMode::grayscale;
    break;
  case SCANNER_OUTPUT_COLOR_BINARY:
    options.output_color_mode = ColorMode::binary;
    break;
  default:
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_UNKNOWN_OUTPUT_COLOR_MODE,
                                            input.output_color_mode));
  }
  options.ordered_dither = input.ordered_dither != 0;
  options.gamma = input.gamma;
  options.tone = {to_core_tone(input.tone_r), to_core_tone(input.tone_g), to_core_tone(input.tone_b)};
  options.color_adjustments = scanner::core::ColorAdjustments{
    .brightness = input.brightness,
    .contrast = input.contrast,
    .saturation = input.saturation,
    .color_balance = {input.color_balance_r, input.color_balance_g, input.color_balance_b},
  };
  options.enhancement = scanner::core::EnhancementOptions{
    .background_normalization =
      scanner::core::BackgroundNormalizationOptions{
        .enabled = input.background_normalization.enabled != 0,
        .strength = input.background_normalization.strength,
        .scale = input.background_normalization.scale,
        .smoothing = input.background_normalization.smoothing,
        .ink_protection = input.background_normalization.ink_protection,
        .color_tolerance = input.background_normalization.color_tolerance,
      },
    .descreen = input.descreen,
    .dust_removal = input.dust_removal,
    .backlight_correction = input.backlight_correction,
    .grain_reduction = input.grain_reduction,
    .color_restoration = input.color_restoration,
    .auto_exposure = input.auto_exposure,
    .ade = input.ade,
  };
  options.unsharp_amount = input.unsharp_amount;
  options.unsharp_radius = input.unsharp_radius;
  if (input.icc_profile_size > 0) {
    if (input.icc_profile == nullptr) {
      return std::unexpected(
        make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_ICC_PROFILE_POINTER_REQUIRED));
    }
    const std::span icc(input.icc_profile, input.icc_profile_size);
    const auto bytes = std::as_bytes(icc);
    options.icc_profile.assign(bytes.begin(), bytes.end());
  }
  options.icc_rendering_intent = input.icc_rendering_intent;
  return options;
}

[[nodiscard]] auto postprocess_output_format(const scanner::core::PixelFormat input_format,
                                             const std::uint32_t output_color_mode)
  -> scanner::core::Result<scanner::core::PixelFormat> {
  using scanner::core::PixelFormat;
  switch (output_color_mode) {
  case SCANNER_OUTPUT_COLOR_PRESERVE:
    return input_format;
  case SCANNER_OUTPUT_COLOR_RGB:
    if (input_format == PixelFormat::rgb8 || input_format == PixelFormat::rgb16) {
      return input_format;
    }
    return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                            SCANNER_DIAGNOSTIC_RGB_OUTPUT_REQUIRES_RGB,
                                            0,
                                            0,
                                            0,
                                            std::to_underlying(input_format)));
  case SCANNER_OUTPUT_COLOR_GRAYSCALE:
    if (input_format == PixelFormat::gray8 || input_format == PixelFormat::gray16) {
      return input_format;
    }
    if (input_format == PixelFormat::rgb8) {
      return PixelFormat::gray8;
    }
    if (input_format == PixelFormat::rgb16) {
      return PixelFormat::gray16;
    }
    return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                            SCANNER_DIAGNOSTIC_GRAYSCALE_OUTPUT_REQUIRES_RGB_OR_GRAY,
                                            0,
                                            0,
                                            0,
                                            std::to_underlying(input_format)));
  case SCANNER_OUTPUT_COLOR_BINARY:
    return PixelFormat::binary1;
  default:
    return std::unexpected(make_range_error(
      SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_UNKNOWN_OUTPUT_COLOR_MODE, output_color_mode));
  }
}

[[nodiscard]] auto
processing_backend_from_c(const std::underlying_type_t<scanner_processing_backend> raw_backend)
  -> scanner::core::Result<scanner::core::ProcessingBackend> {
  if (const auto backend = scanner::core::supported_processing_backend_from_id(raw_backend)) {
    return *backend;
  }
  return std::unexpected(make_allowed_values_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                                   SCANNER_DIAGNOSTIC_UNKNOWN_PROCESSING_BACKEND,
                                                   static_cast<std::int64_t>(raw_backend),
                                                   scanner::core::supported_processing_backend_ids()));
}

[[nodiscard]] auto run_image_process(const scanner_image_view* input,
                                     const scanner_postprocess_options* options,
                                     scanner_image_view* out_image,
                                     uint8_t* pixels,
                                     const std::size_t pixels_capacity,
                                     size_t* out_required_size,
                                     const scanner::core::ProcessingBackend requested_backend,
                                     scanner::core::ProcessingBackend* used_backend) -> scanner_result {
  if (input == nullptr || options == nullptr || out_image == nullptr || out_required_size == nullptr) {
    return make_c_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_NULL_POINTER);
  }
  std::memset(out_image, 0, sizeof(*out_image));
  *out_required_size = 0;

  auto input_format = pixel_format_from_view(*input, true);
  if (!input_format) {
    return make_c_result(input_format.error());
  }
  auto pipeline_options = pipeline_options_from_c(*options);
  if (!pipeline_options) {
    return make_c_result(pipeline_options.error());
  }
  auto output_size =
    scanner::core::pipeline_output_size(input->width, input->height, pipeline_options->geometry);
  if (!output_size) {
    return make_c_result(output_size.error());
  }
  auto output_format = postprocess_output_format(*input_format, options->output_color_mode);
  if (!output_format) {
    return make_c_result(output_format.error());
  }
  const auto natural_row_bytes =
    *output_format == scanner::core::PixelFormat::binary1
      ? (static_cast<std::size_t>(output_size->width) + 7U) / 8U
      : static_cast<std::size_t>(output_size->width) * scanner::core::bytes_per_pixel(*output_format);
  if (natural_row_bytes > std::numeric_limits<std::uint32_t>::max() ||
      natural_row_bytes > std::numeric_limits<std::size_t>::max() / output_size->height) {
    return make_c_result(make_size_error(SCANNER_STATUS_IMAGE,
                                         SCANNER_DIAGNOSTIC_OUTPUT_VIEW_SIZE_OVERFLOW,
                                         std::numeric_limits<std::uint32_t>::max(),
                                         natural_row_bytes));
  }
  const auto required = natural_row_bytes * output_size->height;
  *out_required_size = required;
  if (pixels == nullptr && pixels_capacity == 0) {
    fill_image_view_shape(*output_size, *output_format, out_image);
    return make_c_success();
  }
  if (pixels == nullptr || pixels_capacity < required) {
    return make_c_result(make_size_error(SCANNER_STATUS_BUFFER_TOO_SMALL,
                                         SCANNER_DIAGNOSTIC_OUTPUT_BUFFER_TOO_SMALL,
                                         required,
                                         pixels_capacity));
  }

  auto input_image = image_from_view(*input);
  if (!input_image) {
    return make_c_result(input_image.error());
  }
  auto processed = scanner::core::apply_image_pipeline_with_backend(
    std::move(*input_image), *pipeline_options, requested_backend);
  if (!processed) {
    return make_c_result(processed.error());
  }
  if (processed->image.width != output_size->width || processed->image.height != output_size->height ||
      processed->image.format != *output_format) {
    return make_c_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_PROCESSED_SHAPE_MISMATCH);
  }
  if (processed->image.pixels.size() > pixels_capacity) {
    return make_c_result(make_size_error(SCANNER_STATUS_BUFFER_TOO_SMALL,
                                         SCANNER_DIAGNOSTIC_PROCESSED_SIZE_EXCEEDS_CAPACITY,
                                         processed->image.pixels.size(),
                                         pixels_capacity));
  }
  if (!processed->image.pixels.empty()) {
    std::memcpy(pixels, processed->image.pixels.data(), processed->image.pixels.size());
  }
  fill_image_view(processed->image, pixels, processed->image.pixels.size(), out_image);
  *out_required_size = processed->image.pixels.size();
  if (used_backend != nullptr) {
    *used_backend = processed->backend_used;
  }
  return make_c_success();
}

} // namespace

// The public header forward-declares `struct scanner_handle`; define the struct at global scope
// so its linkage matches that declaration.

// ReSharper disable once CppUseInternalLinkage
struct [[maybe_unused]] scanner_handle {
  std::shared_ptr<scanner::core::Transport> transport;
  std::unique_ptr<scanner::core::V30SeDevice> device;
  std::atomic<bool> cancel_requested{false};
};

SCANNER_C_API auto scanner_handle_create(const int backend_kind,
                                         const char* firmware_path,
                                         const int allow_reference_hardware,
                                         scanner_handle** out_handle) -> scanner_result {
  return guarded([&] -> scanner_result {
    if (out_handle == nullptr) {
      return make_c_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_NULL_POINTER);
    }
    *out_handle = nullptr;
    if (backend_kind < 0 ||
        !scanner::core::is_supported_transport_backend_id(static_cast<std::uint32_t>(backend_kind))) {
      return make_c_result(make_allowed_values_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                                     SCANNER_DIAGNOSTIC_INVALID_BACKEND_KIND,
                                                     static_cast<std::int64_t>(backend_kind),
                                                     scanner::core::supported_transport_backend_ids()));
    }
    const auto backend = static_cast<scanner_transport_backend>(backend_kind);
    const auto factory = scanner::core::registered_transport_factory(backend);
    if (!factory) {
      return make_c_error(SCANNER_STATUS_NOT_SUPPORTED, SCANNER_DIAGNOSTIC_BACKEND_FACTORY_MISSING);
    }
    auto transport = factory();
    if (!transport) {
      return make_c_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_BACKEND_FACTORY_NULL_TRANSPORT);
    }

    scanner::core::DriverOptions options;
    options.allow_reference_hardware = allow_reference_hardware != 0;
    if (firmware_path != nullptr && *firmware_path != '\0') {
      options.firmware_path = std::filesystem::path(firmware_path);
    }
    auto handle = std::make_unique_for_overwrite<scanner_handle>();
    if (!handle) {
      return make_c_error(SCANNER_STATUS_OUT_OF_MEMORY, SCANNER_DIAGNOSTIC_HANDLE_ALLOCATION_FAILED);
    }
    handle->transport = std::move(transport);
    handle->device = std::make_unique<scanner::core::V30SeDevice>(handle->transport, std::move(options));
    *out_handle = handle.release();
    return make_c_success();
  });
}

// Opening changes the scanner lifecycle state; the handle parameter is intentionally mutable.

// ReSharper disable once CppParameterMayBeConstPtrOrRef
SCANNER_C_API auto scanner_handle_open(scanner_handle* handle) -> scanner_result {
  return guarded([&] -> scanner_result {
    if (handle == nullptr || !handle->device) {
      return make_c_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_INVALID_HANDLE);
    }
    if (const auto result = handle->device->open(); !result) {
      return make_c_result(result.error());
    }
    return make_c_success();
  });
}

// Closing changes the scanner lifecycle state; the handle parameter is intentionally mutable.

// ReSharper disable once CppParameterMayBeConstPtrOrRef
SCANNER_C_API auto scanner_handle_close(scanner_handle* handle) -> scanner_result {
  return guarded([&] -> scanner_result {
    if (handle == nullptr || !handle->device) {
      return make_c_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_INVALID_HANDLE);
    }
    if (auto result = handle->device->close(); !result) {
      return make_c_result(result.error());
    }
    return make_c_success();
  });
}

SCANNER_C_API auto scanner_handle_get_info(const scanner_handle* handle, scanner_device_info* out_info)
  -> scanner_result {
  return guarded([&] -> scanner_result {
    if (handle == nullptr || !handle->device) {
      return make_c_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_INVALID_HANDLE);
    }
    if (out_info == nullptr) {
      return make_c_error(SCANNER_STATUS_INVALID_ARGUMENT,
                          SCANNER_DIAGNOSTIC_INVALID_DEVICE_INFO_OUTPUT_POINTER);
    }
    std::memset(out_info, 0, sizeof(*out_info));
    const auto& capabilities = handle->device->capabilities();
    out_info->vendor_id = capabilities.vendor_id;
    out_info->product_id = capabilities.product_id;
    out_info->model_id = capabilities.model_id;
    copy_c_string(out_info->name, capabilities.name);
    copy_c_string(out_info->firmware_sha256, capabilities.expected_firmware_sha256);
    return make_c_success();
  });
}

SCANNER_C_API auto scanner_handle_get_shading_map(const scanner_handle* handle,
                                                  scanner_shading_map_info* out_info,
                                                  double* dark,
                                                  double* gain,
                                                  const size_t capacity_samples,
                                                  size_t* out_required_samples) -> scanner_result {
  return guarded([&] -> scanner_result {
    if (handle == nullptr || !handle->device) {
      return make_c_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_INVALID_HANDLE);
    }
    if (out_info == nullptr || out_required_samples == nullptr) {
      return make_c_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_INVALID_SHADING_OUTPUT_POINTER);
    }
    std::memset(out_info, 0, sizeof(*out_info));
    *out_required_samples = 0;
    const auto& map = handle->device->last_shading_map();
    if (!map) {
      return make_c_error(SCANNER_STATUS_NOT_SUPPORTED, SCANNER_DIAGNOSTIC_SHADING_MAP_UNAVAILABLE);
    }
    const auto expected = static_cast<std::size_t>(map->width) * static_cast<std::size_t>(map->channels);
    if (map->width == 0 || map->channels == 0 || map->dark.size() != expected ||
        map->gain.size() != expected) {
      return make_c_result(make_size_error(SCANNER_STATUS_INTERNAL,
                                           SCANNER_DIAGNOSTIC_SHADING_PARAMETERS_INCONSISTENT,
                                           expected,
                                           std::min(map->dark.size(), map->gain.size())));
    }
    out_info->width = map->width;
    out_info->channels = map->channels;
    out_info->sample_count = expected;
    *out_required_samples = expected;
    if (dark == nullptr && gain == nullptr && capacity_samples == 0) {
      return make_c_success();
    }
    if (dark == nullptr || gain == nullptr) {
      return make_c_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_SHADING_ARRAYS_REQUIRED);
    }
    if (capacity_samples < expected) {
      return make_c_result(make_size_error(SCANNER_STATUS_BUFFER_TOO_SMALL,
                                           SCANNER_DIAGNOSTIC_OUTPUT_BUFFER_TOO_SMALL,
                                           expected,
                                           capacity_samples));
    }
    std::copy_n(map->dark.data(), expected, dark);
    std::copy_n(map->gain.data(), expected, gain);
    return make_c_success();
  });
}

SCANNER_C_API auto scanner_handle_scan(scanner_handle* handle,
                                       const scanner_scan_options* options,
                                       scanner_image_view* out_image,
                                       uint8_t* pixels,
                                       const size_t pixels_capacity,
                                       size_t* out_required_size,
                                       scanner_progress_callback progress_cb,
                                       void* progress_user_data,
                                       scanner_cancel_callback cancel_cb,
                                       void* cancel_user_data) -> scanner_result {
  return guarded([&] -> scanner_result {
    if (handle == nullptr || !handle->device) {
      return make_c_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_INVALID_HANDLE);
    }
    if (options == nullptr) {
      return make_c_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_INVALID_SCAN_OPTIONS_POINTER);
    }
    if (out_image == nullptr) {
      return make_c_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_INVALID_IMAGE_VIEW_POINTER);
    }
    if (out_required_size == nullptr) {
      return make_c_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_INVALID_REQUIRED_SIZE_POINTER);
    }
    std::memset(out_image, 0, sizeof(*out_image));
    auto options_result = to_scan_options(*options);
    if (!options_result) {
      return make_c_result(options_result.error());
    }
    if (auto valid = scanner::core::validate_scan_options(*options_result); !valid) {
      return make_c_result(valid.error());
    }
    auto required_result = required_pixel_bytes(*options);
    if (!required_result) {
      return make_c_result(required_result.error());
    }
    const std::size_t required = *required_result;
    *out_required_size = required;

    if (pixels == nullptr && pixels_capacity == 0) {
      return make_c_success();
    }
    if (pixels == nullptr || pixels_capacity < required) {
      return make_c_result(make_size_error(SCANNER_STATUS_BUFFER_TOO_SMALL,
                                           SCANNER_DIAGNOSTIC_OUTPUT_BUFFER_TOO_SMALL,
                                           required,
                                           pixels_capacity));
    }

    handle->cancel_requested.store(false);
    scanner::core::ScanProgressCallback progress_wrapper;
    if (progress_cb != nullptr) {
      progress_wrapper = [progress_cb,
                          progress_user_data](const scanner::core::ScanProgress& progress) -> void {
        scanner_scan_progress out;
        out.bytes_received = progress.bytes_received;
        out.rows_received = progress.rows_received;
        out.total_rows = progress.total_rows;
        out.fraction = progress.fraction;
        progress_cb(&out, progress_user_data);
      };
    }
    scanner::core::CancelQuery cancel_wrapper = [handle, cancel_cb, cancel_user_data] -> bool {
      if (handle->cancel_requested.load()) {
        return true;
      }
      return cancel_cb != nullptr && cancel_cb(cancel_user_data) != 0;
    };

    auto image_result = handle->device->scan(*options_result, progress_wrapper, std::move(cancel_wrapper));
    if (!image_result) {
      return make_c_result(image_result.error());
    }
    if (image_result->pixels.size() > pixels_capacity) {
      return make_c_result(make_size_error(SCANNER_STATUS_BUFFER_TOO_SMALL,
                                           SCANNER_DIAGNOSTIC_OUTPUT_BUFFER_TOO_SMALL,
                                           image_result->pixels.size(),
                                           pixels_capacity));
    }
    if (!image_result->pixels.empty()) {
      std::memcpy(pixels, image_result->pixels.data(), image_result->pixels.size());
    }
    fill_image_view(*image_result, pixels, image_result->pixels.size(), out_image);
    *out_required_size = image_result->pixels.size();
    return make_c_success();
  });
}

SCANNER_C_API auto scanner_handle_cancel(scanner_handle* handle) -> scanner_result {
  return guarded([&] -> scanner_result {
    if (handle == nullptr || !handle->device) {
      return make_c_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_INVALID_HANDLE);
    }
    handle->cancel_requested.store(true);
    if (const auto result = handle->device->cancel(); !result) {
      return make_c_result(result.error());
    }
    return make_c_success();
  });
}

SCANNER_C_API auto scanner_defaults_get() -> const scanner_defaults* {
  static const scanner_defaults value = make_product_defaults();
  return &value;
}

SCANNER_C_API auto scanner_builtin_papers_get(size_t* out_count) -> const scanner_paper_defaults* {
  static const auto papers = make_builtin_papers();
  if (out_count != nullptr) {
    *out_count = papers.size();
  }
  return papers.data();
}

SCANNER_C_API auto scanner_postprocess_options_default(scanner_postprocess_options* out_options)
  -> scanner_result {
  return guarded([&] -> scanner_result {
    if (out_options == nullptr) {
      return make_c_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_NULL_POINTER);
    }
    fill_postprocess_defaults(out_options);
    return make_c_success();
  });
}

SCANNER_C_API auto scanner_image_process(const scanner_image_view* input,
                                         const scanner_postprocess_options* options,
                                         scanner_image_view* out_image,
                                         uint8_t* pixels,
                                         const size_t pixels_capacity,
                                         size_t* out_required_size) -> scanner_result {
  return guarded([&] -> scanner_result {
    return run_image_process(input,
                             options,
                             out_image,
                             pixels,
                             pixels_capacity,
                             out_required_size,
                             scanner::core::ProcessingBackend::cpu,
                             nullptr);
  });
}

SCANNER_C_API auto scanner_image_processing_backend_available(const scanner_processing_backend backend,
                                                              int* out_available) -> scanner_result {
  return guarded([&] -> scanner_result {
    if (out_available == nullptr) {
      return make_c_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_INVALID_AVAILABILITY_POINTER);
    }
    *out_available = 0;
    auto parsed_backend = processing_backend_from_c(raw_enum_storage(backend));
    if (!parsed_backend) {
      return make_c_result(parsed_backend.error());
    }
    *out_available = scanner::core::processing_backend_info(*parsed_backend).available ? 1 : 0;
    return make_c_success();
  });
}

SCANNER_C_API auto scanner_image_process_with_backend(const scanner_image_view* input,
                                                      const scanner_postprocess_options* options,
                                                      scanner_image_view* out_image,
                                                      uint8_t* pixels,
                                                      const size_t pixels_capacity,
                                                      size_t* out_required_size,
                                                      const scanner_processing_backend requested_backend,
                                                      scanner_processing_backend* out_used_backend)
  -> scanner_result {
  return guarded([&] -> scanner_result {
    if (out_used_backend != nullptr) {
      *out_used_backend = SCANNER_PROCESSING_BACKEND_AUTO;
    }
    auto parsed_backend = processing_backend_from_c(raw_enum_storage(requested_backend));
    if (!parsed_backend) {
      return make_c_result(parsed_backend.error());
    }
    auto used_backend = scanner::core::ProcessingBackend::cpu;
    const auto result = run_image_process(
      input, options, out_image, pixels, pixels_capacity, out_required_size, *parsed_backend, &used_backend);
    if (result.status == SCANNER_STATUS_OK && out_used_backend != nullptr && pixels != nullptr) {
      *out_used_backend = processing_backend_to_c(used_backend);
    }
    return result;
  });
}

// Destruction consumes and invalidates the handle; the pointer parameter is intentionally mutable.

SCANNER_C_API void scanner_handle_destroy(
  // ReSharper disable once CppParameterMayBeConstPtrOrRef
  scanner_handle* handle) { // NOLINT(misc-const-correctness) -- delete requires a non-const pointee.
  delete handle; // NOLINT(cppcoreguidelines-owning-memory) -- C ABI handle owns a C++ object allocated by
                 // scanner_handle_create.
}

SCANNER_C_API auto scanner_buffer_alloc(const size_t size, uint8_t** out_buffer) -> scanner_result {
  return guarded([&] -> scanner_result {
    if (out_buffer == nullptr) {
      return make_c_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_INVALID_BUFFER_OUTPUT_POINTER);
    }
    *out_buffer = nullptr;
    if (size == 0) {
      return make_c_success();
    }
    void* memory = std::malloc(size); // NOLINT(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory)
                                      // -- ownership transfers to scanner_buffer_free.
    if (memory == nullptr) {
      return make_c_error(SCANNER_STATUS_OUT_OF_MEMORY, SCANNER_DIAGNOSTIC_OUT_OF_MEMORY);
    }
    *out_buffer = static_cast<uint8_t*>(memory);
    return make_c_success();
  });
}

SCANNER_C_API void scanner_buffer_free(uint8_t* buffer) {
  std::free(buffer); // NOLINT(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory) -- matches
                     // scanner_buffer_alloc.
}
