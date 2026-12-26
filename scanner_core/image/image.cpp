#include "scanner/core/image.hpp"
#include "scanner/core/detail/image_math.hpp"
#include "scanner/core/detail/numeric.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/scan_options.hpp"
#include "scanner/core/types.hpp"
#include "scanner/scanner_diagnostics.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <span>
#include <utility>

namespace scanner::core {
namespace {

[[nodiscard]] constexpr auto valid_pixel_format(const PixelFormat format) noexcept -> bool {
  switch (format) {
  case PixelFormat::gray8:
  case PixelFormat::gray16:
  case PixelFormat::rgb8:
  case PixelFormat::rgb16:
  case PixelFormat::binary1:
    return true;
  }
  return false;
}

[[nodiscard]] auto make_invalid_pixel_format_error(const PixelFormat format) -> Error {
  return make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                          SCANNER_DIAGNOSTIC_INVALID_PIXEL_FORMAT,
                          static_cast<double>(std::to_underlying(format)));
}

} // namespace

auto channels(const PixelFormat format) noexcept -> std::uint8_t {
  switch (format) {
  case PixelFormat::gray8:
  case PixelFormat::gray16:
  case PixelFormat::binary1:
    return 1;
  case PixelFormat::rgb8:
  case PixelFormat::rgb16:
    return 3;
  }
  return 1;
}

auto bit_depth(const PixelFormat format) noexcept -> std::uint8_t {
  switch (format) {
  case PixelFormat::binary1:
    return 1;
  case PixelFormat::gray8:
  case PixelFormat::rgb8:
    return detail::kEightBitDepth;
  case PixelFormat::gray16:
  case PixelFormat::rgb16:
    return detail::kSixteenBitDepth;
  }
  return detail::kEightBitDepth;
}

auto bytes_per_pixel(const PixelFormat format) noexcept -> std::uint8_t {
  switch (format) {
  case PixelFormat::gray8:
    return 1;
  case PixelFormat::gray16:
    return 2;
  case PixelFormat::rgb8:
    return 3;
  case PixelFormat::rgb16:
    return detail::kRgb16BytesPerPixel;
  case PixelFormat::binary1:
    return 0;
  }
  return 0;
}

auto Image::stride() const noexcept -> std::size_t {
  if (format == PixelFormat::binary1) {
    return (static_cast<std::size_t>(width) + detail::kPackedBitIndexMask) / detail::kBitsPerByte;
  }
  return static_cast<std::size_t>(width) * bytes_per_pixel(format);
}

auto Image::validate() const -> Result<void> {
  if (!valid_pixel_format(format)) {
    return std::unexpected(make_invalid_pixel_format_error(format));
  }
  if (width == 0 || height == 0) {
    return std::unexpected(make_image_error(SCANNER_STATUS_IMAGE,
                                            SCANNER_DIAGNOSTIC_INVALID_IMAGE_DIMENSIONS,
                                            width,
                                            height,
                                            channels(format),
                                            bit_depth(format)));
  }
  const auto row_bytes = stride();
  if (row_bytes > std::numeric_limits<std::size_t>::max() / height) {
    return std::unexpected(make_image_error(SCANNER_STATUS_IMAGE,
                                            SCANNER_DIAGNOSTIC_IMAGE_SIZE_OVERFLOW,
                                            width,
                                            height,
                                            channels(format),
                                            bit_depth(format)));
  }
  if (pixels.size() != row_bytes * height) {
    return std::unexpected(make_size_error(
      SCANNER_STATUS_IMAGE, SCANNER_DIAGNOSTIC_IMAGE_PIXEL_SIZE_MISMATCH, row_bytes * height, pixels.size()));
  }
  return {};
}

auto Image::row(const std::uint32_t y) noexcept -> std::span<std::byte> {
  if (y >= height || width == 0 || height == 0 || !valid_pixel_format(format)) {
    return {};
  }
  const auto row_bytes = stride();
  if (row_bytes > std::numeric_limits<std::size_t>::max() / height) {
    return {};
  }
  if (const auto total_bytes = row_bytes * height; row_bytes == 0 || pixels.size() != total_bytes) {
    return {};
  }
  const auto offset = static_cast<std::size_t>(y) * row_bytes;
  return std::span(pixels).subspan(offset, row_bytes);
}

auto Image::row(const std::uint32_t y) const noexcept -> std::span<const std::byte> {
  if (y >= height || width == 0 || height == 0 || !valid_pixel_format(format)) {
    return {};
  }
  const auto row_bytes = stride();
  if (row_bytes > std::numeric_limits<std::size_t>::max() / height) {
    return {};
  }
  if (const auto total_bytes = row_bytes * height; row_bytes == 0 || pixels.size() != total_bytes) {
    return {};
  }
  const auto offset = static_cast<std::size_t>(y) * row_bytes;
  return std::span(pixels).subspan(offset, row_bytes);
}

auto make_image(const std::uint32_t width, const std::uint32_t height, const PixelFormat format)
  -> Result<Image> {
  if (!valid_pixel_format(format)) {
    return std::unexpected(make_invalid_pixel_format_error(format));
  }
  if (width == 0 || height == 0) {
    return std::unexpected(make_image_error(SCANNER_STATUS_IMAGE,
                                            SCANNER_DIAGNOSTIC_INVALID_IMAGE_DIMENSIONS,
                                            width,
                                            height,
                                            channels(format),
                                            bit_depth(format)));
  }
  Image image;
  image.width = width;
  image.height = height;
  image.format = format;
  const auto row_bytes = image.stride();
  if (row_bytes > std::numeric_limits<std::size_t>::max() / height) {
    return std::unexpected(make_image_error(SCANNER_STATUS_IMAGE,
                                            SCANNER_DIAGNOSTIC_IMAGE_SIZE_OVERFLOW,
                                            width,
                                            height,
                                            channels(format),
                                            bit_depth(format)));
  }
  image.pixels.resize(row_bytes * height, std::byte{0});
  return image;
}

auto pixel_format_for(const ScanOptions& options) noexcept -> PixelFormat {
  if (options.mode == ColorMode::binary) {
    return PixelFormat::gray8;
  }
  if (options.mode == ColorMode::grayscale) {
    return options.bit_depth == BitDepth::sixteen ? PixelFormat::gray16 : PixelFormat::gray8;
  }
  return options.bit_depth == BitDepth::sixteen ? PixelFormat::rgb16 : PixelFormat::rgb8;
}

} // namespace scanner::core
