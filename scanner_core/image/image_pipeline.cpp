#include "scanner/core/image_pipeline.hpp"
#include "scanner/core/detail/background_normalization.hpp"
#include "scanner/core/detail/image_math.hpp"
#include "scanner/core/detail/numeric.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/image.hpp"
#include "scanner/core/scan_options.hpp"
#include "scanner/core/types.hpp"
#include "scanner/scanner_diagnostics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iterator>
#include <lcms2.h>
#include <limits>
#include <span>
#include <utility>
#include <vector>

namespace scanner::core {
namespace {

using Byte = std::byte;

struct PixelPosition {
  std::uint32_t x{};
  std::uint32_t y{};
};

struct GridPosition {
  float x{};
  float y{};
};

using detail::kBackgroundNormalizationMinReference;
using detail::kBackgroundNormalizationTarget;
using detail::kBackgroundRefineFillConfidence;
using detail::kBackgroundSupportRadius;
using detail::kGrainReductionRange;

[[nodiscard]] auto u8(const Byte b) noexcept -> std::uint8_t {
  return std::to_integer<std::uint8_t>(b);
}

[[nodiscard]] auto b8(std::uint8_t v) noexcept -> Byte {
  return static_cast<Byte>(v);
}

[[nodiscard]] auto read_u16(const std::span<const Byte> bytes) noexcept -> std::uint16_t {
  return static_cast<std::uint16_t>(
    static_cast<std::uint32_t>(u8(detail::precondition_at(bytes, 0))) |
    (static_cast<std::uint32_t>(u8(detail::precondition_at(bytes, 1))) << detail::kBitsPerByte));
}

void write_u16(const std::span<Byte> bytes, const std::uint16_t value) noexcept {
  detail::precondition_at(bytes, 0) =
    b8(static_cast<std::uint8_t>(static_cast<std::uint32_t>(value) & detail::kByteMask));
  detail::precondition_at(bytes, 1) = b8(static_cast<std::uint8_t>(
    (static_cast<std::uint32_t>(value) >> detail::kBitsPerByte) & detail::kByteMask));
}

[[nodiscard]] auto clamp_u8(const double value) noexcept -> std::uint8_t {
  if (!(value > 0.0)) {
    return 0;
  }
  if (value >= detail::kU8MaxReal) {
    return static_cast<std::uint8_t>(detail::kU8Max);
  }
  return static_cast<std::uint8_t>(std::lround(value));
}

[[nodiscard]] auto clamp_u16(const double value) noexcept -> std::uint16_t {
  if (!(value > 0.0)) {
    return 0;
  }
  if (value >= detail::kU16MaxReal) {
    return static_cast<std::uint16_t>(detail::kU16Max);
  }
  return static_cast<std::uint16_t>(std::lround(value));
}

[[nodiscard]] auto sample_to_unit(const std::span<const Byte> row,
                                  const std::size_t index,
                                  const PixelFormat format) noexcept -> double {
  switch (format) {
  case PixelFormat::gray8:
  case PixelFormat::rgb8:
    return static_cast<double>(u8(detail::precondition_at(row, index))) / detail::kU8MaxReal;
  case PixelFormat::gray16:
  case PixelFormat::rgb16:
    return static_cast<double>(read_u16(row.subspan(index * detail::kBytesPerU16, detail::kBytesPerU16))) /
           detail::kU16MaxReal;
  case PixelFormat::binary1:
    return 0.0;
  }
  return 0.0;
}

void unit_to_sample(const std::span<Byte> row,
                    const std::size_t index,
                    const PixelFormat format,
                    const double value) noexcept {
  switch (format) {
  case PixelFormat::gray8:
  case PixelFormat::rgb8:
    detail::precondition_at(row, index) = b8(clamp_u8(value * detail::kU8MaxReal));
    break;
  case PixelFormat::gray16:
  case PixelFormat::rgb16: {
    const auto v = clamp_u16(value * detail::kU16MaxReal);
    write_u16(row.subspan(index * detail::kBytesPerU16, detail::kBytesPerU16), v);
    break;
  }
  case PixelFormat::binary1:
    break;
  }
}

[[nodiscard]] auto is_rgb(const PixelFormat format) noexcept -> bool {
  return format == PixelFormat::rgb8 || format == PixelFormat::rgb16;
}

[[nodiscard]] auto tone_for_channel(const std::array<ChannelTone, 3>& tones,
                                    const bool rgb,
                                    const std::uint32_t channel) noexcept -> const ChannelTone& {
  if (!rgb || channel == 0U) {
    return tones.front();
  }
  return channel == 1U ? std::get<1>(tones) : tones.back();
}

[[nodiscard]] auto is_16(const PixelFormat format) noexcept -> bool {
  return format == PixelFormat::gray16 || format == PixelFormat::rgb16;
}

[[nodiscard]] auto normalized_sample(const std::span<const Byte> row,
                                     const std::size_t index,
                                     const PixelFormat format) noexcept -> std::uint32_t {
  if (format == PixelFormat::gray8 || format == PixelFormat::rgb8) {
    return u8(detail::precondition_at(row, index));
  }
  return read_u16(row.subspan(index * detail::kBytesPerU16, detail::kBytesPerU16));
}

[[nodiscard]] constexpr auto ordered_dither_threshold(const PixelPosition position) -> double {
  constexpr std::array<std::array<std::uint8_t, 4>, 4> kOrdered{
    {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}},
  };
  const auto row = position.y & detail::kOrderedDitherMask;
  const auto column = position.x & detail::kOrderedDitherMask;
  return (static_cast<double>(kOrdered.at(row).at(column)) + detail::kOrderedDitherOffset) /
         detail::kOrderedDitherLevels;
}

[[nodiscard]] auto sample_channel_unit(const Image& image,
                                       const PixelPosition position,
                                       const std::uint32_t channel) noexcept -> double {
  const auto row = image.row(position.y);
  return sample_to_unit(
    row, (static_cast<std::size_t>(position.x) * channels(image.format)) + channel, image.format);
}

void fill_white(Image& image) noexcept {
  const auto channel_count = channels(image.format);
  if (image.format == PixelFormat::gray8 || image.format == PixelFormat::rgb8) {
    std::ranges::fill(image.pixels, b8(static_cast<std::uint8_t>(detail::kU8Max)));
    return;
  }
  if (image.format == PixelFormat::gray16 || image.format == PixelFormat::rgb16) {
    for (std::uint32_t y = 0; y < image.height; ++y) {
      auto const row = image.row(y);
      for (std::uint32_t x = 0; x < image.width; ++x) {
        for (std::uint32_t c = 0; c < channel_count; ++c) {
          const std::size_t index = (static_cast<std::size_t>(x) * channel_count) + c;
          write_u16(row.subspan(index * detail::kBytesPerU16, detail::kBytesPerU16),
                    static_cast<std::uint16_t>(detail::kU16Max));
        }
      }
    }
  }
}

[[nodiscard]] auto cropped_size(const std::uint32_t width,
                                const std::uint32_t height,
                                const NormalizedCrop& crop) -> Result<ImageSize> {
  if (width == 0 || height == 0) {
    return std::unexpected(make_image_error(
      SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_SOURCE_DIMENSIONS_INVALID, width, height, 0, 0));
  }
  if (!std::isfinite(crop.left) || !std::isfinite(crop.top) || !std::isfinite(crop.width) ||
      !std::isfinite(crop.height) || crop.left < 0.0 || crop.top < 0.0 || crop.width <= 0.0 ||
      crop.height <= 0.0 || crop.left + crop.width > 1.0 + detail::kCropBoundsEpsilon ||
      crop.top + crop.height > 1.0 + detail::kCropBoundsEpsilon) {
    return std::unexpected(
      make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_NORMALIZED_CROP_INVALID));
  }
  const auto x0 = std::clamp<long>(std::lround(crop.left * width), 0, width - 1);
  const auto y0 = std::clamp<long>(std::lround(crop.top * height), 0, height - 1);
  const auto x1 = std::clamp<long>(std::lround((crop.left + crop.width) * width), x0 + 1, width);
  const auto y1 = std::clamp<long>(std::lround((crop.top + crop.height) * height), y0 + 1, height);
  return ImageSize{
    .width = static_cast<std::uint32_t>(x1 - x0),
    .height = static_cast<std::uint32_t>(y1 - y0),
  };
}

[[nodiscard]] auto sample_column(const std::uint32_t x,
                                 const std::uint32_t source_width,
                                 const std::uint32_t target_width) noexcept -> std::uint32_t {
  if (source_width == target_width) {
    return x;
  }
  const auto mapped = static_cast<std::uint64_t>(x) * target_width / source_width;
  return static_cast<std::uint32_t>(std::min<std::uint64_t>(mapped, target_width - 1U));
}

} // namespace

auto apply_calibration(Image& image,
                       const std::span<const std::uint16_t> dark,
                       const std::span<const std::uint16_t> white) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (image.format == PixelFormat::binary1) {
    return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                            SCANNER_DIAGNOSTIC_CALIBRATION_REQUIRES_GRAY_OR_RGB,
                                            image.width,
                                            image.height,
                                            channels(image.format),
                                            0));
  }
  const auto channel_count = channels(image.format);
  if (dark.size() < channel_count || white.size() < channel_count) {
    return std::unexpected(make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                           SCANNER_DIAGNOSTIC_CALIBRATION_VECTORS_INCOMPLETE,
                                           channel_count,
                                           std::min(dark.size(), white.size())));
  }
  auto white_validation = white.begin();
  auto dark_validation = dark.begin();
  for (std::uint8_t channel = 0; channel < channel_count; ++channel, ++white_validation, ++dark_validation) {
    if (*white_validation <= *dark_validation) {
      return std::unexpected(make_range_error(
        SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_CALIBRATION_LEVELS_INVALID, *white_validation));
    }
  }
  for (std::uint32_t y = 0; y < image.height; ++y) {
    auto const row = image.row(y);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      auto dark_sample = dark.begin();
      auto white_sample = white.begin();
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        const std::size_t index = (static_cast<std::size_t>(x) * channel_count) + c;
        const double d = *dark_sample++;
        const double w = *white_sample++;
        const double range = w - d;
        const double raw = normalized_sample(row, index, image.format);
        unit_to_sample(row, index, image.format, (raw - d) / range);
      }
    }
  }
  return {};
}

