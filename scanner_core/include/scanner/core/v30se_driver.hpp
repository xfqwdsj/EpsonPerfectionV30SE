#ifndef SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_V30SE_DRIVER_HPP
#define SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_V30SE_DRIVER_HPP

#include "scanner/core/detail/v30se_constants.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/firmware.hpp"
#include "scanner/core/image.hpp"
#include "scanner/core/image_pipeline.hpp"
#include "scanner/core/scan_options.hpp"
#include "scanner/core/transport.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace scanner::core {

/** @brief Static capability description for V30 SE and related 8B command-family devices. */
struct DeviceCapabilities {
  std::string name;
  std::uint16_t vendor_id{detail::kV30SeVendorId};
  std::uint16_t product_id{detail::kV30SeProductId};
  std::uint16_t model_id{detail::kV30SeModelId};
  std::uint16_t optical_dpi{detail::kOpticalDpi};
  std::array<std::uint16_t, detail::kSupportedDpis.size()> resolutions{detail::kSupportedDpis};
  std::uint32_t max_x_base{detail::kMaxXBase};
  std::uint32_t max_y_base{detail::kMaxYBase};
  std::string expected_firmware_sha256{kV30SeWindowsFirmwareSha256};
};

/** @brief Counter-read protocol selected from the second byte of the `1B 03` status reply. */
enum class CounterQueryMode : std::uint8_t {
  status_1e86, // low three bits == 1: 1E 86 followed by a four-byte status-mode reply
  ack_1b25,    // otherwise: 1B 25 ACK, three-byte key, four-byte maintenance counter
};

/**
 * @brief Last observed device status, maintenance counter, and 42-byte `1E 53` information block.
 * @details `status_byte2` selects the counter-query handshake. In the Windows interpreter,
 * `info_block[24]` holds the color code, `info_block[25]` the data-format code, and
 * `info_block[26]` gates a secondary calibration-table path. `maintenance_counter` is populated
 * after a scan executes a counter-query step; `open()` alone leaves it at zero.
 */
struct DeviceStatus {
  bool firmware_loaded{false};
  std::uint8_t status_byte{};
  std::uint8_t status_byte2{};
  CounterQueryMode counter_query_mode{CounterQueryMode::ack_1b25};
  std::uint32_t maintenance_counter{};
  std::array<std::byte, detail::kDeviceInfoBlockSize> info_block{};
};

/** @brief Scan progress callback payload. */
struct ScanProgress {
  std::uint64_t bytes_received{};
  std::uint32_t rows_received{};
  std::uint32_t total_rows{};
  double fraction{0.0};
};

/** @brief Synchronous scan progress callback invoked on the scan thread; must not block. */
using ScanProgressCallback = std::function<void(const ScanProgress&)>;

/** @brief Cooperative cancellation poll; returning true cancels the scan as soon as possible. */
using CancelQuery = std::function<bool()>;

/** @brief Device driver configuration. */
struct DriverOptions {
  FirmwarePolicy firmware_policy{};
  std::optional<std::filesystem::path> firmware_path;
  bool allow_reference_hardware{false}; // Experimental: permit PID 0x0131 GT-F720 reference hardware.
  // The official SANE/epkowa libusb timeout is 30 seconds; 1B40 initialization can take > 5 s.
  std::chrono::milliseconds io_timeout{detail::kDriverIoTimeout};
};

/**
 * @brief Returns the default V30 SE capability table.
 * @return Capability description.
 */
[[nodiscard]] auto v30se_capabilities() -> DeviceCapabilities;

/**
 * @brief Returns the GT-F720 / Perfection V30 reference capability table for experiments only.
 * @return Capability description.
 */
[[nodiscard]] auto reference_gt_f720_capabilities() -> DeviceCapabilities;

/**
 * @brief Parses the leading fields of a 42-byte `1E 53` block.
 * @param block Raw 42-byte block.
 * @return Array of the first six little-endian uint32 values.
 */
[[nodiscard]] auto
parse_device_info_prefix(std::span<const std::byte, detail::kDeviceInfoBlockSize> block) noexcept
  -> std::array<std::uint32_t, detail::kInfoBlockPrefixWords>;

