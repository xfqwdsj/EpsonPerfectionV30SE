#ifndef SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_CONFIGURATION_DEFAULTS_HPP
#define SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_CONFIGURATION_DEFAULTS_HPP

#include "scanner/core/types.hpp"

#include <array>
#include <cstdint>
#include <string_view>

namespace scanner::core::defaults {

/** @brief Tenths of a millimetre in one inch; used for exact paper conversion. */
inline constexpr std::uint32_t kMillimetersTenthsPerInch = 254U;
/** @brief Tenths of a millimetre in one millimetre. */
inline constexpr std::uint32_t kMillimetersTenthsPerMillimeter = 10U;
/** @brief Millimetres in one inch, derived from the paper conversion unit. */
inline constexpr double kMillimetersPerInch =
  static_cast<double>(kMillimetersTenthsPerInch) / static_cast<double>(kMillimetersTenthsPerMillimeter);

/**
 * @brief Converts a paper dimension in tenths of a millimetre to rounded pixels at a DPI.
 * @param mm_tenths Paper dimension in tenths of a millimetre.
 * @param dpi Scan resolution in dots per inch.
 * @return Rounded pixel dimension.
 */
[[nodiscard]] consteval auto paper_mm_tenths_to_pixels(const std::uint32_t mm_tenths,
                                                       const std::uint32_t dpi) noexcept -> std::uint32_t {
  const auto scaled = mm_tenths * dpi;
  const auto whole = scaled / kMillimetersTenthsPerInch;
  const auto remainder = scaled % kMillimetersTenthsPerInch;
  return whole + (remainder >= (kMillimetersTenthsPerInch / 2U) ? 1U : 0U);
}

/**
 * @brief Converts a paper dimension in tenths of a millimetre to inches.
 * @param mm_tenths Paper dimension in tenths of a millimetre.
 * @return Dimension in inches.
 */
[[nodiscard]] constexpr auto paper_mm_tenths_to_inches(const std::uint32_t mm_tenths) noexcept -> double {
  return static_cast<double>(mm_tenths) / static_cast<double>(kMillimetersTenthsPerMillimeter) /
         kMillimetersPerInch;
}

/** @brief Stable built-in paper identity and physical dimensions. */
struct PaperDefaults {
  /** @brief Stable identifier used in settings and recipes. */
  std::string_view id;
  /** @brief Human-readable paper name. */
  std::string_view name;
  /** @brief Width in tenths of a millimetre. */
  std::uint32_t width_mm_tenths;
  /** @brief Height in tenths of a millimetre. */
  std::uint32_t height_mm_tenths;
};

/** @brief A4 paper default: 210 x 297 mm. */
inline constexpr PaperDefaults kPaperA4{
  .id = "builtin.a4",
  .name = "A4",
  .width_mm_tenths = 2100U,
  .height_mm_tenths = 2970U,
};
/** @brief US Letter paper default: 8.5 x 11 in. */
inline constexpr PaperDefaults kPaperLetter{
  .id = "builtin.letter",
  .name = "US Letter",
  .width_mm_tenths = 2159U,
  .height_mm_tenths = 2794U,
};
/** @brief 4 x 6 inch photo paper default. */
inline constexpr PaperDefaults kPaperPhoto4x6{
  .id = "builtin.photo4x6",
  .name = "4×6 Photo",
  .width_mm_tenths = 1016U,
  .height_mm_tenths = 1524U,
};
/** @brief Built-in paper catalog in display order. */
inline constexpr std::array kBuiltinPapers{
  kPaperA4,
  kPaperLetter,
  kPaperPhoto4x6,
};
/** @brief Default scan-area paper. */
inline constexpr PaperDefaults kDefaultScanPaper{kPaperA4};
/** @brief Default post-process output paper. */
inline constexpr PaperDefaults kDefaultTargetPaper{kPaperA4};
/** @brief Default scan resolution in dots per inch. */
inline constexpr std::uint16_t kDefaultScanDpi = 300U;

/** @brief User-facing scan configuration defaults. */
struct ScanDefaults {
  /** @brief Requested capture color mode. */
  ColorMode color_mode{ColorMode::rgb};
  /** @brief Requested capture sample depth. */
  BitDepth bit_depth{BitDepth::eight};
  /** @brief Square scan resolution in dots per inch. */
  std::uint16_t dpi{kDefaultScanDpi};
  /** @brief Paper used to derive default capture dimensions. */
  PaperDefaults paper{kDefaultScanPaper};
  /** @brief Default capture width in pixels at `dpi`. */
  std::uint32_t width{paper_mm_tenths_to_pixels(kDefaultScanPaper.width_mm_tenths, kDefaultScanDpi)};
  /** @brief Default capture height in pixels at `dpi`. */
  std::uint32_t height{paper_mm_tenths_to_pixels(kDefaultScanPaper.height_mm_tenths, kDefaultScanDpi)};
  /** @brief Default horizontal capture origin in pixels. */
  std::uint32_t left{0};
  /** @brief Default vertical capture origin in pixels. */
  std::uint32_t top{0};
  /** @brief Default native scan line-block hint. */
  std::uint8_t block_lines{2};
};

/** @brief Canonical scan defaults. */
inline constexpr ScanDefaults kScanDefaults{};

/** @brief Identity tone curve defaults shared by all three channels. */
struct ToneDefaults {
  /** @brief Shadow input level. */
  double shadow_input{0.0};
  /** @brief Highlight input level. */
  double highlight_input{1.0};
  /** @brief Shadow output level. */
  double shadow_output{0.0};
  /** @brief Highlight output level. */
  double highlight_output{1.0};
  /** @brief Midtone gamma. */
  double gamma{1.0};
};

/** @brief Identity four-point tone curve and neutral gamma. */
inline constexpr ToneDefaults kIdentityTone{};

/** @brief User-facing post-processing recipe defaults. */
struct PostprocessDefaults {
  double calibration_strength{1.0};
  double background_normalization_strength{1.0};
  double background_normalization_scale{1.0};
  double background_normalization_smoothing{0.55};
  double background_normalization_ink_protection{0.5};
  double background_normalization_color_tolerance{0.5};
  double crop_left{0.0};
  double crop_top{0.0};
  double crop_width{1.0};
  double crop_height{1.0};
  double gamma{1.0};
  double unsharp_amount{0.0};
  double unsharp_radius{1.0};
  double brightness{0.0};
  double contrast{0.0};
  double saturation{0.0};
  std::array<double, 3> color_balance{0.0, 0.0, 0.0};
  std::array<ToneDefaults, 3> tone{kIdentityTone, kIdentityTone, kIdentityTone};
  double descreen{0.0};
  double dust_removal{0.0};
  double backlight_correction{0.0};
  double grain_reduction{0.0};
  double color_restoration{0.0};
  double auto_exposure{0.0};
  double ade{0.0};
  PaperDefaults target_paper{kDefaultTargetPaper};
  std::uint32_t output_width{0};
  std::uint32_t output_height{0};
  std::uint32_t custom_output_width{0};
  std::uint32_t custom_output_height{0};
  int icc_rendering_intent{0};
  bool calibration_enabled{true};
  bool background_normalization_enabled{false};
  bool crop_enabled{true};
  OutputTarget output_target{OutputTarget::source};
  ScaleMode scale_mode{ScaleMode::fill};
  ColorMode output_color_mode{ColorMode::rgb};
  bool ordered_dither{false};
};

/** @brief Canonical post-processing defaults shared by C++, C ABI, CLI, and platform clients. */
inline constexpr PostprocessDefaults kPostprocessDefaults{};
/** @brief Default image-processing backend selection. */
inline constexpr ProcessingBackend kProcessingBackend{ProcessingBackend::automatic};
/** @brief Default history-retention preference. */
inline constexpr bool kRememberHistory{true};

} // namespace scanner::core::defaults

#endif