auto apply_shading_map(Image& image, const ShadingMap& shading, const double strength) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (image.format == PixelFormat::binary1) {
    return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                            SCANNER_DIAGNOSTIC_CALIBRATION_REQUIRES_GRAY_OR_RGB,
                                            image.width,
                                            image.height,
                                            channels(image.format),
                                            0));
  }
  if (!std::isfinite(strength) || strength < 0.0 || strength > 1.0) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_CALIBRATION_STRENGTH_INVALID,
                                            strength,
                                            0.0,
                                            1.0,
                                            true));
  }
  const auto channel_count = channels(image.format);
  if (shading.width == 0 || shading.channels != channel_count) {
    return std::unexpected(make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                           SCANNER_DIAGNOSTIC_SHADING_DIMENSIONS_MISMATCH,
                                           channel_count,
                                           shading.channels));
  }
  if (const auto expected = static_cast<std::size_t>(shading.width) * channel_count;
      shading.dark.size() != expected || shading.gain.size() != expected) {
    return std::unexpected(
      make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                      SCANNER_DIAGNOSTIC_SHADING_ARRAYS_MISMATCH,
                      expected,
                      shading.dark.size() == expected ? shading.gain.size() : shading.dark.size()));
  }
  if (strength == 0.0) {
    return {};
  }
  for (std::uint32_t y = 0; y < image.height; ++y) {
    auto const row = image.row(y);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const auto map_x = sample_column(x, image.width, shading.width);
      const auto map_base = static_cast<std::size_t>(map_x) * channel_count;
      auto dark_sample = std::next(shading.dark.begin(), static_cast<std::ptrdiff_t>(map_base));
      auto gain_sample = std::next(shading.gain.begin(), static_cast<std::ptrdiff_t>(map_base));
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        const std::size_t index = (static_cast<std::size_t>(x) * channel_count) + c;
        double raw16 = 0.0;
        if (image.format == PixelFormat::gray16 || image.format == PixelFormat::rgb16) {
          raw16 =
            static_cast<double>(read_u16(row.subspan(index * detail::kBytesPerU16, detail::kBytesPerU16)));
        } else {
          raw16 = static_cast<double>(u8(detail::precondition_at(row, index))) * detail::kU8ToU16Scale;
        }
        const double corrected = (raw16 - *dark_sample++) * *gain_sample++;
        const double blended = raw16 + (strength * (corrected - raw16));
        const auto quantized = clamp_u16(blended);
        if (image.format == PixelFormat::gray16 || image.format == PixelFormat::rgb16) {
          write_u16(row.subspan(index * detail::kBytesPerU16, detail::kBytesPerU16), quantized);
        } else {
          detail::precondition_at(row, index) =
            b8(static_cast<std::uint8_t>(static_cast<std::uint32_t>(quantized) >> detail::kBitsPerByte));
        }
      }
    }
  }
  return {};
}

auto validate_background_normalization_options(const BackgroundNormalizationOptions& options)
  -> Result<void> {
  if (!std::isfinite(options.strength) || options.strength < 0.0 || options.strength > 1.0) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_STRENGTH_INVALID,
                                            options.strength,
                                            0.0,
                                            1.0,
                                            true));
  }
  if (!std::isfinite(options.scale) || options.scale < detail::kBackgroundTileScaleMin ||
      options.scale > detail::kBackgroundTileScaleMax) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_SCALE_INVALID,
                                            options.scale,
                                            detail::kBackgroundTileScaleMin,
                                            detail::kBackgroundTileScaleMax,
                                            true));
  }
  if (!std::isfinite(options.smoothing) || options.smoothing < 0.0 || options.smoothing > 1.0) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_SMOOTHING_INVALID,
                                            options.smoothing,
                                            0.0,
                                            1.0,
                                            true));
  }
  if (!std::isfinite(options.ink_protection) || options.ink_protection < 0.0 ||
      options.ink_protection > 1.0) {
    return std::unexpected(
      make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                       SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_INK_PROTECTION_INVALID,
                       options.ink_protection,
                       0.0,
                       1.0,
                       true));
  }
  if (!std::isfinite(options.color_tolerance) || options.color_tolerance < 0.0 ||
      options.color_tolerance > 1.0) {
    return std::unexpected(
      make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                       SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_COLOR_TOLERANCE_INVALID,
                       options.color_tolerance,
                       0.0,
                       1.0,
                       true));
  }
  return {};
}

namespace {

using detail::background_chroma;
using detail::background_kernel_weight;
using detail::background_luma;
using detail::background_smoothstep;
using detail::BackgroundTileSample;

} // namespace

