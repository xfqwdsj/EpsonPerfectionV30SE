#ifndef SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_TRANSPORT_HPP
#define SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_TRANSPORT_HPP

#include "scanner/core/detail/v30se_constants.hpp"
#include "scanner/core/error.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace scanner::core {

/** @brief Description of an opened USB device and its selected bulk endpoints. */
struct UsbDeviceInfo {
  std::uint16_t vendor_id{};
  std::uint16_t product_id{};
  std::uint8_t bus_number{};
  std::uint8_t address{};
  std::uint8_t configuration_value{};
  std::uint8_t interface_number{};
  std::uint8_t bulk_in_endpoint{};
  std::uint8_t bulk_out_endpoint{};
  std::string product;
  std::string serial;
};

/** @brief Device-selection criteria for opening the transport. */
struct TransportOpenOptions {
  std::uint16_t vendor_id{detail::kV30SeVendorId};
  std::uint16_t product_id{detail::kV30SeProductId};
  std::chrono::milliseconds timeout{detail::kTransportOpenTimeout};
  bool allow_bus_address_match{true};
  std::uint8_t bus_number{};
  std::uint8_t address{};
  std::string serial;
};

/**
 * @brief Platform-independent USB bulk transport abstraction.
 * @details Calls are single-threaded by default: callers must not concurrently invoke
 * read/write/close operations. `cancel()` is the only member that may be called from another
 * thread; it sets a cooperative cancellation flag, and blocking transports should return as
 * soon as their timeout or native cancellation mechanism permits.
 * `read_bulk()` and `write_bulk()` return the number of bytes transferred in that call and may
 * perform short transfers; upper layers loop to complete the requested length. No transfer
 * method retains caller buffers after returning.
 */
class Transport {
public:
  Transport() = default;
  virtual ~Transport() = default;
  Transport(const Transport&) = delete;
  auto operator=(const Transport&) -> Transport& = delete;
  Transport(Transport&&) = delete;
  auto operator=(Transport&&) -> Transport& = delete;

  /**
   * @brief Opens a matching device and selects its bulk endpoints.
   * @param options Matching criteria.
   * @return Device description or error.
   */
  virtual auto open(const TransportOpenOptions& options) -> Result<UsbDeviceInfo> = 0;

  /**
   * @brief Releases device and interface resources; safe to call repeatedly.
   * @return Close result.
   */
  virtual auto close() noexcept -> Result<void> = 0;

  /**
   * @brief Resets the opened device.
   * @return Reset result.
   */
  virtual auto reset() -> Result<void> = 0;

  /**
   * @brief Writes bytes to the bulk OUT endpoint.
   * @param data Bytes to send.
   * @param timeout Per-transfer timeout.
   * @return Number of bytes actually written.
   */
  virtual auto write_bulk(std::span<const std::byte> data, std::chrono::milliseconds timeout)
    -> Result<std::size_t> = 0;

  /**
   * @brief Reads bytes from the bulk IN endpoint.
   * @param buffer Destination buffer owned by the caller.
   * @param timeout Per-transfer timeout.
   * @return Number of bytes actually read.
   */
  virtual auto read_bulk(std::span<std::byte> buffer, std::chrono::milliseconds timeout)
    -> Result<std::size_t> = 0;

  /**
   * @brief Requests cooperative cancellation of current or subsequent I/O.
   * @details Safe to call from another thread.
   * @return Cancellation request submission result.
   */
  virtual auto cancel() -> Result<void> = 0;

  /**
   * @brief Clears a previously requested cooperative cancellation before a new operation.
   * @details Must be called only when no transfer is in flight.
   */
  virtual void clear_cancel() noexcept = 0;
};

} // namespace scanner::core

#endif // SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_TRANSPORT_HPP
