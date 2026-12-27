#ifndef SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_IMAGE_PIPELINE_HPP
#define SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_IMAGE_PIPELINE_HPP

#include "scanner/core/configuration_defaults.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/image.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <span>
#include <vector>

namespace scanner::core {

/** @brief Per-channel four-point levels and gamma curve, all values normalized to [0, 1]. */
struct ChannelTone {
  double shadow_input{defaults::kIdentityTone.shadow_input};
  double highlight_input{defaults::kIdentityTone.highlight_input};
  double shadow_output{defaults::kIdentityTone.shadow_output};
  double highlight_output{defaults::kIdentityTone.highlight_output};
  double gamma{defaults::kIdentityTone.gamma};
};

/** @brief Color balance, brightness, contrast, and saturation adjustments. */
struct ColorAdjustments {
  double brightness{defaults::kPostprocessDefaults.brightness};
  double contrast{defaults::kPostprocessDefaults.contrast};
  double saturation{defaults::kPostprocessDefaults.saturation};
  std::array<double, 3> color_balance{defaults::kPostprocessDefaults.color_balance};
};

/** @brief Default paper-background normalization blend strength. */
inline constexpr double kBackgroundNormalizationStrengthDefault =
  defaults::kPostprocessDefaults.background_normalization_strength;
/** @brief Default tile-scale multiplier. */
inline constexpr double kBackgroundNormalizationScaleDefault =
  defaults::kPostprocessDefaults.background_normalization_scale;
/** @brief Default full-field edge-preserving smoothing amount. */
inline constexpr double kBackgroundNormalizationSmoothingDefault =
  defaults::kPostprocessDefaults.background_normalization_smoothing;
/** @brief Default protection for light foreground marks. */
inline constexpr double kBackgroundNormalizationInkProtectionDefault =
  defaults::kPostprocessDefaults.background_normalization_ink_protection;
/** @brief Default acceptance for colored paper backgrounds. */
inline constexpr double kBackgroundNormalizationColorToleranceDefault =
  defaults::kPostprocessDefaults.background_normalization_color_tolerance;

/** @brief Controls for paper background normalization. */
struct BackgroundNormalizationOptions {
  bool enabled{defaults::kPostprocessDefaults.background_normalization_enabled};
  double strength{kBackgroundNormalizationStrengthDefault};
  double scale{kBackgroundNormalizationScaleDefault};
  double smoothing{kBackgroundNormalizationSmoothingDefault};
  double ink_protection{kBackgroundNormalizationInkProtectionDefault};
  double color_tolerance{kBackgroundNormalizationColorToleranceDefault};
};

/** @brief Optional modern scanner enhancement strengths in [0, 1]. */
struct EnhancementOptions {
  BackgroundNormalizationOptions background_normalization{};
  double descreen{defaults::kPostprocessDefaults.descreen};
  double dust_removal{defaults::kPostprocessDefaults.dust_removal};
  double backlight_correction{defaults::kPostprocessDefaults.backlight_correction};
  double grain_reduction{defaults::kPostprocessDefaults.grain_reduction};
  double color_restoration{defaults::kPostprocessDefaults.color_restoration};
  double auto_exposure{defaults::kPostprocessDefaults.auto_exposure};
  double ade{defaults::kPostprocessDefaults.ade};
};

/** @brief Normalized crop rectangle in source-image coordinates. */
struct NormalizedCrop {
  double left{defaults::kPostprocessDefaults.crop_left};
  double top{defaults::kPostprocessDefaults.crop_top};
  double width{defaults::kPostprocessDefaults.crop_width};
  double height{defaults::kPostprocessDefaults.crop_height};
};

/** @brief Non-destructive crop and output-size geometry. */
struct GeometryOptions {
  NormalizedCrop crop{};
  std::uint32_t output_width{defaults::kPostprocessDefaults.output_width};
  std::uint32_t output_height{defaults::kPostprocessDefaults.output_height};
  ScaleMode scale_mode{defaults::kPostprocessDefaults.scale_mode};
};

/** @brief Per-column calibration lookup derived from native scanner calibration streams. */
struct ShadingMap {
  std::uint32_t width{0};
  std::uint32_t channels{0};
  std::vector<double> dark;
  std::vector<double> gain;
};

/** @brief Output image dimensions. */
struct ImageSize {
  std::uint32_t width{0};
  std::uint32_t height{0};
};

/** @brief Configurable post-processing options for the image pipeline. */
struct PipelineOptions {
  std::optional<std::vector<std::uint16_t>> dark_levels;
  std::optional<std::vector<std::uint16_t>> white_levels;
  std::optional<ColorMatrix> color_matrix;
  double gamma{defaults::kPostprocessDefaults.gamma};
  double unsharp_amount{defaults::kPostprocessDefaults.unsharp_amount};
  double unsharp_radius{defaults::kPostprocessDefaults.unsharp_radius};
  bool ordered_dither{defaults::kPostprocessDefaults.ordered_dither};
  std::vector<std::byte> icc_profile;
  int icc_rendering_intent{defaults::kPostprocessDefaults.icc_rendering_intent};
  std::array<ChannelTone, 3> tone{};
  ColorAdjustments color_adjustments{};
  EnhancementOptions enhancement{};
  GeometryOptions geometry{};
  std::optional<ShadingMap> shading_map;
  bool calibration_enabled{defaults::kPostprocessDefaults.calibration_enabled};
  double calibration_strength{defaults::kPostprocessDefaults.calibration_strength};
  // std::nullopt preserves the input color mode at the generic image API boundary.
  std::optional<ColorMode> output_color_mode;
};

/** @brief Supported image file formats. */
enum class OutputFormat : std::uint8_t { png, ppm, pgm };

/**
 * @brief Applies the complete modern post-processing pipeline to an image.
 * @details When both dark_levels and white_levels are present, per-channel calibration runs
 * first, followed by optional color matrix, ICC transform, background normalization, enhancement
 * filters, gamma, tone levels, color adjustments, unsharp mask, and optional binary conversion.
 * The enhancement filters are independent implementations controlled by explicit strength values
 * and parameter definitions in PipelineOptions. The function takes ownership of the input image.
 * @param image Owned input image.
 * @param options Pipeline options.
 * @return Processed image or error.
 */
[[nodiscard]] auto apply_image_pipeline(Image image, const PipelineOptions& options) -> Result<Image>;

/**
 * @brief Applies per-channel dark/white level calibration to an 8/16-bit image.
 * @param image Input and output image.
 * @param dark Dark-level vector covering every channel.
 * @param white White-level vector covering every channel.
 * @return Result.
 */
[[nodiscard]] auto apply_calibration(Image& image,
                                     std::span<const std::uint16_t> dark,
                                     std::span<const std::uint16_t> white) -> Result<void>;

/**
 * @brief Applies a per-column scanner shading correction lookup.
 * @details The lookup width may differ from the image width; columns are sampled by integer
 * ratio. 8-bit images are calibrated in 16-bit domain and converted back with the same high-byte
 * rule used by the native driver.
 * @param image Input and output image.
 * @param shading Per-column dark and gain values.
 * @param strength Blend strength in [0, 1].
 * @return Result.
 */
[[nodiscard]] auto apply_shading_map(Image& image, const ShadingMap& shading, double strength = 1.0)
  -> Result<void>;

/**
 * @brief Applies a normalized crop rectangle to the image.
 * @param image Input and output image.
 * @param crop Normalized source rectangle.
 * @return Result.
 */
[[nodiscard]] auto apply_crop(Image& image, const NormalizedCrop& crop) -> Result<void>;

/**
 * @brief Resizes an image to an explicit output canvas.
 * @param image Input and output image.
 * @param output_width Target width in pixels.
 * @param output_height Target height in pixels.
 * @param mode Fit, fill, or stretch mapping.
 * @return Result.
 */
[[nodiscard]] auto
apply_resize(Image& image, std::uint32_t output_width, std::uint32_t output_height, ScaleMode mode)
  -> Result<void>;

/**
 * @brief Computes output dimensions for a source size and geometry options.
 * @param source_width Source width in pixels.
 * @param source_height Source height in pixels.
 * @param geometry Crop and output-size options.
 * @return Output dimensions or validation error.
 */
[[nodiscard]] auto pipeline_output_size(std::uint32_t source_width,
                                        std::uint32_t source_height,
                                        const GeometryOptions& geometry) -> Result<ImageSize>;

/**
 * @brief Applies a row-major 3x3 color matrix to an RGB image and clamps output values.
 * @param image Input and output image.
 * @param matrix Color matrix.
 * @return Result.
 */
[[nodiscard]] auto apply_color_matrix(Image& image, const ColorMatrix& matrix) -> Result<void>;

/**
 * @brief Applies gamma correction to an image.
 * @param image Input and output image.
 * @param gamma Positive finite gamma value.
 * @return Result.
 */
[[nodiscard]] auto apply_gamma(Image& image, double gamma) -> Result<void>;

/**
 * @brief Applies an unsharp mask using a separable Gaussian blur.
 * @details Each channel is filtered independently with clamp-to-edge boundaries. The Gaussian
 * kernel uses `radius` as its standard deviation and is truncated at three standard deviations.
 * Binary images are left unchanged.
 * @param image Input and output image.
 * @param amount Finite non-negative strength.
 * @param radius Finite blur radius in pixels, greater than 0 and at most 64.
 * @return Result.
 */
[[nodiscard]] auto apply_unsharp_mask(Image& image, double amount, double radius = 1.0) -> Result<void>;

/**
 * @brief Transforms an sRGB RGB image into the supplied ICC profile using lcms2.
 * @param image Input and output image.
 * @param profile ICC profile bytes; an empty span is a no-op.
 * @param rendering_intent lcms2 rendering-intent value.
 * @return Result.
 */
[[nodiscard]] auto
apply_icc_profile(Image& image, std::span<const std::byte> profile, int rendering_intent = 0) -> Result<void>;

/**
 * @brief Validates background normalization controls.
 * @param options Background normalization controls.
 * @return Result.
 */
[[nodiscard]] auto validate_background_normalization_options(const BackgroundNormalizationOptions& options)
  -> Result<void>;

/**
 * @brief Normalizes the spatially varying paper background toward neutral white.
 * @details Estimates a per-channel background field from bright, low-chroma paper tiles,
 * fills unsupported tiles from nearby paper evidence, applies an edge-preserving full-field
 * smoothing pass controlled by `smoothing`, and then applies a bounded multiplicative
 * correction. `scale` changes the tile scale relative to the automatic image-size estimate;
 * `color_tolerance` controls how much luma/chroma variation is accepted as paper; and
 * `ink_protection` adjusts the density gates that preserve faint foreground marks. The
 * correction never darkens a pixel and blends with the source using `strength`. Binary images
 * are left unchanged.
 * @param image Input and output image; must be 8/16-bit grayscale or RGB.
 * @param options Background normalization controls.
 * @return Validation or image error.
 */
[[nodiscard]] auto apply_background_normalization(Image& image, const BackgroundNormalizationOptions& options)
  -> Result<void>;

/**
 * @brief Convenience overload for enabling normalization at one blend strength.
 * @param image Input and output image.
 * @param strength Blend strength in [0, 1]; zero disables the stage.
 * @return Validation or image error.
 */
[[nodiscard]] auto apply_background_normalization(Image& image, double strength) -> Result<void>;

/**
 * @brief Applies per-channel four-point levels and gamma curves to an 8/16-bit image.
 * @param image Input and output image.
 * @param tones Red, green, and blue curves; grayscale uses the red entry.
 * @return Result.
 */
[[nodiscard]] auto apply_tone_levels(Image& image, const std::array<ChannelTone, 3>& tones) -> Result<void>;

/**
 * @brief Applies brightness, contrast, saturation, and per-channel color balance.
 * @param image Input and output image.
 * @param adjustments Adjustment values; brightness/contrast/saturation are in [-1, 1].
 * @return Result.
 */
[[nodiscard]] auto apply_color_adjustments(Image& image, const ColorAdjustments& adjustments) -> Result<void>;

/**
 * @brief Applies a median-based descreening approximation for halftone/moire patterns.
 * @param image Input and output image.
 * @param strength Blend strength in [0, 1].
 * @return Result.
 */
[[nodiscard]] auto apply_descreen(Image& image, double strength) -> Result<void>;

/**
 * @brief Applies an edge-preserving grain-reduction filter.
 * @param image Input and output image.
 * @param strength Blend strength in [0, 1].
 * @return Result.
 */
[[nodiscard]] auto apply_grain_reduction(Image& image, double strength) -> Result<void>;

/**
 * @brief Removes isolated dust/defect pixels using local median replacement.
 * @param image Input and output image.
 * @param strength Blend/threshold strength in [0, 1].
 * @return Result.
 */
[[nodiscard]] auto apply_dust_removal(Image& image, double strength) -> Result<void>;

/**
 * @brief Lifts shadow detail using a gamma curve driven by global average luminance.
 * @param image Input and output image.
 * @param strength Blend strength in [0, 1].
 * @return Result.
 */
[[nodiscard]] auto apply_backlight_correction(Image& image, double strength) -> Result<void>;

/**
 * @brief Applies histogram-based automatic exposure stretch.
 * @param image Input and output image.
 * @param strength Blend strength in [0, 1].
 * @return Result.
 */
[[nodiscard]] auto apply_auto_exposure(Image& image, double strength) -> Result<void>;

/**
 * @brief Applies gray-world color-cast restoration to an RGB image.
 * @param image Input and output image.
 * @param strength Blend strength in [0, 1].
 * @return Result.
 */
[[nodiscard]] auto apply_color_restoration(Image& image, double strength) -> Result<void>;

/**
 * @brief Applies combined automatic exposure and color restoration (modern ADE approximation).
 * @param image Input and output image.
 * @param strength Blend strength in [0, 1].
 * @return Result.
 */
[[nodiscard]] auto apply_auto_document_enhancement(Image& image, double strength) -> Result<void>;

/**
 * @brief Converts an RGB image to grayscale using the official 25/78/25 weighted kernel.
 * @param image Input and output image.
 * @return Result.
 */
[[nodiscard]] auto convert_to_grayscale(Image& image) -> Result<void>;

/**
 * @brief Converts an RGB or grayscale image to a packed 1-bit image.
 * @param image Input and output image.
 * @param ordered True for 4x4 ordered dithering, false for Floyd-Steinberg error diffusion.
 * @return Result.
 */
[[nodiscard]] auto convert_to_binary(Image& image, bool ordered = false) -> Result<void>;

/**
 * @brief Encodes an image as PNG and writes it to a stream.
 * @param image Input image.
 * @param output Output stream.
 * @param icc_profile Optional ICC profile to embed.
 * @return Result.
 */
[[nodiscard]] auto encode_png(const Image& image,
                              std::ostream& output,
                              std::span<const std::byte> icc_profile = {}) -> Result<void>;

/**
 * @brief Encodes an image as PPM (RGB) or PGM (grayscale/binary) and writes it to a stream.
 * @param image Input image.
 * @param output Output stream.
 * @param format Output format; must be ppm or pgm.
 * @return Result.
 */
[[nodiscard]] auto encode_pnm(const Image& image, std::ostream& output, OutputFormat format) -> Result<void>;

/**
 * @brief Creates or truncates a file and writes an encoded image.
 * @param path Destination path.
 * @param image Input image.
 * @param format Output format.
 * @param icc_profile Optional ICC profile for PNG output.
 * @return Result.
 */
[[nodiscard]] auto write_image(const std::filesystem::path& path,
                               const Image& image,
                               OutputFormat format,
                               std::span<const std::byte> icc_profile = {}) -> Result<void>;

/**
 * @brief Infers the output format from a file extension (case-insensitive).
 * @param path File path.
 * @return Supported format or error.
 */
[[nodiscard]] auto output_format_from_path(const std::filesystem::path& path) -> Result<OutputFormat>;

} // namespace scanner::core

#endif // SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_IMAGE_PIPELINE_HPP
