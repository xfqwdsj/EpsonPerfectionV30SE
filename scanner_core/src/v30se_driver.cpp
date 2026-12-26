#include "scanner/core/v30se_driver.hpp"

#include "native_profile.hpp"
#include "scanner/core/detail/image_math.hpp"
#include "scanner/core/detail/numeric.hpp"
#include "scanner/core/detail/v30se_constants.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/firmware.hpp"
#include "scanner/core/image.hpp"
#include "scanner/core/image_pipeline.hpp"
#include "scanner/core/scan_options.hpp"
#include "scanner/core/transport.hpp"
#include "scanner/scanner_diagnostics.h"
#include "v30se_protocol.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <expected>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace scanner::core {
namespace {

using Byte = std::byte;

constexpr std::chrono::milliseconds kBusyPollInterval{50};
constexpr std::chrono::milliseconds kCancelSettleDelay{1000};

[[nodiscard]] auto make_byte(std::uint8_t value) noexcept -> Byte {
  return static_cast<Byte>(value);
}

[[nodiscard]] auto as_u8(const Byte value) noexcept -> std::uint8_t {
  return std::to_integer<std::uint8_t>(value);
}

[[nodiscard]] auto u16_low_byte(const std::uint16_t value) noexcept -> Byte {
  return make_byte(static_cast<std::uint8_t>(static_cast<std::uint32_t>(value) & detail::kByteMask));
}

[[nodiscard]] auto u16_high_byte(const std::uint16_t value) noexcept -> Byte {
  return make_byte(static_cast<std::uint8_t>((static_cast<std::uint32_t>(value) >> detail::kBitsPerByte) &
                                             detail::kByteMask));
}

[[nodiscard]] auto bytes_of(const std::initializer_list<std::uint8_t> values) -> std::vector<Byte> {
  std::vector<Byte> out;
  out.reserve(values.size());
  for (const auto value : values) {
    out.push_back(make_byte(value));
  }
  return out;
}

struct SamplePosition {
  std::size_t index{};
  std::uint8_t bytes_per_sample{};
};

[[nodiscard]] auto raw_sample(const std::span<const Byte> row, const SamplePosition position) noexcept
  -> std::uint16_t {
  if (position.bytes_per_sample == 2) {
    return detail::load_u16_le(
      row.subspan(position.index * detail::kBytesPerU16, detail::kBytesPerU16).first<detail::kBytesPerU16>());
  }
  return as_u8(detail::precondition_at(row, position.index));
}

using detail::ShadingLut;

[[nodiscard]] auto collect_calibration_group(const std::span<const std::vector<Byte>> streams,
                                             std::size_t& index,
                                             const std::size_t expected_bytes,
                                             std::vector<Byte>& output) -> bool {
  output.clear();
  output.reserve(expected_bytes);
  while (index < streams.size() && output.size() < expected_bytes) {
    const auto& chunk = detail::precondition_at(streams, index);
    ++index;
    output.insert(output.end(), chunk.begin(), chunk.end());
  }
  return output.size() == expected_bytes;
}

[[nodiscard]] auto build_shading_lut_impl(const std::span<const std::vector<Byte>> streams,
                                          const ScanOptions& options,
                                          const detail::CalibrationLayout& layout)
  -> std::optional<ShadingLut> {
  if (layout.raw_units < options.width || layout.width_span < layout.raw_units ||
      layout.cal1_bytes < detail::kUsbStreamOverhead ||
      layout.cal2_segment_bytes < detail::kUsbStreamOverhead || layout.cal2_segments == 0 ||
      layout.cal2_lines_per_segment == 0) {
    return std::nullopt;
  }
  std::size_t stream_index = 0;
  std::vector<Byte> cal1_chunks;
  if (!collect_calibration_group(streams, stream_index, layout.cal1_bytes, cal1_chunks)) {
    return std::nullopt;
  }
  cal1_chunks.resize(cal1_chunks.size() - detail::kUsbStreamOverhead);
  const std::size_t cal2_lines =
    static_cast<std::size_t>(layout.cal2_segments) * layout.cal2_lines_per_segment;
  std::vector<Byte> cal2_chunks;
  cal2_chunks.reserve(cal2_lines * static_cast<std::size_t>(layout.width_span) * detail::kRgb16BytesPerPixel);
  for (std::uint32_t segment = 0; segment < layout.cal2_segments; ++segment) {
    std::vector<Byte> segment_chunks;
    if (!collect_calibration_group(streams, stream_index, layout.cal2_segment_bytes, segment_chunks) ||
        segment_chunks.size() < detail::kUsbStreamOverhead) {
      return std::nullopt;
    }
    cal2_chunks.insert(
      cal2_chunks.end(), segment_chunks.begin(), segment_chunks.end() - detail::kUsbStreamOverhead);
  }
  const std::size_t columns = layout.width_span;
  const std::size_t samples_per_line = columns * 3U;
  const std::size_t cal1_expected = detail::kCalibration1Lines * samples_per_line * detail::kBytesPerU16;
  if (const std::size_t cal2_expected = cal2_lines * samples_per_line * 2U;
      cal1_chunks.size() != cal1_expected || cal2_chunks.size() != cal2_expected) {
    return std::nullopt;
  }
  std::vector white(samples_per_line, 0.0);
  std::vector dark(samples_per_line, 0.0);
  const std::span<const Byte> cal1_view(cal1_chunks);
  const std::span<const Byte> cal2_view(cal2_chunks);
  for (std::size_t line = 0; line < detail::kCalibration1Lines; ++line) {
    auto white_sample = white.begin();
    for (std::size_t sample = 0; sample < samples_per_line; ++sample) {
      const auto bytes =
        cal1_view.subspan(((line * samples_per_line) + sample) * detail::kBytesPerU16, detail::kBytesPerU16)
          .first<detail::kBytesPerU16>();
      *white_sample++ += static_cast<double>(detail::load_u16_le(bytes));
    }
  }
  for (std::size_t line = 0; line < cal2_lines; ++line) {
    auto dark_sample = dark.begin();
    for (std::size_t sample = 0; sample < samples_per_line; ++sample) {
      const auto bytes =
        cal2_view.subspan(((line * samples_per_line) + sample) * detail::kBytesPerU16, detail::kBytesPerU16)
          .first<detail::kBytesPerU16>();
      *dark_sample++ += static_cast<double>(detail::load_u16_le(bytes));
    }
  }
  auto white_sample = white.begin();
  auto dark_sample = dark.begin();
  for (std::size_t sample = 0; sample < samples_per_line; ++sample) {
    *white_sample++ /= static_cast<double>(detail::kCalibration1Lines);
    *dark_sample++ /= static_cast<double>(cal2_lines);
  }
  ShadingLut result;
  result.dark.resize(static_cast<std::size_t>(options.width) * 3U);
  result.gain.resize(static_cast<std::size_t>(options.width) * 3U);
  // The native calibration profile has width_span columns across the same window that produces
  // raw_units image pixels. At 100, 200, and 300 DPI width_span is wider than raw_units, so sample
  // the profile at x * width_span / raw_units instead of reusing the leftmost columns.
  for (std::uint32_t x = 0; x < options.width; ++x) {
    const std::uint64_t numerator = static_cast<std::uint64_t>(x) * layout.width_span;
    const std::size_t lower = std::min<std::size_t>(numerator / layout.raw_units, columns - 1U);
    const std::size_t upper = std::min<std::size_t>(lower + 1U, columns - 1U);
    const double fraction =
      static_cast<double>(numerator % layout.raw_units) / static_cast<double>(layout.raw_units);
    for (std::uint32_t channel = 0; channel < 3U; ++channel) {
      const std::size_t lower_index = (lower * 3U) + channel;
      const std::size_t upper_index = (upper * 3U) + channel;
      const double sample_white =
        (white.at(lower_index) * (1.0 - fraction)) + (white.at(upper_index) * fraction);
      const double sample_dark =
        (dark.at(lower_index) * (1.0 - fraction)) + (dark.at(upper_index) * fraction);
      const double denom = sample_white - sample_dark;
      if (!(denom > 1.0)) {
        return std::nullopt;
      }
      const std::size_t destination = (static_cast<std::size_t>(x) * 3U) + channel;
      result.dark.at(destination) = sample_dark;
      result.gain.at(destination) = detail::kU16MaxReal / denom;
    }
  }
  return result;
}

class NativeIo {
public:
  NativeIo(Transport& transport, const std::chrono::milliseconds timeout, std::atomic<bool>& cancelled)
    : transport_(std::ref(transport)), timeout_(timeout), cancelled_(std::ref(cancelled)) {}

