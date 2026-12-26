#ifndef SCANNER_CORE_DETAIL_IMAGE_MATH_HPP
#define SCANNER_CORE_DETAIL_IMAGE_MATH_HPP

#include "scanner/core/detail/numeric.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace scanner::core::detail {

inline constexpr double kRec709LumaRed = 0.2126;
inline constexpr double kRec709LumaGreen = 0.7152;
inline constexpr double kRec709LumaBlue = 0.0722;
inline constexpr float kRec709LumaRedF = 0.2126F;
inline constexpr float kRec709LumaGreenF = 0.7152F;
inline constexpr float kRec709LumaBlueF = 0.0722F;

inline constexpr double kCropBoundsEpsilon = 1.0e-9;
inline constexpr double kAutoExposureMinRange = 0.02;
inline constexpr double kBacklightCorrectionMeanLimit = 0.55;
inline constexpr double kBacklightExponentMin = 0.35;
inline constexpr double kColorRestorationLumaThreshold = 0.35;
inline constexpr double kColorRestorationGainMin = 0.5;
inline constexpr double kColorRestorationGainMax = 2.0;
inline constexpr double kUnsharpRadiusMax = 64.0;
inline constexpr double kColorBrightnessScale = 0.5;
inline constexpr double kColorBalanceScale = 0.25;
inline constexpr double kGrainReductionRange = 0.08;

inline constexpr float kSmoothstepQuadraticCoefficient = 2.0F;
inline constexpr float kSmoothstepCubicCoefficient = 3.0F;
inline constexpr float kBackgroundTileSelectionFraction = 0.75F;
inline constexpr float kBackgroundSelectedFractionReference = 0.20F;
inline constexpr float kBackgroundKernelCenter = 20.0F;
inline constexpr float kBackgroundKernelAdjacent = 15.0F;
inline constexpr float kBackgroundKernelDistanceTwo = 6.0F;
inline constexpr float kBackgroundKernelFallback = 1.0F;
inline constexpr float kBackgroundNormalizationTarget = 0.98F;
inline constexpr float kBackgroundNormalizationMinReference = 0.20F;
inline constexpr float kBackgroundTileScaleMin = 0.5F;
inline constexpr float kBackgroundTileScaleMax = 2.0F;
inline constexpr std::uint32_t kBackgroundAutoTileDivisor = 64U;
inline constexpr std::uint32_t kBackgroundTileSizeMin = 8U;
inline constexpr std::uint32_t kBackgroundTileSizeBaseMax = 96U;
inline constexpr std::uint32_t kBackgroundTileSizeMax = 192U;
inline constexpr float kBackgroundRefineColorSigmaMin = 0.06F;
inline constexpr float kBackgroundRefineColorSigmaMax = 0.20F;
inline constexpr float kBackgroundRefineFillConfidence = 0.35F;
inline constexpr std::int32_t kBackgroundSupportRadius = 2;
inline constexpr float kBackgroundStrongSeedDensity = 0.45F;
inline constexpr float kBackgroundNearDensityLow = 0.035F;
inline constexpr float kBackgroundNearDensityHigh = 0.15F;
inline constexpr float kBackgroundFarDensityLow = 0.14F;
inline constexpr float kBackgroundFarDensityHigh = 0.34F;
inline constexpr float kBackgroundLumaRatio = 0.65F;
inline constexpr float kBackgroundChromaLimit = 0.32F;
inline constexpr float kBackgroundToleranceMidpoint = 0.5F;
inline constexpr float kBackgroundLumaToleranceRange = 0.30F;
inline constexpr float kBackgroundChromaToleranceRange = 0.32F;
inline constexpr float kBackgroundStrongSeedProtectionRange = 0.20F;
inline constexpr float kBackgroundNearDensityLowProtectionRange = 0.05F;
inline constexpr float kBackgroundNearDensityHighProtectionRange = 0.14F;
inline constexpr float kBackgroundFarDensityLowProtectionRange = 0.16F;
inline constexpr float kBackgroundFarDensityHighProtectionRange = 0.24F;
inline constexpr float kBackgroundSampleWeightFloor = 0.02F;
inline constexpr float kBackgroundSumWeightFloor = 1.0e-8F;

