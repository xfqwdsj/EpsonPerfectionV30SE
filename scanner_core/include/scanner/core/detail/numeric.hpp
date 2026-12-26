#ifndef SCANNER_CORE_DETAIL_NUMERIC_HPP
#define SCANNER_CORE_DETAIL_NUMERIC_HPP

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>

namespace scanner::core::detail {

inline constexpr unsigned kBitsPerByte = 8U;
inline constexpr unsigned kBitsPerU16 = 16U;
inline constexpr unsigned kBitsPerU32 = 32U;
inline constexpr unsigned kBitsPerU64 = 64U;
inline constexpr std::size_t kBytesPerU16 = 2U;
inline constexpr std::size_t kBytesPerU32 = 4U;
inline constexpr std::size_t kBytesPerU64 = 8U;
inline constexpr std::size_t kRgbChannelCount = 3U;
inline constexpr std::size_t kRgb8BytesPerPixel = 3U;
inline constexpr std::size_t kRgb16BytesPerPixel = 6U;
inline constexpr std::uint32_t kEightBitDepth = 8U;
inline constexpr std::uint32_t kSixteenBitDepth = 16U;
inline constexpr std::uint32_t kByteMask = 0xFFU;
inline constexpr std::uint32_t kLowNibbleMask = 0x0FU;
inline constexpr std::uint32_t kWordMask = 0xFFFFU;
inline constexpr std::uint32_t kU8Max = 255U;
inline constexpr std::uint32_t kU8ValueCount = 256U;
inline constexpr std::uint32_t kU16Max = 65535U;
inline constexpr std::uint32_t kU16ValueCount = 65536U;
inline constexpr double kU8MaxReal = 255.0;
inline constexpr double kU16MaxReal = 65535.0;
inline constexpr std::array<double, kU8ValueCount> kUnitU8Samples = [] -> std::array<double, kU8ValueCount> {
  std::array<double, kU8ValueCount> values{};
  for (std::uint32_t i = 0; i < kU8ValueCount; ++i) {
    values.at(i) = static_cast<double>(i) / kU8MaxReal;
  }
  return values;
}();
inline constexpr double kU8ToU16Scale = 257.0;
inline constexpr double kHalf = 0.5;
inline constexpr double kUnitValueFloor = 1.0e-6;

/** @brief Adds two size_t values, rejecting overflow. */
[[nodiscard]] constexpr auto checked_add_size(const std::size_t lhs, const std::size_t rhs) noexcept
  -> std::optional<std::size_t> {
  if (lhs > std::numeric_limits<std::size_t>::max() - rhs) {
    return std::nullopt;
  }
  return lhs + rhs;
}

/** @brief Computes a ceil division without overflowing the unsigned numerator. */
[[nodiscard]] constexpr auto ceil_div_u32(const std::uint32_t value, const std::uint32_t divisor) noexcept
  -> std::uint32_t {
  if (divisor == 0U) {
    return 0U;
  }
  return static_cast<std::uint32_t>((static_cast<std::uint64_t>(value) + divisor - 1U) / divisor);
}

/** @brief Adds two uint32_t values and saturates at UINT32_MAX. */
[[nodiscard]] constexpr auto saturating_add_u32(const std::uint32_t lhs, const std::uint32_t rhs) noexcept
  -> std::uint32_t {
  constexpr auto kMaximum = std::numeric_limits<std::uint32_t>::max();
  return rhs > kMaximum - lhs ? kMaximum : lhs + rhs;
}

/** @brief Clamps a grid coordinate while rejecting NaN and values outside the tile grid. */
[[nodiscard]] inline auto clamped_tile_coordinate(const float coordinate,
                                                  const std::uint32_t tile_count) noexcept -> float {
  if (tile_count == 0U || !(coordinate > 0.0F)) {
    return 0.0F;
  }
  const auto maximum = static_cast<float>(tile_count - 1U);
  return coordinate < maximum ? coordinate : maximum;
}

/**
 * @brief Maps a float grid coordinate to a valid tile index.
 * @details Explicitly caps the floored float value because casting tile_count - 1 to float may
 * round to tile_count once the grid exceeds float's exact integer range.
 */
[[nodiscard]] inline auto clamped_tile_index(const float coordinate, const std::uint32_t tile_count) noexcept
  -> std::uint32_t {
  if (tile_count == 0U || !(coordinate > 0.0F)) {
    return 0U;
  }
  if (const auto maximum = static_cast<float>(tile_count - 1U); !(coordinate < maximum)) {
    return tile_count - 1U;
  }
  return std::min(static_cast<std::uint32_t>(std::floor(coordinate)), tile_count - 1U);
}

/**
 * @brief Validates a GPU element count addressable by 32-bit shader indices.
 * @param pixel_count Total number of pixels in the image.
 * @param channel_count Number of channels stored for each pixel.
 * @return Element count, or nullopt when channel indexing would exceed UINT32_MAX.
 */
[[nodiscard]] constexpr auto checked_gpu_element_count(const std::uint64_t pixel_count,
                                                       const std::uint32_t channel_count) noexcept
  -> std::optional<std::uint64_t> {
  if (channel_count == 0U) {
    return std::nullopt;
  }
  if (pixel_count > std::numeric_limits<std::uint32_t>::max() / channel_count) {
    return std::nullopt;
  }
  return pixel_count * channel_count;
}

template <typename ByteLike>
[[nodiscard]] constexpr auto byte_to_u8(const ByteLike value) noexcept -> std::uint8_t {
  static_assert(std::is_same_v<ByteLike, std::byte> || std::is_same_v<ByteLike, std::uint8_t>);
  if constexpr (std::is_same_v<ByteLike, std::byte>) {
    return std::to_integer<std::uint8_t>(value);
  } else {
    return value;
  }
}

/**
 * @brief Accesses a span element under an already validated range precondition.
 * @details Intended for hot internal loops whose owning image or protocol object was validated at
 * the public boundary. Debug builds assert the index; release builds preserve the direct access.
 */
template <typename T>
[[nodiscard]] auto precondition_at(const std::span<T> values, const std::size_t index) noexcept -> T& {
  assert(index < values.size());
  return values.subspan(index, 1).front();
}

template <typename ByteLike>
[[nodiscard]] constexpr auto load_u16_le(const std::span<const ByteLike, kBytesPerU16> bytes) noexcept
  -> std::uint16_t {
  auto cursor = bytes.begin();
  const auto low = static_cast<std::uint32_t>(byte_to_u8(*cursor));
  ++cursor;
  const auto high = static_cast<std::uint32_t>(byte_to_u8(*cursor));
  return static_cast<std::uint16_t>(low | (high << kBitsPerByte));
}

template <typename ByteLike>
[[nodiscard]] constexpr auto load_u32_le(const std::span<const ByteLike, kBytesPerU32> bytes) noexcept
  -> std::uint32_t {
  auto cursor = bytes.begin();
  const auto b0 = static_cast<std::uint32_t>(byte_to_u8(*cursor));
  ++cursor;
  const auto b1 = static_cast<std::uint32_t>(byte_to_u8(*cursor));
  ++cursor;
  const auto b2 = static_cast<std::uint32_t>(byte_to_u8(*cursor));
  ++cursor;
  const auto b3 = static_cast<std::uint32_t>(byte_to_u8(*cursor));
  return b0 | (b1 << kBitsPerByte) | (b2 << (2U * kBitsPerByte)) | (b3 << (3U * kBitsPerByte));
}

} // namespace scanner::core::detail

#endif // SCANNER_CORE_DETAIL_NUMERIC_HPP