// Tile estimation, neighbor filling, edge-preserving refinement, and matte application form one
// staged operation on the same background field.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
auto apply_background_normalization(Image& image, const BackgroundNormalizationOptions& options)
  -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (auto valid = validate_background_normalization_options(options); !valid) {
    return std::unexpected(valid.error());
  }
  if (!options.enabled || options.strength == 0.0 || image.format == PixelFormat::binary1) {
    return {};
  }

  const auto channel_count = channels(image.format);
  const std::uint32_t tile_size = detail::background_tile_size(image.width, image.height, options.scale);
  const std::uint32_t tile_columns = detail::ceil_div_u32(image.width, tile_size);
  const std::uint32_t tile_rows = detail::ceil_div_u32(image.height, tile_size);
  std::vector<BackgroundTileSample> tiles(static_cast<std::size_t>(tile_columns) * tile_rows);

  const auto channel_value = [&](const PixelPosition position, const std::uint32_t channel) -> float {
    const auto row = image.row(position.y);
    return static_cast<float>(
      sample_to_unit(row, (static_cast<std::size_t>(position.x) * channel_count) + channel, image.format));
  };

  for (std::uint32_t tile_y = 0; tile_y < tile_rows; ++tile_y) {
    const std::uint32_t y0 = tile_y * tile_size;
    const std::uint32_t y1 = std::min(image.height, detail::saturating_add_u32(y0, tile_size));
    for (std::uint32_t tile_x = 0; tile_x < tile_columns; ++tile_x) {
      const std::uint32_t x0 = tile_x * tile_size;
      const std::uint32_t x1 = std::min(image.width, detail::saturating_add_u32(x0, tile_size));
      float max_luma = 0.0F;
      for (std::uint32_t y = y0; y < y1; ++y) {
        for (std::uint32_t x = x0; x < x1; ++x) {
          const PixelPosition position{.x = x, .y = y};
          const float red = channel_value(position, 0);
          const float green = channel_count > 1U ? channel_value(position, 1) : red;
          const float blue = channel_count > 2U ? channel_value(position, 2) : red;
          const float luma = (detail::kRec709LumaRedF * red) + (detail::kRec709LumaGreenF * green) +
                             (detail::kRec709LumaBlueF * blue);
          max_luma = std::max(max_luma, luma);
        }
      }
      if (!(max_luma > 0.0F)) {
        continue;
      }
      const float threshold = detail::kBackgroundTileSelectionFraction * max_luma;
      float sum_red = 0.0F;
      float sum_green = 0.0F;
      float sum_blue = 0.0F;
      std::size_t selected = 0;
      for (std::uint32_t y = y0; y < y1; ++y) {
        for (std::uint32_t x = x0; x < x1; ++x) {
          const PixelPosition position{.x = x, .y = y};
          const float red = channel_value(position, 0);
          const float green = channel_count > 1U ? channel_value(position, 1) : red;
          const float blue = channel_count > 2U ? channel_value(position, 2) : red;
          if (const float luma = (detail::kRec709LumaRedF * red) + (detail::kRec709LumaGreenF * green) +
                                 (detail::kRec709LumaBlueF * blue);
              luma >= threshold) {
            sum_red += red;
            sum_green += green;
            sum_blue += blue;
            ++selected;
          }
        }
      }
      if (selected == 0) {
        continue;
      }
      const float inverse = 1.0F / static_cast<float>(selected);
      const float selected_fraction =
        static_cast<float>(selected) / static_cast<float>((x1 - x0) * (y1 - y0));
      auto& [red, green, blue, weight] = tiles.at((static_cast<std::size_t>(tile_y) * tile_columns) + tile_x);
      red = sum_red * inverse;
      green = channel_count > 1U ? sum_green * inverse : red;
      blue = channel_count > 2U ? sum_blue * inverse : red;
      weight = std::min(1.0F, selected_fraction / detail::kBackgroundSelectedFractionReference);
    }
  }

  float total_weight = 0.0F;
  float weighted_luma = 0.0F;
  for (const auto& tile : tiles) {
    if (tile.weight > 0.0F) {
      total_weight += tile.weight;
      weighted_luma += background_luma(tile) * tile.weight;
    }
  }
  float reference_luma = 0.0F;
  if (total_weight > 0.0F) {
    const float mean_luma = weighted_luma / total_weight;
    float selected_weight = 0.0F;
    float selected_luma = 0.0F;
    for (const auto& tile : tiles) {
      if (tile.weight > 0.0F && background_luma(tile) >= mean_luma) {
        selected_weight += tile.weight;
        selected_luma += background_luma(tile) * tile.weight;
      }
    }
    reference_luma = selected_weight > 0.0F ? selected_luma / selected_weight : mean_luma;
  }

  const float luma_ratio = detail::background_luma_ratio(static_cast<float>(options.color_tolerance));
  const float chroma_limit = detail::background_chroma_limit(static_cast<float>(options.color_tolerance));
  std::vector<BackgroundTileSample> background(tiles.size());
  for (std::uint32_t tile_y = 0; tile_y < tile_rows; ++tile_y) {
    for (std::uint32_t tile_x = 0; tile_x < tile_columns; ++tile_x) {
      constexpr std::int32_t kRadius = 3;
      auto& [red, green, blue, weight] =
        background.at((static_cast<std::size_t>(tile_y) * tile_columns) + tile_x);
      if (!(reference_luma > kBackgroundNormalizationMinReference)) {
        continue;
      }
      const auto is_valid_tile = [&](const std::uint32_t x, const std::uint32_t y) -> bool {
        const BackgroundTileSample& sample = tiles.at((static_cast<std::size_t>(y) * tile_columns) + x);
        return sample.weight > detail::kBackgroundSampleWeightFloor &&
               background_luma(sample) >= luma_ratio * reference_luma &&
               background_chroma(sample) <= chroma_limit;
      };

      if (is_valid_tile(tile_x, tile_y)) {
        const auto& [sample_red, sample_green, sample_blue, sample_weight] =
          tiles.at((static_cast<std::size_t>(tile_y) * tile_columns) + tile_x);
        red = sample_red;
        green = sample_green;
        blue = sample_blue;
        weight = sample_weight;
        continue;
      }

      float sum_red = 0.0F;
      float sum_green = 0.0F;
      float sum_blue = 0.0F;
      float sum_weight = 0.0F;
      for (std::int32_t dy = -kRadius; dy <= kRadius; ++dy) {
        const std::int32_t y = static_cast<std::int32_t>(tile_y) + dy;
        if (y < 0 || std::cmp_greater_equal(y, tile_rows)) {
          continue;
        }
        for (std::int32_t dx = -kRadius; dx <= kRadius; ++dx) {
          const std::int32_t x = static_cast<std::int32_t>(tile_x) + dx;
          if (x < 0 || std::cmp_greater_equal(x, tile_columns)) {
            continue;
          }
          if (!is_valid_tile(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y))) {
            continue;
          }
          const auto& [sample_red, sample_green, sample_blue, sample_weight] =
            tiles.at((static_cast<std::size_t>(y) * tile_columns) + static_cast<std::size_t>(x));
          const float spatial_weight = background_kernel_weight(dx) * background_kernel_weight(dy);
          const float final_weight = sample_weight * spatial_weight;
          sum_red += sample_red * final_weight;
          sum_green += sample_green * final_weight;
          sum_blue += sample_blue * final_weight;
          sum_weight += final_weight;
        }
      }
      if (sum_weight > detail::kBackgroundSumWeightFloor) {
        const float inverse = 1.0F / sum_weight;
        red = sum_red * inverse;
        green = sum_green * inverse;
        blue = sum_blue * inverse;
        weight = kBackgroundRefineFillConfidence;
      }
    }
  }

  std::vector<BackgroundTileSample> refined_background(background.size());
  detail::refine_background_tiles(std::span<const BackgroundTileSample>(background),
                                  std::span(refined_background),
                                  tile_columns,
                                  tile_rows,
                                  static_cast<float>(options.smoothing));

  const std::span<const BackgroundTileSample> background_view(refined_background);
  const auto bilinear_channel = [&](const GridPosition position,
                                    const std::uint32_t channel) noexcept -> float {
    const float clamped_x = detail::clamped_tile_coordinate(position.x, tile_columns);
    const float clamped_y = detail::clamped_tile_coordinate(position.y, tile_rows);
    const auto x0 = detail::clamped_tile_index(position.x, tile_columns);
    const auto y0 = detail::clamped_tile_index(position.y, tile_rows);
    const auto x1 = std::min(x0 + 1U, tile_columns - 1U);
    const auto y1 = std::min(y0 + 1U, tile_rows - 1U);
    const float fx = clamped_x - static_cast<float>(x0);
    const float fy = clamped_y - static_cast<float>(y0);
    const auto component = [channel](const BackgroundTileSample& sample) noexcept -> float {
      if (channel == 0U) {
        return sample.red;
      }
      if (channel == 1U) {
        return sample.green;
      }
      return sample.blue;
    };
    const auto row0 = background_view.subspan(static_cast<std::size_t>(y0) * tile_columns, tile_columns);
    const auto row1 = background_view.subspan(static_cast<std::size_t>(y1) * tile_columns, tile_columns);
    const float top = (component(detail::precondition_at(row0, x0)) * (1.0F - fx)) +
                      (component(detail::precondition_at(row0, x1)) * fx);
    const float bottom = (component(detail::precondition_at(row1, x0)) * (1.0F - fx)) +
                         (component(detail::precondition_at(row1, x1)) * fx);
    return (top * (1.0F - fy)) + (bottom * fy);
  };

  const auto normalized_pixel = [&](const std::span<const Byte> row,
                                    const std::uint32_t x,
                                    const GridPosition position,
                                    std::array<float, 3>& normalized) -> void {
    const std::size_t base = static_cast<std::size_t>(x) * channel_count;
    for (std::uint32_t c = 0; c < channel_count; ++c) {
      const float background_value = std::max(bilinear_channel(position, c), 0.05F);
      const float gain = std::clamp(kBackgroundNormalizationTarget / background_value, 1.0F, 4.0F);
      normalized.at(c) =
        std::clamp(static_cast<float>(sample_to_unit(row, base + c, image.format)) * gain, 0.0F, 1.0F);
    }
  };

  const float strong_seed_density =
    detail::background_strong_seed_density(static_cast<float>(options.ink_protection));
  const float near_density_low =
    detail::background_near_density_low(static_cast<float>(options.ink_protection));
  const float near_density_high =
    detail::background_near_density_high(static_cast<float>(options.ink_protection));
  const float far_density_low =
    detail::background_far_density_low(static_cast<float>(options.ink_protection));
  const float far_density_high =
    detail::background_far_density_high(static_cast<float>(options.ink_protection));

  std::vector<std::uint8_t> strong_support(static_cast<std::size_t>(image.width) * image.height, 0U);
  const std::span support_view(strong_support);
  for (std::uint32_t y = 0; y < image.height; ++y) {
    const auto row = image.row(y);
    const float grid_y =
      ((static_cast<float>(y) + 0.5F) * static_cast<float>(tile_rows) / static_cast<float>(image.height)) -
      0.5F;
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const float grid_x = ((static_cast<float>(x) + 0.5F) * static_cast<float>(tile_columns) /
                            static_cast<float>(image.width)) -
                           0.5F;
      std::array<float, 3> normalized{};
      normalized_pixel(row, x, GridPosition{.x = grid_x, .y = grid_y}, normalized);
      float minimum = normalized.front();
      for (const float value : std::span(normalized).first(channel_count)) {
        minimum = std::min(minimum, value);
      }
      if (1.0F - minimum <= strong_seed_density) {
        continue;
      }
      constexpr std::uint32_t radius = kBackgroundSupportRadius;
      const std::uint32_t x0 = x > radius ? x - radius : 0U;
      const std::uint32_t y0 = y > radius ? y - radius : 0U;
      const std::uint32_t x1 = std::min(image.width, detail::saturating_add_u32(x, radius + 1U));
      const std::uint32_t y1 = std::min(image.height, detail::saturating_add_u32(y, radius + 1U));
      for (std::uint32_t support_y = y0; support_y < y1; ++support_y) {
        const auto begin =
          strong_support.begin() +
          static_cast<std::ptrdiff_t>((static_cast<std::size_t>(support_y) * image.width) + x0);
        std::fill_n(begin, static_cast<std::ptrdiff_t>(x1 - x0), std::uint8_t{1});
      }
    }
  }

  const auto strength_float = static_cast<float>(options.strength);
  for (std::uint32_t y = 0; y < image.height; ++y) {
    auto const row = image.row(y);
    const auto support_row = support_view.subspan(static_cast<std::size_t>(y) * image.width, image.width);
    const float grid_y =
      ((static_cast<float>(y) + 0.5F) * static_cast<float>(tile_rows) / static_cast<float>(image.height)) -
      0.5F;
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const float grid_x = ((static_cast<float>(x) + 0.5F) * static_cast<float>(tile_columns) /
                            static_cast<float>(image.width)) -
                           0.5F;
      std::array<float, 3> normalized{};
      normalized_pixel(row, x, GridPosition{.x = grid_x, .y = grid_y}, normalized);
      float minimum = normalized.front();
      for (const float value : std::span(normalized).first(channel_count)) {
        minimum = std::min(minimum, value);
      }
      const float density = 1.0F - minimum;
      const bool supported = detail::precondition_at(support_row, x) != std::uint8_t{0};
      const float alpha = supported ? background_smoothstep(near_density_low, near_density_high, density)
                                    : background_smoothstep(far_density_low, far_density_high, density);
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        const std::size_t index = (static_cast<std::size_t>(x) * channel_count) + c;
        const auto original = static_cast<float>(sample_to_unit(row, index, image.format));
        const float matte = 1.0F - (alpha * (1.0F - normalized.at(c)));
        const float blended = original + (strength_float * (matte - original));
        unit_to_sample(row, index, image.format, std::clamp(blended, 0.0F, 1.0F));
      }
    }
  }
  return {};
}

