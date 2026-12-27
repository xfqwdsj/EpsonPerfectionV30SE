#ifndef SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_IMAGE_HPP
#define SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_IMAGE_HPP

#include "scanner/core/error.hpp"
#include "scanner/core/scan_options.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace scanner::core {

/**
 * @brief In-memory image storage format.
 * @details 16-bit samples are stored in little-endian byte order.
 */
enum class PixelFormat : std::uint8_t { gray8, gray16, rgb8, rgb16, binary1 };

/** @brief Row-major image object that owns its pixel buffer. */
struct Image {
  std::uint32_t width{};
  std::uint32_t height{};
  PixelFormat format{PixelFormat::rgb16};
  std::vector<std::byte> pixels;

  /**
   * @brief Computes bytes per row.
   * @details Binary images use ceil(width / 8) packed bits.
   * @return Row stride in bytes.
   */
  [[nodiscard]] auto stride() const noexcept -> std::size_t;

  /**
   * @brief Verifies that format is valid and pixels.size() matches width, height, and format.
   * @return Validation result.
   */
  [[nodiscard]] auto validate() const -> Result<void>;

  /**
   * @brief Returns a mutable view of a row.
   * @details Returns an empty view unless the image satisfies validate() and y is in range.
   * Valid image rows are always non-empty, so callers can detect malformed images via empty().
   * @param y Row index.
   * @return Row view, or an empty view for an invalid image or out-of-range y.
   */
  [[nodiscard]] auto row(std::uint32_t y) noexcept -> std::span<std::byte>;

  /**
   * @brief Returns a read-only view of a row.
   * @details Returns an empty view unless the image satisfies validate() and y is in range.
   * Valid image rows are always non-empty, so callers can detect malformed images via empty().
   * @param y Row index.
   * @return Row view, or an empty view for an invalid image or out-of-range y.
   */
  [[nodiscard]] auto row(std::uint32_t y) const noexcept -> std::span<const std::byte>;
};

/**
 * @brief Returns the number of channels for a pixel format.
 * @details binary1 is treated as one channel.
 * @param format Pixel format.
 * @return Channel count.
 */
[[nodiscard]] auto channels(PixelFormat format) noexcept -> std::uint8_t;

/**
 * @brief Returns the sample bit depth for a pixel format.
 * @param format Pixel format.
 * @return Bit depth, including 1 for binary1.
 */
[[nodiscard]] auto bit_depth(PixelFormat format) noexcept -> std::uint8_t;

/**
 * @brief Returns bytes per pixel for a pixel format.
 * @details binary1 returns 0 and uses a packed row stride instead.
 * @param format Pixel format.
 * @return Bytes per pixel.
 */
[[nodiscard]] auto bytes_per_pixel(PixelFormat format) noexcept -> std::uint8_t;

/**
 * @brief Creates a zero-initialized image with an allocated pixel buffer.
 * @param width Image width in pixels.
 * @param height Image height in pixels.
 * @param format Output pixel format.
 * @return Image or error.
 */
[[nodiscard]] auto make_image(std::uint32_t width, std::uint32_t height, PixelFormat format) -> Result<Image>;

/**
 * @brief Maps capture options to the driver output pixel format.
 * @details Binary capture remains an unthresholded 8-bit monochrome stream; final grayscale
 * or packed binary output is selected by the image pipeline.
 * @param options Scan options.
 * @return Pixel format.
 */
[[nodiscard]] auto pixel_format_for(const ScanOptions& options) noexcept -> PixelFormat;

} // namespace scanner::core

#endif // SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_IMAGE_HPP
