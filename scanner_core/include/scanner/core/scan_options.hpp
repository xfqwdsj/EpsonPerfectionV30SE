#ifndef SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_SCAN_OPTIONS_HPP
#define SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_SCAN_OPTIONS_HPP

#include "scanner/core/configuration_defaults.hpp"
#include "scanner/core/detail/image_math.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/types.hpp"

#include <array>
#include <cstdint>
#include <string_view>

namespace scanner::core {

/**
 * @brief Platform-independent hardware capture geometry and color-mode request.
 * @details `mode` selects the device capture mode. `binary` requests the device's monochrome
 * capture format and returns unthresholded samples; final grayscale, binary packing, and dithering
 * belong to `PipelineOptions`.
 */
struct ScanOptions {
  ColorMode mode{defaults::kScanDefaults.color_mode};
  BitDepth bit_depth{defaults::kScanDefaults.bit_depth};
  std::uint16_t x_dpi{defaults::kScanDefaults.dpi};
  std::uint16_t y_dpi{defaults::kScanDefaults.dpi};
  std::uint32_t left{defaults::kScanDefaults.left};
  std::uint32_t top{defaults::kScanDefaults.top};
  std::uint32_t width{defaults::kScanDefaults.width};
  std::uint32_t height{defaults::kScanDefaults.height};
  std::uint8_t block_lines{defaults::kScanDefaults.block_lines};
};

/** @brief Row-major 3x3 color matrix for RGB input and output. */
struct ColorMatrix {
  std::array<double, detail::kColorMatrixCoefficientCount> coefficients{
    1.0,
    0.0,
    0.0,
    0.0,
    1.0,
    0.0,
    0.0,
    0.0,
    1.0,
  };
};

/**
 * @brief Returns the stable lowercase name of a color mode.
 * @param mode Color mode.
 * @return Stable name view.
 */
[[nodiscard]] auto color_mode_name(ColorMode mode) noexcept -> std::string_view;

/**
 * @brief Returns the number of bytes per sample for a bit depth.
 * @param depth Sample bit depth.
 * @return 1 or 2.
 */
[[nodiscard]] constexpr auto bytes_per_sample(const BitDepth depth) noexcept -> std::uint8_t {
  return depth == BitDepth::sixteen ? 2 : 1;
}

/**
 * @brief Validates scan option combinations.
 * @param options Scan options.
 * @return Success or a specific validation error.
 */
[[nodiscard]] auto validate_scan_options(const ScanOptions& options) -> Result<void>;

} // namespace scanner::core

#endif // SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_SCAN_OPTIONS_HPP