auto apply_background_normalization(Image& image, const double strength) -> Result<void> {
  return apply_background_normalization(image,
                                        BackgroundNormalizationOptions{
                                          .enabled = strength > 0.0,
                                          .strength = strength,
                                        });
}

auto pipeline_output_size(const std::uint32_t source_width,
                          const std::uint32_t source_height,
                          const GeometryOptions& geometry) -> Result<ImageSize> {
  auto cropped = cropped_size(source_width, source_height, geometry.crop);
  if (!cropped) {
    return std::unexpected(cropped.error());
  }
  if (geometry.output_width == 0 && geometry.output_height == 0) {
    return *cropped;
  }
  if (geometry.output_width == 0 || geometry.output_height == 0) {
    return std::unexpected(make_image_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_OUTPUT_DIMENSIONS_INVALID,
                                            geometry.output_width,
                                            geometry.output_height,
                                            0,
                                            0));
  }
  if (geometry.scale_mode == ScaleMode::none) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_SCALE_MODE_INVALID_FOR_RESIZE,
                                            static_cast<double>(geometry.scale_mode)));
  }
  return ImageSize{.width = geometry.output_width, .height = geometry.output_height};
}

auto apply_crop(Image& image, const NormalizedCrop& crop) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  auto cropped_dims = cropped_size(image.width, image.height, crop);
  if (!cropped_dims) {
    return std::unexpected(cropped_dims.error());
  }
  const auto x0 = std::clamp<long>(std::lround(crop.left * image.width), 0, image.width - 1);
  const auto y0 = std::clamp<long>(std::lround(crop.top * image.height), 0, image.height - 1);
  if (cropped_dims->width == image.width && cropped_dims->height == image.height && x0 == 0 && y0 == 0) {
    return {};
  }
  auto output = make_image(cropped_dims->width, cropped_dims->height, image.format);
  if (!output) {
    return std::unexpected(output.error());
  }
  const auto row_bytes = image.stride();
  for (std::uint32_t y = 0; y < cropped_dims->height; ++y) {
    const auto source_row = image.row(static_cast<std::uint32_t>(y0) + y);
    auto const destination_row = output->row(y);
    const auto source_offset = static_cast<std::size_t>(x0) * bytes_per_pixel(image.format);
    const auto copy_count =
      image.format == PixelFormat::binary1
        ? std::min<std::size_t>(destination_row.size(), row_bytes - static_cast<std::size_t>(x0 / 8U))
        : destination_row.size();
    if (image.format == PixelFormat::binary1) {
      const auto bit_offset = static_cast<std::uint32_t>(x0) & 7U;
      for (std::uint32_t bit = 0; bit < cropped_dims->width; ++bit) {
        const auto source_x = static_cast<std::uint32_t>(x0) + bit;
        const bool set = (u8(detail::precondition_at(source_row, source_x / 8U)) &
                          static_cast<std::uint8_t>(detail::kPackedBitHighMask >> (source_x & 7U))) != 0;
        if (set) {
          auto& destination = detail::precondition_at(destination_row, bit / detail::kBitsPerByte);
          destination = static_cast<Byte>(
            u8(destination) |
            static_cast<std::uint8_t>(detail::kPackedBitHighMask >> (bit & detail::kPackedBitIndexMask)));
        }
      }
      (void)bit_offset;
    } else {
      std::copy_n(
        source_row.begin() + static_cast<std::ptrdiff_t>(source_offset), copy_count, destination_row.begin());
    }
  }
  image = std::move(*output);
  return {};
}

auto apply_resize(Image& image,
                  const std::uint32_t output_width,
                  const std::uint32_t output_height,
                  const ScaleMode mode) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (output_width == 0 && output_height == 0) {
    return {};
  }
  if (output_width == 0 || output_height == 0) {
    return std::unexpected(make_image_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_OUTPUT_DIMENSIONS_INVALID,
                                            output_width,
                                            output_height,
                                            channels(image.format),
                                            0));
  }
  if (mode == ScaleMode::none) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_SCALE_MODE_INVALID_FOR_RESIZE,
                                            static_cast<double>(mode)));
  }
  if (image.format == PixelFormat::binary1) {
    return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                            SCANNER_DIAGNOSTIC_BINARY_RESIZE_UNSUPPORTED,
                                            image.width,
                                            image.height,
                                            1,
                                            1));
  }
  auto output = make_image(output_width, output_height, image.format);
  if (!output) {
    return std::unexpected(output.error());
  }
  if (mode == ScaleMode::fit) {
    fill_white(*output);
  }
  const auto channel_count = channels(image.format);
  const auto sample_bilinear = [&](const double source_x, const double source_y) -> std::array<double, 3> {
    const double clamped_x = std::clamp(source_x, 0.0, static_cast<double>(image.width - 1U));
    const double clamped_y = std::clamp(source_y, 0.0, static_cast<double>(image.height - 1U));
    const auto x0 = static_cast<std::uint32_t>(std::floor(clamped_x));
    const auto y0 = static_cast<std::uint32_t>(std::floor(clamped_y));
    const auto x1 = std::min(x0 + 1U, image.width - 1U);
    const auto y1 = std::min(y0 + 1U, image.height - 1U);
    const double fx = clamped_x - static_cast<double>(x0);
    const double fy = clamped_y - static_cast<double>(y0);
    std::array<double, 3> values{};
    for (std::uint32_t c = 0; c < channel_count; ++c) {
      const double top = (sample_channel_unit(image, PixelPosition{.x = x0, .y = y0}, c) * (1.0 - fx)) +
                         (sample_channel_unit(image, PixelPosition{.x = x1, .y = y0}, c) * fx);
      const double bottom = (sample_channel_unit(image, PixelPosition{.x = x0, .y = y1}, c) * (1.0 - fx)) +
                            (sample_channel_unit(image, PixelPosition{.x = x1, .y = y1}, c) * fx);
      values.at(c) = (top * (1.0 - fy)) + (bottom * fy);
    }
    return values;
  };

  std::uint32_t content_width = output_width;
  std::uint32_t content_height = output_height;
  std::uint32_t offset_x = 0;
  std::uint32_t offset_y = 0;
  double visible_width = image.width;
  double visible_height = image.height;
  double origin_x = 0.0;
  double origin_y = 0.0;
  if (mode == ScaleMode::fit) {
    const double scale = std::min(static_cast<double>(output_width) / static_cast<double>(image.width),
                                  static_cast<double>(output_height) / static_cast<double>(image.height));
    content_width = std::clamp<std::uint32_t>(
      static_cast<std::uint32_t>(std::max(1L, std::lround(image.width * scale))), 1U, output_width);
    content_height = std::clamp<std::uint32_t>(
      static_cast<std::uint32_t>(std::max(1L, std::lround(image.height * scale))), 1U, output_height);
    offset_x = (output_width - content_width) / 2U;
    offset_y = (output_height - content_height) / 2U;
  } else if (mode == ScaleMode::fill) {
    const double source_aspect = static_cast<double>(image.width) / static_cast<double>(image.height);
    if (const double output_aspect = static_cast<double>(output_width) / static_cast<double>(output_height);
        source_aspect > output_aspect) {
      visible_width = static_cast<double>(image.height) * output_aspect;
    } else {
      visible_height = static_cast<double>(image.width) / output_aspect;
    }
    origin_x = (static_cast<double>(image.width) - visible_width) * detail::kHalf;
    origin_y = (static_cast<double>(image.height) - visible_height) * detail::kHalf;
  }

  for (std::uint32_t y = 0; y < output_height; ++y) {
    auto const row = output->row(y);
    for (std::uint32_t x = 0; x < output_width; ++x) {
      if (mode == ScaleMode::fit &&
          (x < offset_x || x >= offset_x + content_width || y < offset_y || y >= offset_y + content_height)) {
        continue;
      }
      double source_x = 0.0;
      double source_y = 0.0;
      if (mode == ScaleMode::fit) {
        source_x = ((static_cast<double>(x - offset_x) + detail::kHalf) * static_cast<double>(image.width) /
                    static_cast<double>(content_width)) -
                   detail::kHalf;
        source_y = ((static_cast<double>(y - offset_y) + detail::kHalf) * static_cast<double>(image.height) /
                    static_cast<double>(content_height)) -
                   detail::kHalf;
      } else if (mode == ScaleMode::fill) {
        source_x =
          origin_x +
          ((static_cast<double>(x) + detail::kHalf) * visible_width / static_cast<double>(output_width)) -
          detail::kHalf;
        source_y =
          origin_y +
          ((static_cast<double>(y) + detail::kHalf) * visible_height / static_cast<double>(output_height)) -
          detail::kHalf;
      } else {
        source_x = ((static_cast<double>(x) + detail::kHalf) * static_cast<double>(image.width) /
                    static_cast<double>(output_width)) -
                   detail::kHalf;
        source_y = ((static_cast<double>(y) + detail::kHalf) * static_cast<double>(image.height) /
                    static_cast<double>(output_height)) -
                   detail::kHalf;
      }
      const auto values = sample_bilinear(source_x, source_y);
      const std::size_t base = static_cast<std::size_t>(x) * channel_count;
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        unit_to_sample(row, base + c, image.format, std::clamp(values.at(c), 0.0, 1.0));
      }
    }
  }
  image = std::move(*output);
  return {};
}