[[nodiscard]] constexpr auto background_luma_ratio(const float color_tolerance) noexcept -> float {
  return kBackgroundLumaRatio +
         ((kBackgroundToleranceMidpoint - color_tolerance) * kBackgroundLumaToleranceRange);
}

[[nodiscard]] constexpr auto background_chroma_limit(const float color_tolerance) noexcept -> float {
  return kBackgroundChromaLimit +
         ((color_tolerance - kBackgroundToleranceMidpoint) * kBackgroundChromaToleranceRange);
}

[[nodiscard]] constexpr auto background_strong_seed_density(const float ink_protection) noexcept -> float {
  return kBackgroundStrongSeedDensity +
         ((kBackgroundToleranceMidpoint - ink_protection) * kBackgroundStrongSeedProtectionRange);
}

[[nodiscard]] constexpr auto background_near_density_low(const float ink_protection) noexcept -> float {
  return kBackgroundNearDensityLow +
         ((kBackgroundToleranceMidpoint - ink_protection) * kBackgroundNearDensityLowProtectionRange);
}

[[nodiscard]] constexpr auto background_near_density_high(const float ink_protection) noexcept -> float {
  return kBackgroundNearDensityHigh +
         ((kBackgroundToleranceMidpoint - ink_protection) * kBackgroundNearDensityHighProtectionRange);
}

[[nodiscard]] constexpr auto background_far_density_low(const float ink_protection) noexcept -> float {
  return kBackgroundFarDensityLow +
         ((kBackgroundToleranceMidpoint - ink_protection) * kBackgroundFarDensityLowProtectionRange);
}

[[nodiscard]] constexpr auto background_far_density_high(const float ink_protection) noexcept -> float {
  return kBackgroundFarDensityHigh +
         ((kBackgroundToleranceMidpoint - ink_protection) * kBackgroundFarDensityHighProtectionRange);
}

[[nodiscard]] inline auto background_refine_color_sigma(const float smoothing) noexcept -> float {
  return kBackgroundRefineColorSigmaMin +
         ((kBackgroundRefineColorSigmaMax - kBackgroundRefineColorSigmaMin) * smoothing);
}

[[nodiscard]] inline auto background_tile_size(
  const std::uint32_t width,
  const std::uint32_t height, // NOLINT(bugprone-easily-swappable-parameters) -- minimum is symmetric.
  const double scale) noexcept -> std::uint32_t {
  const std::uint32_t short_side = std::min(width, height);
  const std::uint32_t base =
    std::clamp(short_side / kBackgroundAutoTileDivisor, kBackgroundTileSizeMin, kBackgroundTileSizeBaseMax);
  const auto scaled = static_cast<std::uint32_t>(std::lround(static_cast<double>(base) * scale));
  return std::clamp(scaled, kBackgroundTileSizeMin, kBackgroundTileSizeMax);
}

inline constexpr std::uint32_t kOrderedDitherMatrixSize = 4U;
inline constexpr std::uint32_t kOrderedDitherMask = 3U;
inline constexpr double kOrderedDitherLevels = 16.0;
inline constexpr double kOrderedDitherOffset = 0.5;
inline constexpr double kBinaryThreshold = 0.5;
inline constexpr double kFloydSteinbergRight = 7.0 / 16.0;
inline constexpr double kFloydSteinbergDownLeft = 3.0 / 16.0;
inline constexpr double kFloydSteinbergDown = 5.0 / 16.0;
inline constexpr double kFloydSteinbergDownRight = 1.0 / 16.0;
inline constexpr std::uint32_t kPackedBitHighMask = 0x80U;
inline constexpr std::uint32_t kPackedBitIndexMask = 7U;

inline constexpr std::uint32_t kFixedLumaRedWeight = 25U;
inline constexpr std::uint32_t kFixedLumaGreenWeight = 78U;
inline constexpr std::uint32_t kFixedLumaBlueWeight = 25U;
inline constexpr unsigned kFixedLumaShift = 7U;

inline constexpr std::size_t kColorMatrixCoefficientCount = 9U;
inline constexpr std::size_t kNeighborhoodWindowSize = 9U;
inline constexpr std::size_t kAutoExposureSampleLimit = kU16ValueCount;

} // namespace scanner::core::detail

#endif // SCANNER_CORE_DETAIL_IMAGE_MATH_HPP
