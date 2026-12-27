#ifndef SCANNER_SCANNER_TRANSPORT_USBSCAN_INCLUDE_SCANNER_TRANSPORT_USBSCAN_TRANSPORT_HPP
#define SCANNER_SCANNER_TRANSPORT_USBSCAN_INCLUDE_SCANNER_TRANSPORT_USBSCAN_TRANSPORT_HPP

#include "scanner/core/error.hpp"
#include "scanner/core/transport.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace scanner::transport {

/**
 * @brief Windows still-image class driver (`usbscan.sys`) transport implementation.
 * @details Enumerates still-image device interfaces through SetupAPI, filters candidates by the
 * USB VID/PID in their SetupAPI device identity, opens the interface path directly, and uses the
 * documented usbscan bulk I/O path: ReadFile for bulk IN, WriteFile for bulk OUT, and usbscan.h
 * IOCTLs for identity, pipe configuration, and timeouts. The driver
 * timeout is expressed in seconds and capped at 214 seconds by the documented interface.
 * Except for `cancel()`, member functions must be used serially by one thread. The destructor
 * closes the device handle. Callback-style cancellation is cooperative: `cancel()` requests
 * cancellation of in-flight-overlapped I/O through `CancelIoEx`.
 */
class UsbScanTransport final : public core::Transport {
public:
  UsbScanTransport();
  ~UsbScanTransport() override;

  UsbScanTransport(const UsbScanTransport&) = delete;
  auto operator=(const UsbScanTransport&) -> UsbScanTransport& = delete;
  UsbScanTransport(UsbScanTransport&&) = delete;
  auto operator=(UsbScanTransport&&) -> UsbScanTransport& = delete;

  /**
   * @brief Enumerates matching still-image interfaces without starting a scan.
   * @param vendor_id USB vendor ID to match.
   * @param product_id USB product ID to match.
   * @return Device records for matching devices with both bulk endpoints, or an error.
   */
  [[nodiscard]] static auto enumerate(std::uint16_t vendor_id, std::uint16_t product_id)
    -> core::Result<std::vector<core::UsbDeviceInfo>>;

  [[nodiscard]] auto open(const core::TransportOpenOptions& options)
    -> core::Result<core::UsbDeviceInfo> override;
  [[nodiscard]] auto close() noexcept -> core::Result<void> override;
  [[nodiscard]] auto reset() -> core::Result<void> override;
  [[nodiscard]] auto write_bulk(std::span<const std::byte> data, std::chrono::milliseconds timeout)
    -> core::Result<std::size_t> override;
  [[nodiscard]] auto read_bulk(std::span<std::byte> buffer, std::chrono::milliseconds timeout)
    -> core::Result<std::size_t> override;
  [[nodiscard]] auto cancel() -> core::Result<void> override;
  void clear_cancel() noexcept override;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace scanner::transport

#endif // SCANNER_SCANNER_TRANSPORT_USBSCAN_INCLUDE_SCANNER_TRANSPORT_USBSCAN_TRANSPORT_HPP