auto apply_color_matrix(Image& image, const ColorMatrix& matrix) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!is_rgb(image.format)) {
    return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                            SCANNER_DIAGNOSTIC_COLOR_MATRIX_REQUIRES_RGB,
                                            image.width,
                                            image.height,
                                            channels(image.format),
                                            0));
  }
  for (std::uint32_t y = 0; y < image.height; ++y) {
    auto const row = image.row(y);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const std::size_t base = static_cast<std::size_t>(x) * 3;
      const double r = sample_to_unit(row, base + 0, image.format);
      const double g = sample_to_unit(row, base + 1, image.format);
      const double b = sample_to_unit(row, base + 2, image.format);
      const std::array in{r, g, b};
      for (std::size_t row_index = 0; row_index < 3; ++row_index) {
        double out = 0.0;
        for (std::size_t column = 0; column < in.size(); ++column) {
          out += matrix.coefficients.at((row_index * 3U) + column) * in.at(column);
        }
        unit_to_sample(row, base + row_index, image.format, std::clamp(out, 0.0, 1.0));
      }
    }
  }
  return {};
}

auto apply_gamma(Image& image, const double gamma) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!(gamma > 0.0) || !std::isfinite(gamma)) {
    return std::unexpected(
      make_range_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_GAMMA_INVALID, gamma));
  }
  if (image.format == PixelFormat::binary1) {
    return {};
  }

  const double exponent = 1.0 / gamma;
  std::array<std::uint16_t, detail::kU16ValueCount> lut{};
  const bool lut_needed = is_16(image.format);
  if (lut_needed) {
    for (std::size_t i = 0; i < lut.size(); ++i) {
      lut.at(i) =
        clamp_u16(std::pow(static_cast<double>(i) / detail::kU16MaxReal, exponent) * detail::kU16MaxReal);
    }
  }
  for (std::uint32_t y = 0; y < image.height; ++y) {
    auto const row = image.row(y);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      for (std::uint32_t c = 0; c < channels(image.format); ++c) {
        const std::size_t index = (static_cast<std::size_t>(x) * channels(image.format)) + c;
        if (lut_needed) {
          const auto bytes = row.subspan(index * detail::kBytesPerU16, detail::kBytesPerU16);
          const auto raw = read_u16(bytes);
          write_u16(bytes, lut.at(raw));
        } else {
          auto& sample = detail::precondition_at(row, index);
          sample = b8(clamp_u8(std::pow(static_cast<double>(u8(sample)) / detail::kU8MaxReal, exponent) *
                               detail::kU8MaxReal));
        }
      }
    }
  }
  return {};
}

auto apply_unsharp_mask(Image& image, const double amount, const double radius) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!std::isfinite(amount) || amount < 0.0) {
    return std::unexpected(make_range_error(
      SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_UNSHARP_AMOUNT_INVALID, amount, 0.0, 0.0, false));
  }
  if (!std::isfinite(radius) || !(radius > 0.0) || radius > detail::kUnsharpRadiusMax) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_UNSHARP_RADIUS_INVALID,
                                            radius,
                                            0.0,
                                            detail::kUnsharpRadiusMax,
                                            true));
  }
  if (amount == 0.0 || image.format == PixelFormat::binary1) {
    return {};
  }

  const auto half_extent = static_cast<std::size_t>(std::ceil(3.0 * radius));
  const std::size_t kernel_size = (half_extent * 2U) + 1U;
  std::vector<double> kernel(kernel_size);
  const double inverse_two_sigma_squared = 1.0 / (2.0 * radius * radius);
  double kernel_sum = 0.0;
  for (std::size_t i = 0; i < kernel_size; ++i) {
    const auto offset =
      static_cast<double>(static_cast<std::ptrdiff_t>(i) - static_cast<std::ptrdiff_t>(half_extent));
    kernel.at(i) = std::exp(-(offset * offset) * inverse_two_sigma_squared);
    kernel_sum += kernel.at(i);
  }
  for (auto& weight : kernel) {
    weight /= kernel_sum;
  }

  Image original = image;
  const auto channel_count = channels(image.format);
  const std::size_t row_samples = static_cast<std::size_t>(image.width) * channel_count;
  const auto horizontal_blur = [&](const std::uint32_t source_y) -> std::vector<double> {
    std::vector blurred_row(row_samples, 0.0);
    const auto source_row = original.row(source_y);
    auto blurred_output = blurred_row.begin();
    for (std::uint32_t x = 0; x < image.width; ++x) {
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        double sum = 0.0;
        for (std::size_t k = 0; k < kernel_size; ++k) {
          const auto source_x =
            std::clamp<std::ptrdiff_t>(static_cast<std::ptrdiff_t>(x) + static_cast<std::ptrdiff_t>(k) -
                                         static_cast<std::ptrdiff_t>(half_extent),
                                       0,
                                       static_cast<std::ptrdiff_t>(image.width) - 1);
          sum += kernel.at(k) * sample_to_unit(source_row,
                                               (static_cast<std::size_t>(source_x) * channel_count) + c,
                                               image.format);
        }
        *blurred_output++ = sum;
      }
    }
    return blurred_row;
  };

  std::vector<std::vector<double>> blurred_rows(kernel_size);
  for (std::size_t i = 0; i < kernel_size; ++i) {
    const auto source_y =
      std::clamp<std::ptrdiff_t>(static_cast<std::ptrdiff_t>(i) - static_cast<std::ptrdiff_t>(half_extent),
                                 0,
                                 static_cast<std::ptrdiff_t>(image.height) - 1);
    blurred_rows.at(i) = horizontal_blur(static_cast<std::uint32_t>(source_y));
  }

  std::size_t head = 0;
  for (std::uint32_t y = 0; y < image.height; ++y) {
    auto const row = image.row(y);
    const auto original_row = original.row(y);
    for (std::size_t sample = 0; sample < row_samples; ++sample) {
      double blurred = 0.0;
      std::size_t ring_index = head;
      auto kernel_weight = kernel.begin();
      for (std::size_t k = 0; k < kernel_size; ++k) {
        const auto row_it = std::next(blurred_rows.begin(), static_cast<std::ptrdiff_t>(ring_index));
        blurred += *kernel_weight++ * *std::next(row_it->begin(), static_cast<std::ptrdiff_t>(sample));
        if (++ring_index == kernel_size) {
          ring_index = 0;
        }
      }
      const double center = sample_to_unit(original_row, sample, image.format);
      unit_to_sample(row, sample, image.format, std::clamp(center + (amount * (center - blurred)), 0.0, 1.0));
    }
    if (y + 1U < image.height) {
      // Replace the slot at the old head, then advance the ring.
      const std::size_t new_slot = head;
      if (++head == kernel_size) {
        head = 0;
      }
      const auto source_y = std::clamp<std::ptrdiff_t>(static_cast<std::ptrdiff_t>(y) + 1 +
                                                         static_cast<std::ptrdiff_t>(half_extent),
                                                       0,
                                                       static_cast<std::ptrdiff_t>(image.height) - 1);
      blurred_rows.at(new_slot) = horizontal_blur(static_cast<std::uint32_t>(source_y));
    }
  }
  return {};
}

auto apply_icc_profile(Image& image, const std::span<const std::byte> profile, const int rendering_intent)
  -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (profile.empty()) {
    return {};
  }
  if (!is_rgb(image.format)) {
    return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                            SCANNER_DIAGNOSTIC_ICC_TRANSFORM_REQUIRES_RGB,
                                            image.width,
                                            image.height,
                                            channels(image.format),
                                            0));
  }
  if (profile.size() > static_cast<std::size_t>(std::numeric_limits<cmsUInt32Number>::max())) {
    return std::unexpected(make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                           SCANNER_DIAGNOSTIC_ICC_PROFILE_TOO_LARGE,
                                           std::numeric_limits<cmsUInt32Number>::max(),
                                           profile.size()));
  }
  auto* const source = cmsCreate_sRGBProfile();
  auto* const target = cmsOpenProfileFromMem(profile.data(), static_cast<cmsUInt32Number>(profile.size()));
  if (source == nullptr || target == nullptr) {
    if (source != nullptr) {
      cmsCloseProfile(source);
    }
    if (target != nullptr) {
      cmsCloseProfile(target);
    }
    return std::unexpected(make_error(SCANNER_STATUS_IMAGE, SCANNER_DIAGNOSTIC_LCMS_PROFILE_OPEN_FAILED));
  }

  const bool sixteen = image.format == PixelFormat::rgb16;
  const auto pixel_count = static_cast<std::size_t>(image.width) * image.height;
  const cmsUInt32Number pixel_type = sixteen ? TYPE_RGB_16 : TYPE_RGB_8;
  auto* const transform = cmsCreateTransform(source,
                                             pixel_type,
                                             target,
                                             pixel_type,
                                             static_cast<cmsUInt32Number>(rendering_intent),
                                             cmsFLAGS_NOOPTIMIZE);
  if (transform == nullptr) {
    cmsCloseProfile(source);
    cmsCloseProfile(target);
    return std::unexpected(make_error(SCANNER_STATUS_IMAGE, SCANNER_DIAGNOSTIC_LCMS_TRANSFORM_FAILED));
  }

  if (sixteen) {
    const std::span pixel_bytes(image.pixels);
    std::vector<std::uint16_t> input(pixel_count * 3);
    for (std::size_t i = 0; i < input.size(); ++i) {
      input.at(i) = read_u16(pixel_bytes.subspan(i * detail::kBytesPerU16, detail::kBytesPerU16));
    }
    std::vector<std::uint16_t> output(input.size());
    cmsDoTransform(transform, input.data(), output.data(), static_cast<cmsUInt32Number>(pixel_count));
    for (std::size_t i = 0; i < output.size(); ++i) {
      write_u16(pixel_bytes.subspan(i * detail::kBytesPerU16, detail::kBytesPerU16), output.at(i));
    }
  } else {
    const std::span pixel_bytes(image.pixels);
    std::vector<std::uint8_t> input(pixel_count * 3);
    for (std::size_t i = 0; i < input.size(); ++i) {
      input.at(i) = u8(detail::precondition_at(pixel_bytes, i));
    }
    std::vector<std::uint8_t> output(input.size());
    cmsDoTransform(transform, input.data(), output.data(), static_cast<cmsUInt32Number>(pixel_count));
    for (std::size_t i = 0; i < output.size(); ++i) {
      detail::precondition_at(pixel_bytes, i) = b8(output.at(i));
    }
  }

  cmsDeleteTransform(transform);
  cmsCloseProfile(source);
  cmsCloseProfile(target);
  return {};
}