  void set_cancel_query(CancelQuery query) { cancel_query_ = std::move(query); }

  [[nodiscard]] auto cancel_requested() const -> bool {
    if (cancelled_.get().load()) {
      return true;
    }
    if (cancel_query_ && cancel_query_()) {
      cancelled_.get().store(true);
      return true;
    }
    return false;
  }

  [[nodiscard]] auto write_exact(const std::span<const Byte> data) const -> Result<void> {
    std::size_t offset = 0;
    while (offset < data.size()) {
      if (cancel_requested()) {
        return std::unexpected(make_error(SCANNER_STATUS_CANCELLED, SCANNER_DIAGNOSTIC_SCAN_CANCELLED));
      }
      auto result = transport_.get().write_bulk(data.subspan(offset), timeout_);
      if (!result) {
        return std::unexpected(result.error());
      }
      if (*result == 0) {
        return std::unexpected(make_transfer_error(SCANNER_STATUS_IO,
                                                   SCANNER_DIAGNOSTIC_USB_WRITE_NO_PROGRESS,
                                                   SCANNER_USB_DIRECTION_WRITE,
                                                   timeout_.count()));
      }
      offset += *result;
    }
    return {};
  }

  [[nodiscard]] auto read_exact(const std::size_t size) const -> Result<std::vector<Byte>> {
    std::vector<Byte> buffer(size);
    std::size_t offset = 0;
    while (offset < size) {
      constexpr std::size_t kMaxBulkReadChunk = detail::kUsbStreamLimit;
      if (cancel_requested()) {
        return std::unexpected(make_error(SCANNER_STATUS_CANCELLED, SCANNER_DIAGNOSTIC_SCAN_CANCELLED));
      }
      const std::size_t chunk = std::min(size - offset, kMaxBulkReadChunk);
      auto result = transport_.get().read_bulk(std::span(buffer).subspan(offset, chunk), timeout_);
      if (!result) {
        return std::unexpected(result.error());
      }
      if (*result == 0) {
        return std::unexpected(make_transfer_error(SCANNER_STATUS_IO,
                                                   SCANNER_DIAGNOSTIC_USB_READ_NO_PROGRESS,
                                                   SCANNER_USB_DIRECTION_READ,
                                                   timeout_.count()));
      }
      offset += *result;
    }
    return buffer;
  }

