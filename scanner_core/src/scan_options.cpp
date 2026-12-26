#include "scanner/core/scan_options.hpp"
#include "scanner/core/detail/v30se_constants.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/types.hpp"
#include "scanner/scanner_diagnostics.h"

#include <algorithm>
#include <array>
#include <expected>
#include <string_view>

namespace scanner::core {

auto color_mode_name(const ColorMode mode) noexcept -> std::string_view {
  switch (mode) {
  case ColorMode::rgb:
    return "rgb";
  case ColorMode::grayscale:
    return "grayscale";
  case ColorMode::binary:
    return "binary";
  }
  return "unknown";
}

auto validate_scan_options(const ScanOptions& options) -> Result<void> {
  if (options.width == 0 || options.height == 0) {
    return std::unexpected(make_scan_geometry_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                                    SCANNER_DIAGNOSTIC_INVALID_SCAN_DIMENSIONS,
                                                    options.x_dpi,
                                                    options.y_dpi,
                                                    options.left,
                                                    options.top,
                                                    options.width,
                                                    options.height));
  }
  if (options.block_lines == 0) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_INVALID_BLOCK_LINES,
                                            options.block_lines,
                                            1.0,
                                            static_cast<double>(detail::kMaxBlockLines),
                                            true));
  }
  if (options.x_dpi != options.y_dpi) {
    return std::unexpected(make_scan_geometry_error(SCANNER_STATUS_NOT_SUPPORTED,
                                                    SCANNER_DIAGNOSTIC_NON_SQUARE_DPI,
                                                    options.x_dpi,
                                                    options.y_dpi,
                                                    options.left,
                                                    options.top,
                                                    options.width,
                                                    options.height));
  }
  if (std::ranges::find(detail::kSupportedDpis, options.x_dpi) == detail::kSupportedDpis.end()) {
    return std::unexpected(
      make_range_error(SCANNER_STATUS_NOT_SUPPORTED, SCANNER_DIAGNOSTIC_UNSUPPORTED_DPI, options.x_dpi));
  }
  if (options.left > detail::kMaxScanCoordinate || options.top > detail::kMaxScanCoordinate ||
      options.width > detail::kMaxScanCoordinate || options.height > detail::kMaxScanCoordinate) {
    return std::unexpected(make_scan_geometry_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                                    SCANNER_DIAGNOSTIC_SCAN_COORDINATES_OUT_OF_RANGE,
                                                    options.x_dpi,
                                                    options.y_dpi,
                                                    options.left,
                                                    options.top,
                                                    options.width,
                                                    options.height));
  }
  return {};
}

} // namespace scanner::core