auto apply_tone_levels(Image& image, const std::array<ChannelTone, 3>& tones) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (image.format == PixelFormat::binary1) {
    return {};
  }
  for (const auto& [shadow_input, highlight_input, shadow_output, highlight_output, gamma] : tones) {
    if (!std::isfinite(shadow_input) || !std::isfinite(highlight_input) || !std::isfinite(shadow_output) ||
        !std::isfinite(highlight_output) || !std::isfinite(gamma) || shadow_input < 0.0 ||
        highlight_input > 1.0 || highlight_input <= shadow_input || shadow_output < 0.0 ||
        highlight_output > 1.0 || highlight_output <= shadow_output || !(gamma > 0.0)) {
      return std::unexpected(
        make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_TONE_LEVELS_INVALID));
    }
  }
  const auto is_identity = [](const ChannelTone& channel) -> bool {
    return channel.shadow_input == 0.0 && channel.highlight_input == 1.0 && channel.shadow_output == 0.0 &&
           channel.highlight_output == 1.0 && channel.gamma == 1.0;
  };
  if (is_identity(tones.front()) && is_identity(std::get<1>(tones)) && is_identity(tones.back())) {
    return {};
  }
  const auto channel_count = channels(image.format);
  for (std::uint32_t y = 0; y < image.height; ++y) {
    auto const row = image.row(y);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        const auto& [shadow_input, highlight_input, shadow_output, highlight_output, gamma] =
          tone_for_channel(tones, is_rgb(image.format), c);
        const std::size_t index = (static_cast<std::size_t>(x) * channel_count) + c;
        const double value = sample_to_unit(row, index, image.format);
        double normalized = (value - shadow_input) / (highlight_input - shadow_input);
        normalized = std::clamp(normalized, 0.0, 1.0);
        if (gamma != 1.0) {
          normalized = std::pow(normalized, 1.0 / gamma);
        }
        const double output = shadow_output + (normalized * (highlight_output - shadow_output));
        unit_to_sample(row, index, image.format, std::clamp(output, 0.0, 1.0));
      }
    }
  }
  return {};
}

auto apply_color_adjustments(Image& image, const ColorAdjustments& adjustments) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (image.format == PixelFormat::binary1) {
    return {};
  }
  const auto in_range = [](const double value) -> bool {
    return std::isfinite(value) && value >= -1.0 && value <= 1.0;
  };
  if (!in_range(adjustments.brightness) || !in_range(adjustments.contrast) ||
      !in_range(adjustments.saturation) || !std::ranges::all_of(adjustments.color_balance, in_range)) {
    return std::unexpected(
      make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_COLOR_ADJUSTMENTS_INVALID));
  }
  if (adjustments.brightness == 0.0 && adjustments.contrast == 0.0 && adjustments.saturation == 0.0 &&
      adjustments.color_balance == std::array{0.0, 0.0, 0.0}) {
    return {};
  }
  const bool rgb = is_rgb(image.format);
  const auto channel_count = channels(image.format);
  for (std::uint32_t y = 0; y < image.height; ++y) {
    auto const row = image.row(y);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const std::size_t base = static_cast<std::size_t>(x) * channel_count;
      std::array<double, 3> values{};
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        values.at(c) = sample_to_unit(row, base + c, image.format);
      }
      if (rgb) {
        const double luma = (detail::kRec709LumaRed * std::get<0>(values)) +
                            (detail::kRec709LumaGreen * std::get<1>(values)) +
                            (detail::kRec709LumaBlue * std::get<2>(values));
        for (std::uint32_t c = 0; c < 3; ++c) {
          double value = values.at(c) + (adjustments.brightness * detail::kColorBrightnessScale);
          value = ((value - detail::kHalf) * (1.0 + adjustments.contrast)) + detail::kHalf;
          value = luma + ((value - luma) * (1.0 + adjustments.saturation)) +
                  (adjustments.color_balance.at(c) * detail::kColorBalanceScale);
          unit_to_sample(row, base + c, image.format, std::clamp(value, 0.0, 1.0));
        }
      } else {
        double value = values.front() + (adjustments.brightness * detail::kColorBrightnessScale);
        value = ((value - detail::kHalf) * (1.0 + adjustments.contrast)) + detail::kHalf;
        unit_to_sample(row, base, image.format, std::clamp(value, 0.0, 1.0));
      }
    }
  }
  return {};
}

auto apply_descreen(Image& image, const double strength) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!std::isfinite(strength) || strength < 0.0 || strength > 1.0) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_DESCREEN_STRENGTH_INVALID,
                                            strength,
                                            0.0,
                                            1.0,
                                            true));
  }
  if (strength == 0.0 || image.format == PixelFormat::binary1) {
    return {};
  }
  const Image original = image;
  const auto channel_count = channels(image.format);
  for (std::uint32_t y = 0; y < image.height; ++y) {
    auto const row = image.row(y);
    const auto source_y0 = y == 0 ? 0U : y - 1U;
    const auto source_y1 = std::min(image.height - 1U, y + 1U);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const auto source_x0 = x == 0 ? 0U : x - 1U;
      const auto source_x1 = std::min(image.width - 1U, x + 1U);
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        std::array<double, detail::kNeighborhoodWindowSize> window{};
        std::size_t window_count = 0;
        for (auto yy = source_y0; yy <= source_y1; ++yy) {
          const auto source_row = original.row(yy);
          for (auto xx = source_x0; xx <= source_x1; ++xx) {
            window.at(window_count++) =
              sample_to_unit(source_row, (static_cast<std::size_t>(xx) * channel_count) + c, image.format);
          }
        }
        const auto window_view = std::span(window).first(window_count);
        std::ranges::sort(window_view);
        const double median = window.at(window_count / 2U);
        const std::size_t index = (static_cast<std::size_t>(x) * channel_count) + c;
        const double center = sample_to_unit(original.row(y), index, image.format);
        unit_to_sample(row, index, image.format, center + (strength * (median - center)));
      }
    }
  }
  return {};
}

auto apply_grain_reduction(Image& image, const double strength) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!std::isfinite(strength) || strength < 0.0 || strength > 1.0) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_GRAIN_REDUCTION_STRENGTH_INVALID,
                                            strength,
                                            0.0,
                                            1.0,
                                            true));
  }
  if (strength == 0.0 || image.format == PixelFormat::binary1) {
    return {};
  }
  const Image original = image;
  const auto channel_count = channels(image.format);
  for (std::uint32_t y = 0; y < image.height; ++y) {
    auto const row = image.row(y);
    const auto source_y0 = y == 0 ? 0U : y - 1U;
    const auto source_y1 = std::min(image.height - 1U, y + 1U);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const auto source_x0 = x == 0 ? 0U : x - 1U;
      const auto source_x1 = std::min(image.width - 1U, x + 1U);
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        const std::size_t index = (static_cast<std::size_t>(x) * channel_count) + c;
        const double center = sample_to_unit(original.row(y), index, image.format);
        double weighted_sum = 0.0;
        double weight_total = 0.0;
        for (auto yy = source_y0; yy <= source_y1; ++yy) {
          const auto source_row = original.row(yy);
          for (auto xx = source_x0; xx <= source_x1; ++xx) {
            const double neighbor =
              sample_to_unit(source_row, (static_cast<std::size_t>(xx) * channel_count) + c, image.format);
            const double difference = (neighbor - center) / kGrainReductionRange;
            const double weight = 1.0 / (1.0 + (difference * difference));
            weighted_sum += weight * neighbor;
            weight_total += weight;
          }
        }
        const double filtered = weighted_sum / weight_total;
        unit_to_sample(row, index, image.format, center + (strength * (filtered - center)));
      }
    }
  }
  return {};
}

auto apply_dust_removal(Image& image, const double strength) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!std::isfinite(strength) || strength < 0.0 || strength > 1.0) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_DUST_REMOVAL_STRENGTH_INVALID,
                                            strength,
                                            0.0,
                                            1.0,
                                            true));
  }
  if (strength == 0.0 || image.format == PixelFormat::binary1) {
    return {};
  }
  const Image original = image;
  const auto channel_count = channels(image.format);
  const double threshold = 0.18 - (0.12 * strength);
  for (std::uint32_t y = 0; y < image.height; ++y) {
    auto const row = image.row(y);
    const auto source_y0 = y == 0 ? 0U : y - 1U;
    const auto source_y1 = std::min(image.height - 1U, y + 1U);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const auto source_x0 = x == 0 ? 0U : x - 1U;
      const auto source_x1 = std::min(image.width - 1U, x + 1U);
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        std::array<double, detail::kNeighborhoodWindowSize> window{};
        std::size_t window_count = 0;
        for (auto yy = source_y0; yy <= source_y1; ++yy) {
          const auto source_row = original.row(yy);
          for (auto xx = source_x0; xx <= source_x1; ++xx) {
            window.at(window_count++) =
              sample_to_unit(source_row, (static_cast<std::size_t>(xx) * channel_count) + c, image.format);
          }
        }
        const auto window_view = std::span(window).first(window_count);
        std::ranges::sort(window_view);
        const double median = window.at(window_count / 2U);
        const std::size_t index = (static_cast<std::size_t>(x) * channel_count) + c;
        const double center = sample_to_unit(original.row(y), index, image.format);
        const double output =
          std::abs(center - median) > threshold ? center + (strength * (median - center)) : center;
        unit_to_sample(row, index, image.format, output);
      }
    }
  }
  return {};
}