  [[nodiscard]] auto expect_ack() const -> Result<void> {
    auto result = read_exact(1);
    if (!result) {
      return std::unexpected(result.error());
    }
    if (result->empty() || result->front() != make_byte(detail::kAckByte)) {
      return std::unexpected(make_protocol_error(SCANNER_STATUS_PROTOCOL,
                                                 SCANNER_DIAGNOSTIC_COMMAND_NOT_ACKNOWLEDGED,
                                                 detail::kNativePrefix,
                                                 detail::kAckByte,
                                                 result->empty() ? std::uint8_t{0} : as_u8(result->front())));
    }
    return {};
  }

private:
  std::reference_wrapper<Transport> transport_;
  std::chrono::milliseconds timeout_;
  std::reference_wrapper<std::atomic<bool>> cancelled_;
  CancelQuery cancel_query_;
};

void request_device_scan_cancel(Transport& transport, const std::chrono::milliseconds timeout) noexcept {
  // The official Windows interpreter sends 1E 18, waits 1000 ms for the scan to settle and flush,
  // then reads one reply byte. Reading immediately can consume stale image-stream data and leave
  // the device unresponsive to the next status poll.
  transport.clear_cancel();
  const std::array cancel_command{
    make_byte(detail::kNativePrefix),
    make_byte(detail::kNativeCancelScan),
  };
  std::size_t offset = 0;
  while (offset < cancel_command.size()) {
    auto result = transport.write_bulk(std::span(cancel_command).subspan(offset), timeout);
    if (!result || *result == 0) {
      return;
    }
    offset += *result;
  }
  std::this_thread::sleep_for(kCancelSettleDelay);
  std::array<Byte, 1> reply{};
  // Drain the reply without replacing the original scan error if cancellation fails.
  [[maybe_unused]] const auto cancel_reply = transport.read_bulk(reply, timeout);
}

void write_best_effort(Transport& transport,
                       const std::span<const Byte> data,
                       const std::chrono::milliseconds timeout) noexcept {
  std::size_t offset = 0;
  while (offset < data.size()) {
    auto result = transport.write_bulk(data.subspan(offset), timeout);
    if (!result || *result == 0) {
      return;
    }
    offset += *result;
  }
}

void discard_reply_byte(Transport& transport, const std::chrono::milliseconds timeout) noexcept {
  std::array<Byte, 1> reply{};
  [[maybe_unused]] const auto read_result = transport.read_bulk(reply, timeout);
}

} // namespace

namespace detail {
auto build_shading_lut(const std::span<const std::vector<std::byte>> streams,
                       const ScanOptions& options,
                       const CalibrationLayout& layout) -> std::optional<ShadingLut> {
  return build_shading_lut_impl(streams, options, layout);
}
} // namespace detail

auto v30se_capabilities() -> DeviceCapabilities {
  DeviceCapabilities caps;
  caps.name = "Epson Perfection V30 SE";
  caps.vendor_id = detail::kV30SeVendorId;
  caps.product_id = detail::kV30SeProductId;
  caps.model_id = detail::kV30SeModelId;
  caps.optical_dpi = detail::kOpticalDpi;
  caps.resolutions = detail::kSupportedDpis;
  caps.max_x_base = detail::kMaxXBase;
  caps.max_y_base = detail::kMaxYBase;
  caps.expected_firmware_sha256 = std::string(kV30SeWindowsFirmwareSha256);
  return caps;
}

auto reference_gt_f720_capabilities() -> DeviceCapabilities {
  DeviceCapabilities caps = v30se_capabilities();
  caps.name = "Epson GT-F720 / Perfection V30 reference";
  caps.product_id = detail::kReferenceProductId;
  caps.expected_firmware_sha256 = std::string(kReferenceGtf720LinuxFirmwareSha256);
  return caps;
}

auto parse_device_info_prefix(const std::span<const std::byte, 42> block) noexcept
  -> std::array<std::uint32_t, detail::kInfoBlockPrefixWords> {
  std::array<std::uint32_t, detail::kInfoBlockPrefixWords> values{};
  std::size_t i = 0;
  for (auto& value : values) {
    value = detail::load_u32_le(
      block.subspan(i * detail::kBytesPerU32, detail::kBytesPerU32).first<detail::kBytesPerU32>());
    ++i;
  }
  return values;
}

namespace {

void update_device_status(DeviceStatus& status, const std::span<const Byte> reply) noexcept {
  if (reply.size() < 2) {
    return;
  }
  auto byte = reply.begin();
  status.status_byte = as_u8(*byte++);
  status.status_byte2 = as_u8(*byte);
  status.counter_query_mode =
    (status.status_byte2 & detail::kStatusCounterModeMask) == detail::kCounterStatusModeValue
      ? CounterQueryMode::status_1e86
      : CounterQueryMode::ack_1b25;
  status.firmware_loaded = (status.status_byte & detail::kStatusFirmwareLoadedMask) != 0;
}

[[nodiscard]] auto make_init_token() noexcept -> std::array<Byte, detail::kInitTokenBytes> {
  // Values copied from the official 8B interpreter's hour-granularity token arithmetic;
  // the exact calendar epoch convention is not documented.
  constexpr std::int64_t kTokenPeriod = 0x7861f80LL;
  constexpr std::int64_t kSecondsPerHour = 0xe10LL;
  std::int64_t now = std::time(nullptr);
  now = std::max<std::int64_t>(now, 0);
  if (constexpr std::int64_t kTokenThreshold = 0x3c266ffLL; now > kTokenThreshold) {
    constexpr std::int64_t kTokenEpoch = 0x3c26700LL;
    now -= kTokenEpoch;
  }
  const auto token = static_cast<std::uint32_t>(now % kTokenPeriod / kSecondsPerHour);
  return {
    make_byte(detail::kInitTokenPrefix),
    make_byte(0x00),
    make_byte(token & detail::kByteMask),
    make_byte((token >> detail::kBitsPerByte) & detail::kByteMask),
    make_byte((token >> (2U * detail::kBitsPerByte)) & detail::kByteMask),
    make_byte((token >> (3U * detail::kBitsPerByte)) & detail::kByteMask),
  };
}

} // namespace

struct V30SeDevice::Impl {
  std::shared_ptr<Transport> transport;
  DriverOptions options;
  DeviceCapabilities capabilities{v30se_capabilities()};
  DeviceStatus device_status{};
  bool opened{false};
  bool initialized{false};
  bool is_reference{false};
  std::atomic<bool> cancel_requested{false};
  std::vector<std::size_t> cal_trace;
  std::vector<std::vector<Byte>> calibration_streams;
  std::optional<ShadingMap> shading_map;

  Impl(std::shared_ptr<Transport> t, DriverOptions o) : transport(std::move(t)), options(std::move(o)) {}

