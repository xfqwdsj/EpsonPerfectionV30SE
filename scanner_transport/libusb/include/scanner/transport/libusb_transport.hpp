#ifndef SCANNER_SCANNER_TRANSPORT_LIBUSB_INCLUDE_SCANNER_TRANSPORT_LIBUSB_TRANSPORT_HPP
#define SCANNER_SCANNER_TRANSPORT_LIBUSB_INCLUDE_SCANNER_TRANSPORT_LIBUSB_TRANSPORT_HPP

#include "scanner/core/error.hpp"
#include "scanner/core/transport.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace scanner::transport {

/**
 * @brief Cross-platform libusb-1.0 transport implementation.
 * @details Initializes a libusb context at construction. After matching a device, it discovers
 * the first bulk IN/OUT endpoint pair on an interface and claims it without assuming fixed
 * endpoint addresses. Bulk IN transfers use a 64 KiB-aligned host buffer and retain excess bytes
 * so logical reads remain independent of USB packet alignment. Except for `cancel()`, member
 * functions must be used serially by one thread. The destructor closes the device and libusb
 * context.
 */
class LibUsbTransport final : public core::Transport {
public:
  LibUsbTransport();
  ~LibUsbTransport() override;

  LibUsbTransport(const LibUsbTransport&) = delete;
  auto operator=(const LibUsbTransport&) -> LibUsbTransport& = delete;
  LibUsbTransport(LibUsbTransport&&) = delete;
  auto operator=(LibUsbTransport&&) -> LibUsbTransport& = delete;

  /**
   * @brief Enumerates visible matching USB devices without claiming an interface.
   * @param vendor_id USB vendor ID.
   * @param product_id USB product ID.
   * @return Device description list or error.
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

#endif // SCANNER_SCANNER_TRANSPORT_LIBUSB_INCLUDE_SCANNER_TRANSPORT_LIBUSB_TRANSPORT_HPP