auto apply_backlight_correction(Image& image, const double strength) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!std::isfinite(strength) || strength < 0.0 || strength > 1.0) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_BACKLIGHT_CORRECTION_STRENGTH_INVALID,
                                            strength,
                                            0.0,
                                            1.0,
                                            true));
  }
  if (strength == 0.0 || image.format == PixelFormat::binary1) {
    return {};
  }
  const auto channel_count = channels(image.format);
  const std::size_t total_pixels = static_cast<std::size_t>(image.width) * image.height;
  const std::size_t step = std::max<std::size_t>(1, total_pixels / 65536U);
  double sum = 0.0;
  std::size_t count = 0;
  for (std::size_t pixel = 0; pixel < total_pixels; pixel += step) {
    const auto y = static_cast<std::uint32_t>(pixel / image.width);
    const auto x = static_cast<std::uint32_t>(pixel % image.width);
    const auto row = image.row(y);
    if (is_rgb(image.format)) {
      const std::size_t base = static_cast<std::size_t>(x) * 3U;
      sum += (detail::kRec709LumaRed * sample_to_unit(row, base, image.format)) +
             (detail::kRec709LumaGreen * sample_to_unit(row, base + 1, image.format)) +
             (detail::kRec709LumaBlue * sample_to_unit(row, base + 2, image.format));
    } else {
      sum += sample_to_unit(row, x, image.format);
    }
    ++count;
  }
  if (count == 0) {
    return {};
  }
  const double mean = sum / static_cast<double>(count);
  if (!(mean > 0.0) || mean >= detail::kBacklightCorrectionMeanLimit) {
    return {};
  }
  const double exponent = std::clamp(
    std::log(detail::kBacklightCorrectionMeanLimit) / std::log(mean), detail::kBacklightExponentMin, 1.0);
  for (std::uint32_t y = 0; y < image.height; ++y) {
    auto const row = image.row(y);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        const std::size_t index = (static_cast<std::size_t>(x) * channel_count) + c;
        const double value = sample_to_unit(row, index, image.format);
        const double corrected = std::pow(std::max(value, 1.0e-6), exponent);
        unit_to_sample(row, index, image.format, value + (strength * (corrected - value)));
      }
    }
  }
  return {};
}

auto apply_auto_exposure(Image& image, const double strength) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!std::isfinite(strength) || strength < 0.0 || strength > 1.0) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_AUTO_EXPOSURE_STRENGTH_INVALID,
                                            strength,
                                            0.0,
                                            1.0,
                                            true));
  }
  if (strength == 0.0 || image.format == PixelFormat::binary1) {
    return {};
  }
  const auto channel_count = channels(image.format);
  const std::size_t total_pixels = static_cast<std::size_t>(image.width) * image.height;
  const std::size_t step = std::max<std::size_t>(1, total_pixels / 65536U);
  std::vector<double> samples;
  samples.reserve(std::min<std::size_t>(total_pixels, detail::kAutoExposureSampleLimit));
  for (std::size_t pixel = 0; pixel < total_pixels; pixel += step) {
    const auto y = static_cast<std::uint32_t>(pixel / image.width);
    const auto x = static_cast<std::uint32_t>(pixel % image.width);
    const auto row = image.row(y);
    if (is_rgb(image.format)) {
      const std::size_t base = static_cast<std::size_t>(x) * 3U;
      samples.push_back((detail::kRec709LumaRed * sample_to_unit(row, base, image.format)) +
                        (detail::kRec709LumaGreen * sample_to_unit(row, base + 1, image.format)) +
                        (detail::kRec709LumaBlue * sample_to_unit(row, base + 2, image.format)));
    } else {
      samples.push_back(sample_to_unit(row, x, image.format));
    }
  }
  if (samples.size() < 2) {
    return {};
  }
  std::ranges::sort(samples);
  const double low = samples.at(samples.size() / 100U);
  const double high = samples.at(samples.size() - 1U - (samples.size() / 100U));
  if (!(high - low > detail::kAutoExposureMinRange)) {
    return {};
  }
  const double scale = 1.0 / (high - low);
  for (std::uint32_t y = 0; y < image.height; ++y) {
    auto const row = image.row(y);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const std::size_t base = static_cast<std::size_t>(x) * channel_count;
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        const double original = sample_to_unit(row, base + c, image.format);
        const double stretched = std::clamp((original - low) * scale, 0.0, 1.0);
        unit_to_sample(row, base + c, image.format, original + (strength * (stretched - original)));
      }
    }
  }
  return {};
}

auto apply_color_restoration(Image& image, const double strength) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!std::isfinite(strength) || strength < 0.0 || strength > 1.0) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_COLOR_RESTORATION_STRENGTH_INVALID,
                                            strength,
                                            0.0,
                                            1.0,
                                            true));
  }
  if (strength == 0.0 || !is_rgb(image.format)) {
    return {};
  }
  const std::size_t total_pixels = static_cast<std::size_t>(image.width) * image.height;
  const std::size_t step = std::max<std::size_t>(1, total_pixels / 65536U);
  std::array<double, 3> sums{};
  std::size_t count = 0;
  for (std::size_t pixel = 0; pixel < total_pixels; pixel += step) {
    const auto y = static_cast<std::uint32_t>(pixel / image.width);
    const auto x = static_cast<std::uint32_t>(pixel % image.width);
    const auto row = image.row(y);
    const std::size_t base = static_cast<std::size_t>(x) * 3U;
    const std::array values{
      sample_to_unit(row, base, image.format),
      sample_to_unit(row, base + 1, image.format),
      sample_to_unit(row, base + 2, image.format),
    };
    if (const double luma = (detail::kRec709LumaRed * std::get<0>(values)) +
                            (detail::kRec709LumaGreen * std::get<1>(values)) +
                            (detail::kRec709LumaBlue * std::get<2>(values));
        luma > detail::kColorRestorationLumaThreshold) {
      for (std::size_t channel = 0; channel < values.size(); ++channel) {
        sums.at(channel) += values.at(channel);
      }
      ++count;
    }
  }
  if (count == 0) {
    return {};
  }
  const double target = (sums.front() + std::get<1>(sums) + sums.back()) / (3.0 * static_cast<double>(count));
  std::array<double, 3> gains{};
  for (std::size_t c = 0; c < 3; ++c) {
    const double mean = sums.at(c) / static_cast<double>(count);
    gains.at(c) =
      mean > detail::kUnitValueFloor
        ? std::clamp(target / mean, detail::kColorRestorationGainMin, detail::kColorRestorationGainMax)
        : 1.0;
  }
  for (std::uint32_t y = 0; y < image.height; ++y) {
    auto const row = image.row(y);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const std::size_t base = static_cast<std::size_t>(x) * 3U;
      for (std::size_t c = 0; c < 3; ++c) {
        const double value = sample_to_unit(row, base + c, image.format);
        unit_to_sample(row,
                       base + c,
                       image.format,
                       std::clamp(value * (1.0 + (strength * (gains.at(c) - 1.0))), 0.0, 1.0));
      }
    }
  }
  return {};
}

auto apply_auto_document_enhancement(Image& image, const double strength) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!std::isfinite(strength) || strength < 0.0 || strength > 1.0) {
    return std::unexpected(make_range_error(
      SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_ADE_STRENGTH_INVALID, strength, 0.0, 1.0, true));
  }
  if (strength == 0.0) {
    return {};
  }
  if (const auto exposure = apply_auto_exposure(image, strength); !exposure) {
    return exposure;
  }
  return apply_color_restoration(image, strength);
}

auto convert_to_grayscale(Image& image) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (image.format == PixelFormat::gray8 || image.format == PixelFormat::gray16) {
    return {};
  }
  if (image.format == PixelFormat::binary1) {
    return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                            SCANNER_DIAGNOSTIC_BINARY_ALREADY_SINGLE_CHANNEL,
                                            image.width,
                                            image.height,
                                            1,
                                            1));
  }
  if (!is_rgb(image.format)) {
    return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                            SCANNER_DIAGNOSTIC_GRAYSCALE_CONVERSION_REQUIRES_RGB,
                                            image.width,
                                            image.height,
                                            channels(image.format),
                                            0));
  }
  const bool sixteen = image.format == PixelFormat::rgb16;
  const auto output_format = sixteen ? PixelFormat::gray16 : PixelFormat::gray8;
  auto output = make_image(image.width, image.height, output_format);
  if (!output) {
    return std::unexpected(output.error());
  }
  for (std::uint32_t y = 0; y < image.height; ++y) {
    const auto source_row = image.row(y);
    auto const destination_row = output->row(y);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const std::size_t base = static_cast<std::size_t>(x) * 3U;
      if (sixteen) {
        const auto r = read_u16(source_row.subspan(base * detail::kBytesPerU16, detail::kBytesPerU16));
        const auto g = read_u16(source_row.subspan((base + 1U) * detail::kBytesPerU16, detail::kBytesPerU16));
        const auto b = read_u16(source_row.subspan((base + 2U) * detail::kBytesPerU16, detail::kBytesPerU16));
        const auto weighted = ((detail::kFixedLumaRedWeight * static_cast<std::uint32_t>(r)) +
                               (detail::kFixedLumaGreenWeight * static_cast<std::uint32_t>(g)) +
                               (detail::kFixedLumaBlueWeight * static_cast<std::uint32_t>(b))) >>
                              detail::kFixedLumaShift;
        const auto destination_offset = static_cast<std::size_t>(x) * detail::kBytesPerU16;
        write_u16(destination_row.subspan(destination_offset, detail::kBytesPerU16),
                  static_cast<std::uint16_t>(weighted));
      } else {
        const auto r = static_cast<std::uint32_t>(u8(detail::precondition_at(source_row, base)));
        const auto g = static_cast<std::uint32_t>(u8(detail::precondition_at(source_row, base + 1U)));
        const auto b = static_cast<std::uint32_t>(u8(detail::precondition_at(source_row, base + 2U)));
        detail::precondition_at(destination_row, x) = b8(
          static_cast<std::uint8_t>(((detail::kFixedLumaRedWeight * r) + (detail::kFixedLumaGreenWeight * g) +
                                     (detail::kFixedLumaBlueWeight * b)) >>
                                    detail::kFixedLumaShift));
      }
    }
  }
  image = std::move(*output);
  return {};
}