  [[nodiscard]] static auto command_ack(const NativeIo& io, const std::initializer_list<std::uint8_t> command)
    -> Result<void> {
    if (const auto write = io.write_exact(bytes_of(command)); !write) {
      return std::unexpected(write.error());
    }
    return io.expect_ack();
  }

  [[nodiscard]] auto query_status(const NativeIo& io) -> Result<void> {
    if (const auto write = io.write_exact(bytes_of({detail::kEscPrefix, detail::kEscStatus})); !write) {
      return std::unexpected(write.error());
    }
    auto reply = io.read_exact(2);
    if (!reply) {
      return std::unexpected(reply.error());
    }
    update_device_status(device_status, *reply);
    return {};
  }

  [[nodiscard]] auto wait_until_ready(const NativeIo& io) -> Result<void> {
    // Official ESC/I command handling polls 1B 03 at 50 ms intervals until the busy bits clear;
    // the 1B40 branch and the status-preparation path share this condition. Polling status avoids
    // sending initialization or scan setup while the mechanism is still returning from the
    // previous operation.
    const auto deadline = std::chrono::steady_clock::now() + options.io_timeout;
    while (true) {
      if (auto status = query_status(io); !status) {
        return status;
      }
      if ((device_status.status_byte & detail::kStatusBusyMask) == 0U) {
        return {};
      }
      if (io.cancel_requested()) {
        return std::unexpected(make_error(SCANNER_STATUS_CANCELLED, SCANNER_DIAGNOSTIC_SCAN_CANCELLED));
      }
      if (std::chrono::steady_clock::now() >= deadline) {
        return std::unexpected(make_transfer_error(SCANNER_STATUS_TIMEOUT,
                                                   SCANNER_DIAGNOSTIC_DEVICE_BUSY_STATUS_POLL,
                                                   SCANNER_USB_DIRECTION_NONE,
                                                   options.io_timeout.count()));
      }
      std::this_thread::sleep_for(kBusyPollInterval);
    }
  }

  [[nodiscard]] auto upload_firmware_if_needed(const NativeIo& io) -> Result<void> {
    if (device_status.firmware_loaded) {
      return {};
    }
    if (!options.firmware_path) {
      return std::unexpected(
        make_error(SCANNER_STATUS_FIRMWARE_REQUIRED, SCANNER_DIAGNOSTIC_FIRMWARE_REQUIRED));
    }
    FirmwarePolicy policy = options.firmware_policy;
    if (is_reference) {
      policy.allow_reference_firmware = true;
    }
    auto firmware = load_firmware_file(*options.firmware_path, policy);
    if (!firmware) {
      return std::unexpected(firmware.error());
    }
    if (const auto start_upload =
          io.write_exact(bytes_of({detail::kEscPrefix, detail::kEscFirmwareUploadBegin}));
        !start_upload) {
      return std::unexpected(start_upload.error());
    }
    if (const auto upload_ack = io.expect_ack(); !upload_ack) {
      return std::unexpected(upload_ack.error());
    }
    const auto size = static_cast<std::uint32_t>(firmware->body.size());
    const std::array size_bytes{
      make_byte(size & 0xFFU),
      make_byte((size >> 8) & 0xFFU),
      make_byte((size >> 16) & 0xFFU),
      make_byte((size >> 24) & 0xFFU),
    };
    if (const auto size_write = io.write_exact(size_bytes); !size_write) {
      return std::unexpected(size_write.error());
    }
    if (const auto body_write = io.write_exact(std::span<const Byte>(firmware->body).first(65536));
        !body_write) {
      return std::unexpected(body_write.error());
    }
    if (const auto checksum_write = io.write_exact(std::span<const Byte>(firmware->body).last(1));
        !checksum_write) {
      return std::unexpected(checksum_write.error());
    }
    if (const auto data_ack = io.expect_ack(); !data_ack) {
      return std::unexpected(data_ack.error());
    }
    if (const auto end_upload = io.write_exact(bytes_of({detail::kEscPrefix, detail::kEscFirmwareUploadEnd}));
        !end_upload) {
      return std::unexpected(end_upload.error());
    }
    if (const auto end_upload_ack = io.expect_ack(); !end_upload_ack) {
      return std::unexpected(end_upload_ack.error());
    }
    if (const auto boot = io.write_exact(bytes_of({detail::kFirmwareBootByte})); !boot) {
      return std::unexpected(boot.error());
    }
    if (const auto boot_ack = io.expect_ack(); !boot_ack) {
      return std::unexpected(boot_ack.error());
    }
    device_status.firmware_loaded = true;
    return {};
  }

  [[nodiscard]] auto initialize_native(const NativeIo& io) -> Result<void> {
    if (auto result = command_ack(io, {detail::kNativePrefix, detail::kNativeSessionControl93}); !result) {
      return result;
    }
    if (auto result = io.write_exact(bytes_of({detail::kControlEnableByte})); !result) {
      return result;
    }
    if (auto result = io.expect_ack(); !result) {
      return result;
    }
    if (auto result = command_ack(io, {detail::kNativePrefix, detail::kNativeInitHandshake8E}); !result) {
      return result;
    }
    if (auto result = io.write_exact(make_init_token()); !result) {
      return result;
    }
    if (auto result = io.expect_ack(); !result) {
      return result;
    }
    return query_status(io);
  }

  [[nodiscard]] auto reset_and_refresh_info(const NativeIo& io) -> Result<void> {
    if (auto result = io.write_exact(bytes_of({detail::kNativePrefix, detail::kNativeDeviceInfo})); !result) {
      return result;
    }
    auto info = io.read_exact(detail::kDeviceInfoBlockSize);
    if (!info) {
      return std::unexpected(info.error());
    }
    std::copy_n(info->begin(), detail::kDeviceInfoBlockSize, device_status.info_block.begin());
    for (int query = 0; query < 3; ++query) {
      if (auto result = query_status(io); !result) {
        return result;
      }
    }
    if (auto result = io.write_exact(bytes_of({detail::kEscPrefix, detail::kEscSoftwareReset})); !result) {
      return result;
    }
    if (auto result = io.expect_ack(); !result) {
      return result;
    }
    if (auto result = io.write_exact(bytes_of({detail::kNativePrefix, detail::kNativeDeviceInfo})); !result) {
      return result;
    }
    auto post_reset_info = io.read_exact(detail::kDeviceInfoBlockSize);
    if (!post_reset_info) {
      return std::unexpected(post_reset_info.error());
    }
    std::copy_n(post_reset_info->begin(), detail::kDeviceInfoBlockSize, device_status.info_block.begin());
    for (int query = 0; query < 2; ++query) {
      if (auto result = query_status(io); !result) {
        return result;
      }
    }
    return {};
  }

