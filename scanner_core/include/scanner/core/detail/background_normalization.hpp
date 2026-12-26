#ifndef SCANNER_CORE_DETAIL_BACKGROUND_NORMALIZATION_HPP
#define SCANNER_CORE_DETAIL_BACKGROUND_NORMALIZATION_HPP

#include "scanner/core/detail/image_math.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>
#include <utility>

namespace scanner::core::detail {

/** @brief Per-tile paper color estimate and evidence confidence. */
struct BackgroundTileSample {
  float red{1.0F};
  float green{1.0F};
  float blue{1.0F};
  float weight{0.0F};
};

/** @brief Rec. 709 luma of a tile color. */
[[nodiscard]] constexpr auto background_luma(const BackgroundTileSample& sample) noexcept -> float {
  return (kRec709LumaRedF * sample.red) + (kRec709LumaGreenF * sample.green) +
         (kRec709LumaBlueF * sample.blue);
}

/** @brief Maximum minus minimum tile channel value. */
[[nodiscard]] constexpr auto background_chroma(const BackgroundTileSample& sample) noexcept -> float {
  return std::max({sample.red, sample.green, sample.blue}) -
         std::min({sample.red, sample.green, sample.blue});
}

/** @brief Smoothstep over a possibly empty threshold interval. */
[[nodiscard]] inline auto
background_smoothstep(const float edge0, const float edge1, const float value) noexcept -> float {
  if (!(edge1 > edge0)) {
    return value >= edge1 ? 1.0F : 0.0F;
  }
  const float t = std::clamp((value - edge0) / (edge1 - edge0), 0.0F, 1.0F);
  return t * t * (kSmoothstepCubicCoefficient - (kSmoothstepQuadraticCoefficient * t));
}

/** @brief Symmetric binomial-like weight for a one-dimensional tile offset. */
[[nodiscard]] constexpr auto background_kernel_weight(const std::int32_t offset) noexcept -> float {
  const auto distance = offset < 0 ? -offset : offset;
  if (distance == 0) {
    return kBackgroundKernelCenter;
  }
  if (distance == 1) {
    return kBackgroundKernelAdjacent;
  }
  if (distance == 2) {
    return kBackgroundKernelDistanceTwo;
  }
  return kBackgroundKernelFallback;
}

[[nodiscard]] inline auto background_refine_color_weight(const BackgroundTileSample& center,
                                                         const BackgroundTileSample& sample,
                                                         const float inverse_sigma) noexcept -> float {
  if (!(center.weight > 0.0F)) {
    return 1.0F;
  }
  const float red_difference = std::abs(sample.red - center.red);
  const float green_difference = std::abs(sample.green - center.green);
  const float blue_difference = std::abs(sample.blue - center.blue);
  const float color_difference = std::max({red_difference, green_difference, blue_difference});
  const float scaled_difference = color_difference * inverse_sigma;
  return 1.0F / (1.0F + (scaled_difference * scaled_difference));
}

struct BackgroundRefineContext {
  std::span<const BackgroundTileSample> source;
  std::span<BackgroundTileSample> destination;
  std::uint32_t tile_columns{};
  std::uint32_t tile_rows{};
  float smoothing{};
  float inverse_sigma{};
};

inline void refine_background_tile(const BackgroundRefineContext& context, const std::size_t tile_index) {
  constexpr std::int32_t kRefineRadius = 2;
  const auto tile_x = static_cast<std::uint32_t>(tile_index % context.tile_columns);
  const auto tile_y = static_cast<std::uint32_t>(tile_index / context.tile_columns);
  const BackgroundTileSample& center = precondition_at(context.source, tile_index);
  auto& [red, green, blue, weight] = precondition_at(context.destination, tile_index);
  float sum_red = 0.0F;
  float sum_green = 0.0F;
  float sum_blue = 0.0F;
  float sum_weight = 0.0F;
  for (std::int32_t dy = -kRefineRadius; dy <= kRefineRadius; ++dy) {
    const std::int32_t y = static_cast<std::int32_t>(tile_y) + dy;
    if (y < 0 || std::cmp_greater_equal(y, context.tile_rows)) {
      continue;
    }
    for (std::int32_t dx = -kRefineRadius; dx <= kRefineRadius; ++dx) {
      const std::int32_t x = static_cast<std::int32_t>(tile_x) + dx;
      if (x < 0 || std::cmp_greater_equal(x, context.tile_columns)) {
        continue;
      }
      const BackgroundTileSample& sample = precondition_at(
        context.source, (static_cast<std::size_t>(y) * context.tile_columns) + static_cast<std::size_t>(x));
      if (!(sample.weight > 0.0F)) {
        continue;
      }
      const float color_weight = background_refine_color_weight(center, sample, context.inverse_sigma);
      const float spatial_weight = background_kernel_weight(dx) * background_kernel_weight(dy);
      const float final_weight = sample.weight * spatial_weight * color_weight;
      sum_red += sample.red * final_weight;
      sum_green += sample.green * final_weight;
      sum_blue += sample.blue * final_weight;
      sum_weight += final_weight;
    }
  }
  if (!(sum_weight > kBackgroundSumWeightFloor)) {
    return;
  }
  const float inverse = 1.0F / sum_weight;
  const float average_red = sum_red * inverse;
  const float average_green = sum_green * inverse;
  const float average_blue = sum_blue * inverse;
  if (center.weight > 0.0F) {
    red = center.red + (context.smoothing * (average_red - center.red));
    green = center.green + (context.smoothing * (average_green - center.green));
    blue = center.blue + (context.smoothing * (average_blue - center.blue));
  } else {
    red = average_red;
    green = average_green;
    blue = average_blue;
  }
  weight = center.weight;
}

/**
 * @brief Smooths a tile background map while preserving strong color boundaries.
 * @details Each tile blends toward a radius-2 color-weighted neighborhood. The spatial kernel
 * matches the existing tile fill kernel, while `1 / (1 + (color_distance / sigma)^2)` lowers the
 * contribution of nearby tiles that belong to a different paper tone. Tiles without evidence are
 * still allowed to use neighboring evidence, while their own confidence is retained in alpha.
 * @param source Input tile field.
 * @param destination Output tile field; must have the same size as `source`.
 * @param tile_columns Number of tile columns.
 * @param tile_rows Number of tile rows.
 * @param smoothing Blend strength in [0, 1]. Zero copies `source` unchanged.
 */
inline void refine_background_tiles(const std::span<const BackgroundTileSample> source,
                                    const std::span<BackgroundTileSample> destination,
                                    const std::uint32_t tile_columns,
                                    const std::uint32_t tile_rows,
                                    const float smoothing) {
  std::ranges::copy(source, destination.begin());
  if (source.empty() || destination.size() != source.size() || tile_columns == 0U || tile_rows == 0U ||
      !(smoothing > 0.0F)) {
    return;
  }
  if (const std::uint64_t tile_count = static_cast<std::uint64_t>(tile_columns) * tile_rows;
      std::cmp_not_equal(tile_count, source.size())) {
    return;
  }

  const float color_sigma = background_refine_color_sigma(smoothing);
  const BackgroundRefineContext context{
    .source = source,
    .destination = destination,
    .tile_columns = tile_columns,
    .tile_rows = tile_rows,
    .smoothing = smoothing,
    .inverse_sigma = 1.0F / color_sigma,
  };
  for (std::size_t tile_index = 0; tile_index < source.size(); ++tile_index) {
    refine_background_tile(context, tile_index);
  }
}

} // namespace scanner::core::detail

#endif // SCANNER_CORE_DETAIL_BACKGROUND_NORMALIZATION_HPP