auto convert_to_binary(Image& image, const bool ordered) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (image.format == PixelFormat::binary1) {
    return {};
  }

  auto binary = make_image(image.width, image.height, PixelFormat::binary1);
  if (!binary) {
    return std::unexpected(binary.error());
  }

  const auto channel_count = channels(image.format);
  const auto sample_unit = [](const double v) -> double { return std::clamp(v, 0.0, 1.0); };
  const bool rgb = is_rgb(image.format);
  const auto error_count = detail::checked_add_size(static_cast<std::size_t>(image.width), 2U);
  if (!error_count) {
    return std::unexpected(make_image_error(SCANNER_STATUS_IMAGE,
                                            SCANNER_DIAGNOSTIC_IMAGE_SIZE_OVERFLOW,
                                            image.width,
                                            image.height,
                                            channel_count,
                                            0));
  }
  std::vector errors(*error_count, 0.0);
  std::vector next_errors(*error_count, 0.0);

  for (std::uint32_t y = 0; y < image.height; ++y) {
    auto const src_row = image.row(y);
    auto const dst_row = binary->row(y);
    if (ordered) {
      std::ranges::fill(errors, 0.0);
    }
    std::ranges::fill(next_errors, 0.0);
    auto errors_read = std::next(errors.begin());
    auto errors_write = std::next(errors.begin(), 2);
    auto next_left = next_errors.begin();
    auto next_center = std::next(next_errors.begin());
    auto next_right = std::next(next_errors.begin(), 2);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      double value = 0.0;
      if (rgb) {
        const std::size_t base = static_cast<std::size_t>(x) * 3;
        value = (detail::kRec709LumaRed * sample_to_unit(src_row, base, image.format)) +
                (detail::kRec709LumaGreen * sample_to_unit(src_row, base + 1, image.format)) +
                (detail::kRec709LumaBlue * sample_to_unit(src_row, base + 2, image.format));
      } else {
        value = sample_to_unit(src_row, static_cast<std::size_t>(x) * channel_count, image.format);
      }
      value = sample_unit(value + (ordered ? 0.0 : *errors_read));
      double threshold = detail::kBinaryThreshold;
      if (ordered) {
        threshold = ordered_dither_threshold(PixelPosition{.x = x, .y = y});
      }
      const bool bit = value >= threshold;
      if (bit) {
        auto& destination = detail::precondition_at(dst_row, x / detail::kBitsPerByte);
        destination =
          static_cast<Byte>(u8(destination) | static_cast<std::uint8_t>(detail::kPackedBitHighMask >>
                                                                        (x & detail::kPackedBitIndexMask)));
      }
      if (!ordered) {
        const double quantized = bit ? 1.0 : 0.0;
        const double error = value - quantized;
        *errors_write += error * detail::kFloydSteinbergRight;
        *next_left += error * detail::kFloydSteinbergDownLeft;
        *next_center += error * detail::kFloydSteinbergDown;
        *next_right += error * detail::kFloydSteinbergDownRight;
      }
      ++errors_read;
      ++errors_write;
      ++next_left;
      ++next_center;
      ++next_right;
    }
    if (!ordered) {
      errors = next_errors;
    }
  }
  image = std::move(*binary);
  return {};
}

namespace {

[[nodiscard]] auto apply_geometry_pipeline_stage(Image& image, const PipelineOptions& options)
  -> Result<void> {
  if (auto output_size = pipeline_output_size(image.width, image.height, options.geometry); !output_size) {
    return std::unexpected(output_size.error());
  }
  if (const auto crop_result = apply_crop(image, options.geometry.crop); !crop_result) {
    return std::unexpected(crop_result.error());
  }
  if (options.geometry.output_width != 0 || options.geometry.output_height != 0) {
    if (const auto resize_result = apply_resize(
          image, options.geometry.output_width, options.geometry.output_height, options.geometry.scale_mode);
        !resize_result) {
      return std::unexpected(resize_result.error());
    }
  }
  return {};
}

[[nodiscard]] auto apply_color_pipeline_stage(Image& image, const PipelineOptions& options) -> Result<void> {
  if (options.color_matrix) {
    if (const auto result = apply_color_matrix(image, *options.color_matrix); !result) {
      return std::unexpected(result.error());
    }
  }
  if (!options.icc_profile.empty()) {
    if (const auto result = apply_icc_profile(image, options.icc_profile, options.icc_rendering_intent);
        !result) {
      return std::unexpected(result.error());
    }
  }
  return {};
}

[[nodiscard]] auto apply_enhancement_pipeline_stage(Image& image, const PipelineOptions& options)
  -> Result<void> {
  if (const auto result = apply_background_normalization(image, options.enhancement.background_normalization);
      !result) {
    return std::unexpected(result.error());
  }
  if (options.enhancement.auto_exposure != 0.0) {
    if (const auto result = apply_auto_exposure(image, options.enhancement.auto_exposure); !result) {
      return std::unexpected(result.error());
    }
  }
  if (options.enhancement.backlight_correction != 0.0) {
    if (const auto result = apply_backlight_correction(image, options.enhancement.backlight_correction);
        !result) {
      return std::unexpected(result.error());
    }
  }
  if (options.enhancement.color_restoration != 0.0) {
    if (const auto result = apply_color_restoration(image, options.enhancement.color_restoration); !result) {
      return std::unexpected(result.error());
    }
  }
  if (options.enhancement.ade != 0.0) {
    if (const auto result = apply_auto_document_enhancement(image, options.enhancement.ade); !result) {
      return std::unexpected(result.error());
    }
  }
  if (options.enhancement.descreen != 0.0) {
    if (const auto result = apply_descreen(image, options.enhancement.descreen); !result) {
      return std::unexpected(result.error());
    }
  }
  if (options.enhancement.dust_removal != 0.0) {
    if (const auto result = apply_dust_removal(image, options.enhancement.dust_removal); !result) {
      return std::unexpected(result.error());
    }
  }
  if (options.enhancement.grain_reduction != 0.0) {
    if (const auto result = apply_grain_reduction(image, options.enhancement.grain_reduction); !result) {
      return std::unexpected(result.error());
    }
  }
  return {};
}

[[nodiscard]] auto apply_tonal_pipeline_stage(Image& image, const PipelineOptions& options) -> Result<void> {
  if (const auto gamma_result = apply_gamma(image, options.gamma); !gamma_result) {
    return std::unexpected(gamma_result.error());
  }
  if (const auto tone_result = apply_tone_levels(image, options.tone); !tone_result) {
    return std::unexpected(tone_result.error());
  }
  if (const auto color_result = apply_color_adjustments(image, options.color_adjustments); !color_result) {
    return std::unexpected(color_result.error());
  }
  if (const auto sharpen_result = apply_unsharp_mask(image, options.unsharp_amount, options.unsharp_radius);
      !sharpen_result) {
    return std::unexpected(sharpen_result.error());
  }
  if (options.output_color_mode == ColorMode::grayscale) {
    if (const auto gray_result = convert_to_grayscale(image); !gray_result) {
      return std::unexpected(gray_result.error());
    }
  }
  if (options.output_color_mode == ColorMode::binary) {
    if (const auto binary_result = convert_to_binary(image, options.ordered_dither); !binary_result) {
      return std::unexpected(binary_result.error());
    }
  }
  return {};
}

} // namespace

auto apply_image_pipeline(Image image, const PipelineOptions& options) -> Result<Image> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (options.dark_levels.has_value() != options.white_levels.has_value()) {
    return std::unexpected(
      make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_DARK_WHITE_LEVELS_PAIR_REQUIRED));
  }
  if (options.dark_levels) {
    if (const auto result = apply_calibration(image, *options.dark_levels, *options.white_levels); !result) {
      return std::unexpected(result.error());
    }
  }
  if (options.calibration_enabled && options.shading_map) {
    if (const auto result = apply_shading_map(image, *options.shading_map, options.calibration_strength);
        !result) {
      return std::unexpected(result.error());
    }
  }
  if (const auto result = apply_geometry_pipeline_stage(image, options); !result) {
    return std::unexpected(result.error());
  }
  if (const auto result = apply_color_pipeline_stage(image, options); !result) {
    return std::unexpected(result.error());
  }
  if (const auto result = apply_enhancement_pipeline_stage(image, options); !result) {
    return std::unexpected(result.error());
  }
  if (const auto result = apply_tonal_pipeline_stage(image, options); !result) {
    return std::unexpected(result.error());
  }
  return image;
}

} // namespace scanner::core
