#ifndef SCANNER_SCANNER_CORE_SRC_NATIVE_PROFILE_HPP
#define SCANNER_SCANNER_CORE_SRC_NATIVE_PROFILE_HPP

#include "scanner/core/detail/v30se_constants.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/scan_options.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace scanner::core::detail {

/** @brief Semantic classification of native reads in the scan state machine. */
enum class ReadKind : std::uint8_t {
  ack,
  status,
  status_poll,
  poll_1e04,
  counter,
  info,
  query,
  geometry,
  calibration,
  image,
};

/** @brief Row and stride metadata for one native image-stream read. */
struct ImageReadMeta {
  std::uint32_t lines{};
  std::uint32_t stride{};
  std::uint32_t valid_row_bytes{};
  std::uint8_t bytes_per_sample{};
  std::uint8_t channels{3};
};

/** @brief Read request that follows a write operation. */
struct NativeRead {
  std::size_t size{};
  ReadKind kind{ReadKind::query};
  ImageReadMeta image{};
};

/** @brief Structure of the calibration streams emitted before a native scan image. */
struct CalibrationLayout {
  /** @brief Native image row width in raw units (tile-aligned at 300 DPI). */
  std::uint32_t raw_units{};
  /** @brief Calibration columns per line across the same native window. */
  std::uint32_t width_span{};
  std::uint32_t cal1_bytes{};
  std::uint32_t cal2_segment_bytes{};
  std::uint32_t cal2_lines_per_segment{};
  std::uint32_t cal2_segments{};
};

/** @brief Per-column dark offset and gain derived from native calibration streams. */
struct ShadingLut {
  std::vector<double> dark;
  std::vector<double> gain;
};

/** @brief One native write operation and the read sequence immediately following it. */
struct NativeStep {
  std::vector<std::byte> write;
  std::vector<NativeRead> reads;
};

/**
 * @brief Builds the 42-byte `1E 57` parameter block from user options.
 * @details Offsets 16..19 preserve the requested pixel width without padding. Offset 24 selects
 * color, offset 25 selects sample encoding (RGB 0x13; gray 0x00; 8-bit 0x08, 16-bit 0x10,
 * binary 0x01), and offset 28 stores the block line count as one byte. When `device_info` is a
 * 42-byte `1E 53` block, offsets 26..41 are copied from it before those overrides, matching the
 * official Windows interpreter's preservation of device-specific trailing fields.
 * @param options Scan options.
 * @param device_info Optional 42-byte `1E 53` device information block.
 * @return Parameter block.
 */
[[nodiscard]] auto build_scan_parameter_block(const ScanOptions& options,
                                              std::span<const std::byte> device_info = {})
  -> std::array<std::byte, kDeviceInfoBlockSize>;

/**
 * @brief Builds the complete native read/write plan for one scan.
 * @details Reproduces the official Windows x64 V30 SE plan for all supported DPIs: 300 DPI
 * native width tiles of 384 units, 16-unit alignment otherwise, even-line rounding at 4800 DPI,
 * `1E 01` vertical-range branches and upload tables, `1E 41` start/span calibration fields,
 * calibration splitting at the 1,700,000-byte buffer limit, the 600 DPI binary timing word and
 * generated LUT, the 4800 DPI `1E B0` query, and 65,535-byte bulk-read limits including the
 * 8-byte stream overhead. The plan also consumes the device's 42-byte `1E 53` block: trailing
 * bytes are preserved in `1E 57`, `info_block[29] == 3` selects the V30 SE calibration tables,
 * and `info_block[33]` fills the final `1E 41` field. Image reads expose `valid_row_bytes` so
 * callers crop padded native rows back to the requested width.
 * @param options Validated scan options.
 * @param use_ack_1b25 When true, use the official Windows `1B 25` ACK + 3-byte key + 4-byte
 *        counter handshake; when false, use the `1E 86` + 4-byte status-mode query.
 * @param device_info Optional 42-byte `1E 53` device information block; empty means all zeros.
 * @return Step list or error.
 */
[[nodiscard]] auto build_scan_plan(const ScanOptions& options,
                                   bool use_ack_1b25 = true,
                                   std::span<const std::byte> device_info = {})
  -> Result<std::vector<NativeStep>>;

/**
 * @brief Returns the raw-line delay for one RGB channel at a DPI.
 * @details The 3-line sensor exposes green and blue lines after red in the native stream. The
 * official scan plan requests `extra_lines` trailing rows: green uses half of those rows and blue
 * uses the full count, so callers align R from row y, G from row y + green_delay, and B from row y +
 * blue_delay. Red has delay zero.
 * @param dpi Supported optical resolution.
 * @param channel RGB channel index: 0 for red, 1 for green, 2 for blue.
 * @return Raw-line delay, or zero for an unknown channel or unsupported DPI.
 */
enum class RgbChannel : std::uint8_t { red = 0, green = 1, blue = 2 };

[[nodiscard]] auto rgb_channel_row_offset(std::uint16_t dpi, RgbChannel channel) noexcept -> std::uint32_t;

[[nodiscard]] auto calibration_layout(const ScanOptions& options) noexcept -> CalibrationLayout;

/**
 * @brief Rebuilds a per-column shading LUT from native calibration stream groups.
 * @details Each stream is a native bulk-read chunk. The first group contains 16 white-reference
 * lines plus one 8-byte stream overhead; each subsequent group contains
 * `cal2_lines_per_segment` dark-reference lines plus one 8-byte stream overhead. The number of
 * dark lines follows the official integer segment split and can be less than 64 when the segment
 * count is not a divisor of 64. At 100, 200, and 300 DPI the calibration window yields
 * `width_span > raw_units` columns; output columns are resampled from the calibration profile at
 * `x * width_span / raw_units` so the per-column correction stays aligned with image pixels.
 * @param streams Native calibration chunks in read order.
 * @param options Scan options used to determine the output column count.
 * @param layout Calibration stream layout for the same scan options.
 * @return LUT or nullopt when the stream grouping or calibration range is invalid.
 */
[[nodiscard]] auto build_shading_lut(std::span<const std::vector<std::byte>> streams,
                                     const ScanOptions& options,
                                     const CalibrationLayout& layout) -> std::optional<ShadingLut>;

} // namespace scanner::core::detail

#endif // SCANNER_SCANNER_CORE_SRC_NATIVE_PROFILE_HPP