  [[nodiscard]] auto initialize_session(const NativeIo& io) -> Result<void> {
    if (auto result = wait_until_ready(io); !result) {
      return result;
    }
    if (auto result = upload_firmware_if_needed(io); !result) {
      return result;
    }
    if (auto result = initialize_native(io); !result) {
      return result;
    }
    return reset_and_refresh_info(io);
  }
};

V30SeDevice::V30SeDevice(std::shared_ptr<Transport> transport, DriverOptions options)
  : impl_(std::make_unique<Impl>(std::move(transport), std::move(options))) {}

V30SeDevice::~V30SeDevice() {
  [[maybe_unused]] const auto close_result = close();
}

auto V30SeDevice::open() const -> Result<void> {
  if (!impl_->transport) {
    return std::unexpected(make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_TRANSPORT_NULL));
  }
  if (impl_->opened) {
    return std::unexpected(
      make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_DEVICE_ALREADY_OPEN));
  }
  impl_->cancel_requested.store(false);
  impl_->transport->clear_cancel();
  impl_->is_reference = false;

  TransportOpenOptions open_options;
  open_options.vendor_id = detail::kV30SeVendorId;
  open_options.product_id = detail::kV30SeProductId;
  open_options.timeout = impl_->options.io_timeout;

  auto opened = impl_->transport->open(open_options);
  if (!opened && impl_->options.allow_reference_hardware) {
    open_options.product_id = detail::kReferenceProductId;
    opened = impl_->transport->open(open_options);
    if (opened) {
      impl_->is_reference = true;
    }
  }
  if (!opened) {
    impl_->is_reference = false;
    return std::unexpected(opened.error());
  }

  impl_->capabilities = impl_->is_reference ? reference_gt_f720_capabilities() : v30se_capabilities();
  if (opened->product_id != impl_->capabilities.product_id) {
    [[maybe_unused]] const auto close_result = impl_->transport->close();
    return std::unexpected(make_usb_device_error(SCANNER_STATUS_DEVICE_MISMATCH,
                                                 SCANNER_DIAGNOSTIC_USB_PID_MISMATCH,
                                                 detail::kV30SeVendorId,
                                                 impl_->capabilities.product_id,
                                                 opened->vendor_id,
                                                 opened->product_id));
  }
  impl_->opened = true;

  const NativeIo io(*impl_->transport, impl_->options.io_timeout, impl_->cancel_requested);
  if (auto result = impl_->initialize_session(io); !result) {
    [[maybe_unused]] const auto close_result = impl_->transport->close();
    impl_->opened = false;
    return std::unexpected(std::move(result.error()));
  }

  impl_->initialized = true;
  return {};
}

auto V30SeDevice::close() const noexcept -> Result<void> {
  if (!impl_ || !impl_->opened) {
    return {};
  }
  const bool was_initialized = impl_->initialized;
  impl_->opened = false;
  impl_->initialized = false;
  if (was_initialized) {
    // The official x64 interpreter closes a session through INTClose/DllMain cleanup: send 1E 93,
    // consume its ACK, write 0x00, then consume the final byte. I/O failures are ignored before the
    // host transport is closed.
    impl_->transport->clear_cancel();
    const std::array session_control{
      make_byte(detail::kNativePrefix),
      make_byte(detail::kNativeSessionControl93),
    };
    const std::array disable_session{make_byte(detail::kControlDisableByte)};
    write_best_effort(*impl_->transport, session_control, impl_->options.io_timeout);
    discard_reply_byte(*impl_->transport, impl_->options.io_timeout);
    write_best_effort(*impl_->transport, disable_session, impl_->options.io_timeout);
    discard_reply_byte(*impl_->transport, impl_->options.io_timeout);
  }
  return impl_->transport->close();
}

auto V30SeDevice::is_open() const noexcept -> bool {
  return impl_ && impl_->opened;
}

auto V30SeDevice::capabilities() const noexcept -> const DeviceCapabilities& {
  return impl_->capabilities;
}

auto V30SeDevice::status() const noexcept -> const DeviceStatus& {
  return impl_->device_status;
}

auto V30SeDevice::cancel() const -> Result<void> {
  if (!impl_) {
    return std::unexpected(make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_DEVICE_NOT_INITIALIZED));
  }
  impl_->cancel_requested.store(true);
  return impl_->transport->cancel();
}

auto V30SeDevice::calibration_trace() const noexcept -> const std::vector<std::size_t>& {
  return impl_->cal_trace;
}

auto V30SeDevice::calibration_streams() const noexcept -> const std::vector<std::vector<Byte>>& {
  return impl_->calibration_streams;
}

auto V30SeDevice::last_shading_map() const noexcept -> const std::optional<ShadingMap>& {
  return impl_->shading_map;
}