/**
 * @brief Platform-independent Epson Perfection V30 SE device driver.
 * @details Holds a shared reference to the transport interface and never owns caller buffers.
 * Except for `cancel()`, member functions must be serialized on one calling thread. `cancel()`
 * may be called from another thread to request cancellation of an in-flight scan.
 */
class V30SeDevice {
public:
  /**
   * @brief Constructs a device driver.
   * @param transport Transport implementation; must not be null.
   * @param options Driver configuration.
   */
  explicit V30SeDevice(std::shared_ptr<Transport> transport, DriverOptions options = {});
  ~V30SeDevice();

  V30SeDevice(const V30SeDevice&) = delete;
  auto operator=(const V30SeDevice&) -> V30SeDevice& = delete;
  V30SeDevice(V30SeDevice&&) = delete;
  auto operator=(V30SeDevice&&) -> V30SeDevice& = delete;

  /**
   * @brief Opens the device, enforces the firmware policy, initializes it, and queries capabilities.
   * @details Waits for the device busy status to clear before sending session initialization.
   * @return Open result.
   */
  [[nodiscard]] auto open() const -> Result<void>;

  /**
   * @brief Closes the device; idempotent.
   * @details Sends the official best-effort `1E 93 00` session close handshake before releasing the
   * transport; close-handshake I/O failures are ignored, and the transport is always released.
   * @return Transport close result.
   */
  [[nodiscard]] auto close() const noexcept -> Result<void>;

  /**
   * @brief Returns whether the device is open.
   * @return Open state.
   */
  [[nodiscard]] auto is_open() const noexcept -> bool;

  /**
   * @brief Returns the current capability table.
   * @return Capability description.
   */
  [[nodiscard]] auto capabilities() const noexcept -> const DeviceCapabilities&;

  /**
   * @brief Returns the most recently queried 42-byte device information and firmware status.
   * @return Device status.
   */
  [[nodiscard]] auto status() const noexcept -> const DeviceStatus&;

  /**
   * @brief Executes one scan and returns the decoded image.
   * @details Waits for the device busy status to clear before starting the scan. The native plan
   * supports the official 100-4800 DPI table and preserves the device's
   * `1E53` trailing fields. Hardware validation for the default V30 SE profile covers the DPI
   * table, boundary geometry, calibration streams, channel alignment, readiness polling, and
   * status polling; the `04B8:0131` reference profile remains experimental. Returned pixels are
   * uncalibrated capture samples. Binary capture selects the hardware monochrome mode and returns
   * 8-bit samples without host thresholding or dithering; final binary output belongs to the image
   * pipeline.
   * @param options Scan geometry and color parameters.
   * @param progress Optional progress callback invoked synchronously.
   * @param cancelled Optional cooperative cancellation query.
   * @return Output image or error.
   */
  [[nodiscard]] auto scan(const ScanOptions& options,
                          const ScanProgressCallback& progress = {},
                          CancelQuery cancelled = {}) const -> Result<Image>;

  /**
   * @brief Requests cooperative cancellation of the current scan; safe to call from another thread.
   * @return Cancellation request result.
   */
  [[nodiscard]] auto cancel() const -> Result<void>;

  /**
   * @brief Returns geometry/calibration read sizes observed during the current scan for diagnostics.
   * @return Read-size list.
   */
  [[nodiscard]] auto calibration_trace() const noexcept -> const std::vector<std::size_t>&;

  /**
   * @brief Returns the raw calibration streams read during the most recent scan.
   * @details Streams are kept in native read order and cleared at the start of each scan.
   * @return Calibration payloads.
   */
  [[nodiscard]] auto calibration_streams() const noexcept -> const std::vector<std::vector<std::byte>>&;

  /**
   * @brief Returns the per-column shading map derived from the most recent scan calibration.
   * @details Capture always leaves decoded pixels uncalibrated; callers apply this lookup once
   * during post-processing. Cleared at the start of each scan.
   * @return Shading map when calibration streams yielded a valid lookup.
   */
  [[nodiscard]] auto last_shading_map() const noexcept -> const std::optional<ShadingMap>&;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace scanner::core

#endif // SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_V30SE_DRIVER_HPP
