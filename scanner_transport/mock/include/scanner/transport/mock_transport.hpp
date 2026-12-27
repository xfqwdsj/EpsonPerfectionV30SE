#ifndef SCANNER_TRANSPORT_MOCK_INCLUDE_SCANNER_TRANSPORT_MOCK_TRANSPORT_HPP
#define SCANNER_TRANSPORT_MOCK_INCLUDE_SCANNER_TRANSPORT_MOCK_TRANSPORT_HPP

#include "scanner/core/detail/v30se_constants.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/transport.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace scanner::core {

/**
 * @brief Mock scanner configuration.
 * @details Defaults report loaded firmware and generate deterministic test image rows.
 */
struct MockScannerOptions {
  std::uint16_t vendor_id{detail::kV30SeVendorId};
  std::uint16_t product_id{detail::kV30SeProductId};
  bool firmware_loaded{true};
  bool force_firmware_upload_once{false};
  std::uint8_t status_byte{detail::kMockReadyStatus};
  std::uint8_t status_byte2{0x02};
  std::uint8_t busy_status_byte{detail::kMockBusyStatus};
  std::size_t startup_busy_status_polls{0}; // Busy 1B03 replies injected before the first 1E57.
  std::size_t busy_status_polls{0};         // Busy 1B03 replies injected after the first 1E57 during a scan.
  std::size_t busy_1e04_polls{0}; // Ready-poll 0x02 replies injected after the first 1E57 during a scan.
  std::size_t unexpected_1e04_polls{0}; // Ready-poll 0x03 replies injected after the first 1E57.
  std::vector<std::byte> info_block{std::vector(detail::kDeviceInfoBlockSize, std::byte{0})};
  bool inject_protocol_error{false};
  std::size_t max_read_chunk{0}; // 0 returns the full request; non-zero simulates short reads.
};

/**
 * @brief Pure in-memory 8B device mock transport.
 * @details Supports hardware-free end-to-end tests by maintaining firmware, status, parameter,
 * and image-stream state in response to native commands. All returned buffers are owned by the
 * caller; the mock retains only a bounded response queue and command history.
 */
class MockTransport final : public Transport {
public:
  explicit MockTransport(MockScannerOptions options = {});
  ~MockTransport() override;
  MockTransport(const MockTransport&) = delete;
  auto operator=(const MockTransport&) -> MockTransport& = delete;
  MockTransport(MockTransport&&) = delete;
  auto operator=(MockTransport&&) -> MockTransport& = delete;

  [[nodiscard]] auto open(const TransportOpenOptions& options) -> Result<UsbDeviceInfo> override;
  [[nodiscard]] auto close() noexcept -> Result<void> override;
  [[nodiscard]] auto reset() -> Result<void> override;
  [[nodiscard]] auto write_bulk(std::span<const std::byte> data, std::chrono::milliseconds timeout)
    -> Result<std::size_t> override;
  [[nodiscard]] auto read_bulk(std::span<std::byte> buffer, std::chrono::milliseconds timeout)
    -> Result<std::size_t> override;
  [[nodiscard]] auto cancel() -> Result<void> override;
  void clear_cancel() noexcept override;

  /**
   * @brief Returns the history of written byte chunks for test assertions.
   * @return Copy of the write history.
   */
  [[nodiscard]] auto writes() const -> std::vector<std::vector<std::byte>>;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace scanner::core

#endif // SCANNER_TRANSPORT_MOCK_INCLUDE_SCANNER_TRANSPORT_MOCK_TRANSPORT_HPP