// A single USB transaction state machine preserves exact wire ordering.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
auto V30SeDevice::scan(const ScanOptions& options,
                       const ScanProgressCallback& progress,
                       CancelQuery cancelled) const -> Result<Image> {
  if (!impl_ || !impl_->opened || !impl_->initialized) {
    return std::unexpected(make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_DEVICE_NOT_OPEN));
  }
  if (auto valid = validate_scan_options(options); !valid) {
    return std::unexpected(valid.error());
  }

  const auto max_x = static_cast<std::uint64_t>(impl_->capabilities.max_x_base) * options.x_dpi /
                     impl_->capabilities.optical_dpi;
  const auto max_y = static_cast<std::uint64_t>(impl_->capabilities.max_y_base) * options.y_dpi /
                     impl_->capabilities.optical_dpi;
  if (static_cast<std::uint64_t>(options.left) + options.width > max_x ||
      static_cast<std::uint64_t>(options.top) + options.height > max_y) {
    return std::unexpected(make_scan_geometry_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                                    SCANNER_DIAGNOSTIC_SCAN_AREA_OUT_OF_BOUNDS,
                                                    options.x_dpi,
                                                    options.y_dpi,
                                                    options.left,
                                                    options.top,
                                                    options.width,
                                                    options.height));
  }

  const bool use_ack_1b25 = impl_->device_status.counter_query_mode == CounterQueryMode::ack_1b25;
  auto plan_result = detail::build_scan_plan(options, use_ack_1b25, impl_->device_status.info_block);
  if (!plan_result) {
    return std::unexpected(plan_result.error());
  }

  auto output = make_image(options.width, options.height, pixel_format_for(options));
  if (!output) {
    return std::unexpected(output.error());
  }

  impl_->cancel_requested.store(false);
  impl_->transport->clear_cancel();
  impl_->cal_trace.clear();
  impl_->calibration_streams.clear();
  impl_->shading_map.reset();
  NativeIo io(*impl_->transport, impl_->options.io_timeout, impl_->cancel_requested);
  io.set_cancel_query(std::move(cancelled));
  if (auto ready = impl_->wait_until_ready(io); !ready) {
    return std::unexpected(ready.error());
  }

  std::uint32_t rows_decoded = 0;
  std::uint64_t bytes_received = 0;
  const std::uint32_t green_offset = detail::rgb_channel_row_offset(options.x_dpi, detail::RgbChannel::green);
  const std::uint32_t blue_offset = detail::rgb_channel_row_offset(options.x_dpi, detail::RgbChannel::blue);
  const std::size_t ring_rows = static_cast<std::size_t>(blue_offset) + 1U;
  std::vector<std::uint16_t> green_ring(ring_rows * options.width, 0);
  std::vector<std::uint16_t> blue_ring(ring_rows * options.width, 0);
  const std::span green_ring_view(green_ring);
  const std::span blue_ring_view(blue_ring);
  std::uint32_t raw_rows_decoded = 0;
  const auto calibration_layout = detail::calibration_layout(options);
  bool shading_ready = false;

  bool scan_started = false;
  // Nested phases follow the native command stream sequentially.
  // NOLINTNEXTLINE(readability-function-cognitive-complexity)
  const auto plan_status = [&] -> Result<void> {
    for (const auto& [write, reads] : *plan_result) {
      if (!write.empty()) {
        std::size_t offset = 0;
        while (offset < write.size()) {
          const std::size_t chunk =
            std::min(write.size() - offset, static_cast<std::size_t>(detail::kUsbWriteChunkLimit));
          if (const auto write_result = io.write_exact(std::span(write).subspan(offset, chunk));
              !write_result) {
            return std::unexpected(write_result.error());
          }
          offset += chunk;
        }
      }
      for (const auto& [size, kind, image] : reads) {
        auto data_result = io.read_exact(size);
        if (!data_result) {
          return std::unexpected(data_result.error());
        }
        auto& data = *data_result;

        switch (kind) {
        case detail::ReadKind::ack:
          if (data.empty() || data.front() != make_byte(detail::kAckByte)) {
            return std::unexpected(make_protocol_error(SCANNER_STATUS_PROTOCOL,
                                                       SCANNER_DIAGNOSTIC_COMMAND_UNEXPECTED_RESPONSE,
                                                       detail::kNativePrefix,
                                                       detail::kAckByte,
                                                       data.empty() ? std::uint8_t{0} : as_u8(data.front())));
          }
          break;
        case detail::ReadKind::status:
          update_device_status(impl_->device_status, data);
          break;
        case detail::ReadKind::status_poll: {
          update_device_status(impl_->device_status, data);
          const auto deadline = std::chrono::steady_clock::now() + impl_->options.io_timeout;
          while ((impl_->device_status.status_byte & detail::kStatusBusyMask) != 0U) {
            if (io.cancel_requested()) {
              return std::unexpected(make_error(SCANNER_STATUS_CANCELLED, SCANNER_DIAGNOSTIC_SCAN_CANCELLED));
            }
            if (std::chrono::steady_clock::now() >= deadline) {
              return std::unexpected(make_transfer_error(SCANNER_STATUS_TIMEOUT,
                                                         SCANNER_DIAGNOSTIC_DEVICE_BUSY_STATUS_POLL,
                                                         SCANNER_USB_DIRECTION_NONE,
                                                         impl_->options.io_timeout.count()));
            }
            std::this_thread::sleep_for(kBusyPollInterval);
            if (const auto poll_write = io.write_exact(bytes_of({detail::kEscPrefix, detail::kEscStatus}));
                !poll_write) {
              return std::unexpected(poll_write.error());
            }
            auto poll_reply = io.read_exact(2);
            if (!poll_reply) {
              return std::unexpected(poll_reply.error());
            }
            update_device_status(impl_->device_status, *poll_reply);
          }
          break;
        }
        case detail::ReadKind::poll_1e04: {
          scan_started = true;
          const auto deadline = std::chrono::steady_clock::now() + impl_->options.io_timeout;
          while (!data.empty() && as_u8(data.front()) == detail::kReadinessBusy) {
            if (io.cancel_requested()) {
              return std::unexpected(make_error(SCANNER_STATUS_CANCELLED, SCANNER_DIAGNOSTIC_SCAN_CANCELLED));
            }
            if (std::chrono::steady_clock::now() >= deadline) {
              return std::unexpected(make_transfer_error(SCANNER_STATUS_TIMEOUT,
                                                         SCANNER_DIAGNOSTIC_DEVICE_BUSY_READINESS_POLL,
                                                         SCANNER_USB_DIRECTION_NONE,
                                                         impl_->options.io_timeout.count()));
            }
            if (const auto poll_write =
                  io.write_exact(bytes_of({detail::kNativePrefix, detail::kNativeReadinessQuery}));
                !poll_write) {
              return std::unexpected(poll_write.error());
            }
            auto poll_reply = io.read_exact(1);
            if (!poll_reply) {
              return std::unexpected(poll_reply.error());
            }
            data = std::move(*poll_reply);
          }
          if (!data.empty() && as_u8(data.front()) == detail::kReadinessUnexpected) {
            const auto command = bytes_of({detail::kNativePrefix, detail::kNativeReadinessRecovery});
            if (const auto command_write = io.write_exact(command); !command_write) {
              return std::unexpected(command_write.error());
            }
            if (const auto command_ack = io.expect_ack(); !command_ack) {
              return std::unexpected(command_ack.error());
            }
            const auto payload = bytes_of({detail::kReadinessRecoveryPayload});
            if (const auto payload_write = io.write_exact(payload); !payload_write) {
              return std::unexpected(payload_write.error());
            }
            if (const auto payload_reply = io.read_exact(1); !payload_reply) {
              return std::unexpected(payload_reply.error());
            }
            return std::unexpected(make_protocol_error(SCANNER_STATUS_PROTOCOL,
                                                       SCANNER_DIAGNOSTIC_READINESS_RECOVERY,
                                                       detail::kNativeReadinessRecovery,
                                                       0,
                                                       detail::kReadinessUnexpected));
          }
          break;
        }
        case detail::ReadKind::counter:
          if (data.size() == 4) {
            impl_->device_status.maintenance_counter =
              detail::load_u32_le(std::span<const Byte>(data).first<detail::kBytesPerU32>());
          }
          break;
        case detail::ReadKind::info:
          if (data.size() == detail::kDeviceInfoBlockSize) {
            std::copy_n(data.begin(), detail::kDeviceInfoBlockSize, impl_->device_status.info_block.begin());
          }
          break;
        case detail::ReadKind::query:
          break;
        case detail::ReadKind::geometry:
          impl_->cal_trace.push_back(data.size());
          break;
        case detail::ReadKind::calibration:
          impl_->cal_trace.push_back(data.size());
          impl_->calibration_streams.push_back(std::move(data));
          break;
        case detail::ReadKind::image: {
          const auto& meta = image;
          if (data.size() !=
              (static_cast<std::size_t>(meta.lines) * meta.stride) + detail::kImageChunkTrailerBytes) {
            return std::unexpected(make_size_error(SCANNER_STATUS_PROTOCOL,
                                                   SCANNER_DIAGNOSTIC_IMAGE_CHUNK_SIZE_MISMATCH,
                                                   (static_cast<std::size_t>(meta.lines) * meta.stride) +
                                                     detail::kImageChunkTrailerBytes,
                                                   data.size()));
          }
          const std::size_t required_row_bytes =
            static_cast<std::size_t>(options.width) * detail::kRgbChannelCount * meta.bytes_per_sample;
          if (meta.bytes_per_sample == 0 || meta.valid_row_bytes > meta.stride ||
              meta.valid_row_bytes < required_row_bytes) {
            return std::unexpected(make_size_error(SCANNER_STATUS_PROTOCOL,
                                                   SCANNER_DIAGNOSTIC_IMAGE_CHUNK_SIZE_MISMATCH,
                                                   required_row_bytes,
                                                   meta.valid_row_bytes));
          }
          if (const std::uint8_t status = as_u8(data.at(data.size() - detail::kImageStatusOffsetFromEnd));
              (status & detail::kImageStatusErrorMask) != 0) {
            return std::unexpected(make_protocol_error(SCANNER_STATUS_PROTOCOL,
                                                       SCANNER_DIAGNOSTIC_IMAGE_CHUNK_FATAL_STATUS,
                                                       detail::kNativeReadChannel,
                                                       0,
                                                       status));
          }
          if (!shading_ready) {
            if (auto shading_lut = build_shading_lut(impl_->calibration_streams, options, calibration_layout);
                shading_lut) {
              impl_->shading_map = ShadingMap{
                .width = options.width,
                .channels = 3,
                .dark = shading_lut->dark,
                .gain = shading_lut->gain,
              };
            }
            shading_ready = true;
          }
          const std::span<const Byte> raw(data.data(), data.size() - detail::kImageChunkTrailerBytes);
          const std::uint32_t target_raw_rows = options.height + blue_offset;
          for (std::uint32_t line = 0; line < meta.lines && raw_rows_decoded < target_raw_rows; ++line) {
            const auto row_view =
              raw.subspan(static_cast<std::size_t>(line) * meta.stride, meta.valid_row_bytes);
            const auto src_bps = meta.bytes_per_sample;
            if (raw_rows_decoded < options.height) {
              const std::size_t blue_slot = raw_rows_decoded % ring_rows * options.width;
              auto blue_output = blue_ring_view.subspan(blue_slot, options.width).begin();
              for (std::uint32_t x = 0; x < options.width; ++x) {
                *blue_output++ = raw_sample(row_view,
                                            SamplePosition{
                                              .index = (static_cast<std::size_t>(x) * 3U) + 2,
                                              .bytes_per_sample = src_bps,
                                            });
              }
            }
            if (raw_rows_decoded < options.height + green_offset) {
              const std::size_t green_slot = raw_rows_decoded % ring_rows * options.width;
              auto green_output = green_ring_view.subspan(green_slot, options.width).begin();
              for (std::uint32_t x = 0; x < options.width; ++x) {
                *green_output++ = raw_sample(row_view,
                                             SamplePosition{
                                               .index = (static_cast<std::size_t>(x) * 3U) + 1,
                                               .bytes_per_sample = src_bps,
                                             });
              }
            }
            if (raw_rows_decoded >= blue_offset && raw_rows_decoded - blue_offset < options.height) {
              const std::uint32_t out_y = raw_rows_decoded - blue_offset;
              const std::size_t green_slot = (out_y + green_offset) % ring_rows * options.width;
              const std::size_t blue_slot = out_y % ring_rows * options.width;
              auto const out_row = output->row(out_y);
              const bool dst_rgb =
                output->format == PixelFormat::rgb8 || output->format == PixelFormat::rgb16;
              const bool dst_16 =
                output->format == PixelFormat::gray16 || output->format == PixelFormat::rgb16;
              auto green_input = green_ring_view.subspan(green_slot, options.width).begin();
              auto blue_input = blue_ring_view.subspan(blue_slot, options.width).begin();
              for (std::uint32_t x = 0; x < options.width; ++x) {
                const auto r_raw = raw_sample(row_view,
                                              SamplePosition{
                                                .index = static_cast<std::size_t>(x) * 3U,
                                                .bytes_per_sample = src_bps,
                                              });
                const auto g_raw = *green_input++;
                const auto b_raw = *blue_input++;
                const auto to_u16 = [&](const std::uint16_t sample) -> std::uint16_t {
                  const double raw16 = src_bps == 2 ? static_cast<double>(sample)
                                                    : static_cast<double>(sample) * detail::kU8ToU16Scale;
                  return static_cast<std::uint16_t>(std::clamp(raw16, 0.0, detail::kU16MaxReal));
                };
                const auto r16 = to_u16(r_raw);
                const auto g16 = to_u16(g_raw);
                const auto b16 = to_u16(b_raw);
                if (dst_rgb) {
                  if (dst_16) {
                    const auto base = static_cast<std::size_t>(x) * detail::kRgb16BytesPerPixel;
                    auto output_byte = out_row.subspan(base, detail::kRgb16BytesPerPixel).begin();
                    *output_byte++ = u16_low_byte(r16);
                    *output_byte++ = u16_high_byte(r16);
                    *output_byte++ = u16_low_byte(g16);
                    *output_byte++ = u16_high_byte(g16);
                    *output_byte++ = u16_low_byte(b16);
                    *output_byte = u16_high_byte(b16);
                  } else {
                    const auto base = static_cast<std::size_t>(x) * 3U;
                    auto output_byte = out_row.subspan(base, 3U).begin();
                    *output_byte++ = make_byte(
                      static_cast<std::uint8_t>(static_cast<std::uint32_t>(r16) >> detail::kBitsPerByte));
                    *output_byte++ = make_byte(
                      static_cast<std::uint8_t>(static_cast<std::uint32_t>(g16) >> detail::kBitsPerByte));
                    *output_byte = make_byte(
                      static_cast<std::uint8_t>(static_cast<std::uint32_t>(b16) >> detail::kBitsPerByte));
                  }
                } else {
                  if (src_bps == 2) {
                    // The official Windows interpreter uses (25*R + 78*G + 25*B) >> 7 for
                    // both 8-bit and 16-bit grayscale output.
                    const auto weighted =
                      ((detail::kFixedLumaRedWeight * static_cast<std::uint32_t>(r16)) +
                       (detail::kFixedLumaGreenWeight * static_cast<std::uint32_t>(g16)) +
                       (detail::kFixedLumaBlueWeight * static_cast<std::uint32_t>(b16))) >>
                      detail::kFixedLumaShift;
                    if (dst_16) {
                      const auto value = static_cast<std::uint16_t>(weighted);
                      auto output_byte =
                        out_row
                          .subspan(static_cast<std::size_t>(x) * detail::kBytesPerU16, detail::kBytesPerU16)
                          .begin();
                      *output_byte++ = u16_low_byte(value);
                      *output_byte = u16_high_byte(value);
                    } else {
                      detail::precondition_at(out_row, x) =
                        make_byte(static_cast<std::uint8_t>(weighted >> detail::kBitsPerByte));
                    }
                  } else {
                    const auto r8 = static_cast<std::uint32_t>(r16 >> 8);
                    const auto g8 = static_cast<std::uint32_t>(g16 >> 8);
                    const auto b8 = static_cast<std::uint32_t>(b16 >> 8);
                    const auto weighted =
                      ((detail::kFixedLumaRedWeight * r8) + (detail::kFixedLumaGreenWeight * g8) +
                       (detail::kFixedLumaBlueWeight * b8)) >>
                      detail::kFixedLumaShift;
                    if (dst_16) {
                      const auto value = static_cast<std::uint16_t>(
                        weighted * static_cast<std::uint32_t>(detail::kU8ToU16Scale));
                      auto output_byte =
                        out_row
                          .subspan(static_cast<std::size_t>(x) * detail::kBytesPerU16, detail::kBytesPerU16)
                          .begin();
                      *output_byte++ = u16_low_byte(value);
                      *output_byte = u16_high_byte(value);
                    } else {
                      detail::precondition_at(out_row, x) = make_byte(static_cast<std::uint8_t>(weighted));
                    }
                  }
                }
              }
              ++rows_decoded;
              if (progress) {
                progress(ScanProgress{
                  .bytes_received = bytes_received + meta.stride,
                  .rows_received = rows_decoded,
                  .total_rows = options.height,
                  .fraction = static_cast<double>(rows_decoded) / static_cast<double>(options.height),
                });
              }
            }
            ++raw_rows_decoded;
            bytes_received += meta.stride;
          }
          break;
        }
        }
      }
    }
    return {};
  }();

  if (!plan_status) {
    if (scan_started && plan_status.error().status == SCANNER_STATUS_CANCELLED) {
      request_device_scan_cancel(*impl_->transport, impl_->options.io_timeout);
    }
    return std::unexpected(plan_status.error());
  }

  if (rows_decoded < options.height) {
    return std::unexpected(make_rows_error(
      SCANNER_STATUS_PROTOCOL, SCANNER_DIAGNOSTIC_NATIVE_SCAN_INCOMPLETE, rows_decoded, options.height));
  }
  return std::move(*output);
}

} // namespace scanner::core
