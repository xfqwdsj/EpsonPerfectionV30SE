#include "scanner/transport/mock_transport.hpp"

#include "native_profile.hpp"
#include "scanner/core/backend_registry.hpp"
#include "scanner/core/detail/numeric.hpp"
#include "scanner/core/detail/v30se_constants.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/transport.hpp"
#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "scanner/transport/mock_c_api.h"
#include "v30se_protocol.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <memory>
#include <mutex>
#include <new>
#include <span>
#include <utility>
#include <vector>

namespace scanner::core {
namespace {

using Byte = std::byte;

constexpr std::uint32_t kMockMaintenanceCounter = 0x09E4U;
constexpr std::uint8_t kMockBulkInEndpoint = 0x82U;
constexpr std::size_t kMockQueryPayloadBytes = 12U;
constexpr std::size_t kMockQuery87ReplyBytes = 10U;
constexpr std::size_t kMockQueryFFReplyBytes = 5U;
constexpr std::size_t kFirmwareUploadSizePrefixBytes = 4U;
constexpr std::size_t kLutHeaderBytes = 8U;
constexpr std::uint32_t kMaxFirmwareUploadBytes = 1U << 20U;

[[nodiscard]] auto make_byte(std::uint8_t value) noexcept -> Byte {
  return static_cast<Byte>(value);
}

[[nodiscard]] auto as_u8(const Byte value) noexcept -> std::uint8_t {
  return std::to_integer<std::uint8_t>(value);
}

struct Response {
  std::vector<Byte> data;
  std::size_t offset{};
};

} // namespace

struct MockTransport::Impl {
  MockScannerOptions options;
  UsbDeviceInfo info;
  bool opened{false};
  bool firmware_loaded{false};
  int upload_stage{0}; // 0=idle, 1=awaiting 4+size+1 firmware bytes, 2=upload ACKed, 3=awaiting boot byte
  std::vector<Byte> upload_bytes;
  std::deque<Response> responses;
  std::vector<std::vector<Byte>> history;
  std::mutex mutex;
  std::atomic<bool> cancelled{false};

  std::uint8_t payload_command{0};
  bool expect_payload{false};
  bool expect_counter_payload{false};
  bool table_header_seen{false};

  std::size_t read_channel_count{0};
  bool stream_pending{false};
  std::uint8_t stream_command{0};
  std::uint32_t image_row_cursor{0};

  bool have_param{false};
  std::size_t startup_busy_status_polls_remaining{0};
  std::size_t busy_status_polls_remaining{0};
  std::size_t busy_1e04_polls_remaining{0};
  std::size_t unexpected_1e04_polls_remaining{0};
  std::array<Byte, detail::kDeviceInfoBlockSize> param{};
  bool protocol_error_injected{false};

  explicit Impl(MockScannerOptions opts)
    : options(std::move(opts)), firmware_loaded(options.firmware_loaded),
      startup_busy_status_polls_remaining(options.startup_busy_status_polls),
      busy_status_polls_remaining(options.busy_status_polls),
      busy_1e04_polls_remaining(options.busy_1e04_polls),
      unexpected_1e04_polls_remaining(options.unexpected_1e04_polls) {

    info.vendor_id = options.vendor_id;
    info.product_id = options.product_id;
    info.configuration_value = 1;
    info.interface_number = 0;
    info.bulk_in_endpoint = kMockBulkInEndpoint;
    info.bulk_out_endpoint = 0x01;
    info.product = options.product_id == detail::kV30SeProductId ? "Epson Perfection V30 SE (mock)"
                                                                 : "Epson 8B reference (mock)";
    info.serial = "MOCK-V30SE";
    if (options.info_block.size() == detail::kDeviceInfoBlockSize) {
      std::copy_n(options.info_block.begin(),
                  detail::kDeviceInfoBlockSize,
                  param.begin()); // Default block until 1E57 arrives.
    }
  }

  void push(std::vector<Byte> data) { responses.push_back(Response{.data = std::move(data), .offset = 0}); }

  void push_counter_reply() {
    push({
      make_byte(kMockMaintenanceCounter & detail::kByteMask),
      make_byte((kMockMaintenanceCounter >> detail::kBitsPerByte) & detail::kByteMask),
      Byte{0},
      Byte{0},
    });
  }

  // Wire order fixes the prefix byte before the command byte.
  // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
  void handle_command(const std::uint8_t prefix, const std::uint8_t code) {
    expect_payload = false;
    table_header_seen = false;
    stream_pending = false;
    payload_command = 0;

    if (prefix == detail::kEscPrefix) {
      switch (code) {
      case detail::kEscStatus: {
        auto first =
          firmware_loaded
            ? options.status_byte
            : static_cast<std::uint8_t>(static_cast<std::uint32_t>(options.status_byte) &
                                        ~static_cast<std::uint32_t>(detail::kStatusFirmwareLoadedMask));
        if (startup_busy_status_polls_remaining > 0) {
          first = options.busy_status_byte;
          --startup_busy_status_polls_remaining;
        } else if (have_param && busy_status_polls_remaining > 0) {
          first = options.busy_status_byte;
          --busy_status_polls_remaining;
        }
        push({make_byte(first), make_byte(options.status_byte2)});
        return;
      }
      case detail::kEscSoftwareReset:
      case detail::kEscFirmwareUploadEnd:
        push({make_byte(detail::kAckByte)});
        return;
      case detail::kEscCounterQuery:
        push({make_byte(detail::kAckByte)});
        expect_counter_payload = true;
        return;
      case detail::kEscFirmwareUploadBegin:
        push({make_byte(detail::kAckByte)});
        upload_stage = 1;
        upload_bytes.clear();
        return;
      default:
        push({make_byte(detail::kAckByte)});
        return;
      }
    }

    switch (code) {
    case detail::kNativeDeviceInfo:
      if (options.info_block.size() == detail::kDeviceInfoBlockSize) {
        push(std::vector(options.info_block.begin(), options.info_block.end()));
      } else {
        push(std::vector(detail::kDeviceInfoBlockSize, Byte{0}));
      }
      return;
    case detail::kNativeQuery97:
      push(std::vector(kMockQueryPayloadBytes, Byte{0}));
      return;
    case detail::kNativeQuery9B:
    case detail::kNativeQueryA1:
      push({Byte{0}});
      return;
    case detail::kNativeCancelScan:
      push({make_byte(detail::kAckByte)});
      return;
    case detail::kNativeReadinessQuery: {
      std::uint8_t value = 0;
      if (have_param && unexpected_1e04_polls_remaining > 0) {
        value = detail::kReadinessUnexpected;
        --unexpected_1e04_polls_remaining;
      } else if (have_param && busy_1e04_polls_remaining > 0) {
        value = detail::kReadinessBusy;
        --busy_1e04_polls_remaining;
      }
      push({make_byte(value)});
      return;
    }
    case detail::kNativeQuery92:
      push(std::vector(kMockQueryPayloadBytes, Byte{0}));
      return;
    case detail::kNativeQueryFF:
      push(std::vector(kMockQueryFFReplyBytes, Byte{0}));
      return;
    case detail::kNativeCounterStatus:
      push_counter_reply();
      return;
    case detail::kNativeReadChannel:
    case detail::kNativeReadChannelAlt:
      stream_pending = true;
      stream_command = code;
      if (code == detail::kNativeReadChannel) {
        ++read_channel_count;
      }
      if (code == detail::kNativeReadChannel && read_channel_count >= 4) {
        image_row_cursor = 0;
      }
      return;
    default:
      break;
    }

    if (options.inject_protocol_error && !protocol_error_injected && code == detail::kNativeScanParameters) {
      protocol_error_injected = true;
      push({make_byte(detail::kErrorReplyByte)});
      return;
    }

    push({make_byte(detail::kAckByte)});
    expect_payload = true;
    payload_command = code;
    if (code == detail::kNativeScanCheckpoint) {
      // 1E 05 is a scan-status command that only returns an ACK.
      expect_payload = false;
      payload_command = 0;
    }
  }

  void handle_upload_payload(std::span<const Byte> data) {
    upload_bytes.insert(upload_bytes.end(), data.begin(), data.end());
    if (upload_stage != 1 || upload_bytes.size() < kFirmwareUploadSizePrefixBytes) {
      return;
    }
    const auto expected =
      detail::load_u32_le(std::span<const Byte>(upload_bytes).first<detail::kBytesPerU32>());
    if (expected > kMaxFirmwareUploadBytes) {
      push({make_byte(detail::kErrorReplyByte)});
      upload_stage = 0;
      upload_bytes.clear();
      return;
    }
    if (upload_bytes.size() >= kFirmwareUploadSizePrefixBytes + expected) {
      push({make_byte(detail::kAckByte)});
      upload_stage = 2;
      upload_bytes.clear();
    }
  }

  void handle_payload(std::span<const Byte> data) {
    if (payload_command == detail::kNativeUploadTable && expect_payload) {
      if (data.size() == kLutHeaderBytes && !table_header_seen) {
        table_header_seen = true;
        return; // The 8-byte LUT header is followed by the table without an ACK.
      }
      push({make_byte(detail::kAckByte)});
      expect_payload = false;
      payload_command = 0;
      table_header_seen = false;
      return;
    }

    if (data.size() == detail::kDeviceInfoBlockSize) {
      std::copy_n(data.begin(), detail::kDeviceInfoBlockSize, param.begin());
      have_param = true;
      read_channel_count = 0;
      image_row_cursor = 0;
    }

    if (payload_command == detail::kNativeQuery87) {
      push(std::vector(kMockQuery87ReplyBytes, Byte{0}));
    } else {
      push({make_byte(detail::kAckByte)});
    }
    expect_payload = false;
    payload_command = 0;
  }

  void generate_stream(const std::size_t request_size, std::vector<Byte>& out) {
    out.assign(request_size, Byte{0});
    if (stream_command != detail::kNativeReadChannel || read_channel_count < 4 || !have_param ||
        request_size < detail::kImageChunkTrailerBytes) {
      return;
    }
    const std::span<const Byte> param_view(param);
    const auto dpi = detail::load_u32_le(param_view.first<detail::kBytesPerU32>());
    const auto width = detail::load_u32_le(
      param_view.subspan(detail::kParamWidthOffset, detail::kBytesPerU32).first<detail::kBytesPerU32>());
    const auto bps =
      param.at(detail::kParamDataFormatOffset) == make_byte(detail::kDataFormat16Bit) ? 2U : 1U;
    const auto aligned_width = (width + 15U) & ~15U;
    const auto tiles = dpi == 300 ? (aligned_width + 383U) / 384U : 1U;
    const auto raw_units = dpi == 300 ? tiles * 384U : aligned_width;
    const auto stride = raw_units * 3U * bps;
    if (stride == 0 || request_size < detail::kImageChunkTrailerBytes + stride) {
      return;
    }
    const auto lines = static_cast<std::uint32_t>((request_size - detail::kImageChunkTrailerBytes) / stride);
    const auto green_offset =
      detail::rgb_channel_row_offset(static_cast<std::uint16_t>(dpi), detail::RgbChannel::green);
    const auto blue_offset =
      detail::rgb_channel_row_offset(static_cast<std::uint16_t>(dpi), detail::RgbChannel::blue);
    const std::array channel_offsets{
      blue_offset,
      green_offset,
      0U,
    };
    for (std::uint32_t line = 0; line < lines; ++line) {
      const auto global_row = image_row_cursor + line;
      for (std::uint32_t x = 0; x < width; ++x) {
        for (std::uint32_t channel = 0; channel < detail::kRgbChannelCount; ++channel) {
          const std::size_t base = (static_cast<std::size_t>(line) * stride) +
                                   (static_cast<std::size_t>(x) * detail::kRgbChannelCount * bps) +
                                   (static_cast<std::size_t>(channel) * bps);
          const auto offset = channel_offsets.at(channel);
          const auto scene_row = global_row >= offset ? global_row - offset : 0U;
          const auto value = ((scene_row % 16U * 1024U) + (channel * 4096U) + (x * 3U) + 64U) &
                             (bps == 2 ? detail::kWordMask : detail::kByteMask);
          if (base + bps <= out.size()) {
            out.at(base) = make_byte(static_cast<std::uint8_t>(value & detail::kByteMask));
            if (bps == 2) {
              out.at(base + 1U) =
                make_byte(static_cast<std::uint8_t>((value >> detail::kBitsPerByte) & detail::kByteMask));
            }
          }
        }
      }
    }
    image_row_cursor += lines;
  }
};

MockTransport::MockTransport(MockScannerOptions options)
  : impl_(std::make_unique<Impl>(std::move(options))) {}

MockTransport::~MockTransport() = default;

auto MockTransport::open(const TransportOpenOptions& options) -> Result<UsbDeviceInfo> {
  std::scoped_lock const lock(impl_->mutex);
  if (options.vendor_id != impl_->options.vendor_id || options.product_id != impl_->options.product_id) {
    return std::unexpected(make_usb_device_error(SCANNER_STATUS_DEVICE_MISMATCH,
                                                 SCANNER_DIAGNOSTIC_MOCK_DEVICE_MISMATCH,
                                                 options.vendor_id,
                                                 options.product_id,
                                                 impl_->info.vendor_id,
                                                 impl_->info.product_id));
  }
  if (impl_->options.force_firmware_upload_once) {
    impl_->firmware_loaded = false;
  }
  impl_->opened = true;
  impl_->cancelled.store(false);
  return impl_->info;
}

auto MockTransport::close() noexcept -> Result<void> {
  std::scoped_lock const lock(impl_->mutex);
  impl_->opened = false;
  impl_->responses.clear();
  impl_->stream_pending = false;
  impl_->expect_counter_payload = false;
  impl_->upload_stage = 0;
  return {};
}

auto MockTransport::reset() -> Result<void> {
  std::scoped_lock const lock(impl_->mutex);
  return {};
}

auto MockTransport::write_bulk(std::span<const std::byte> data, const std::chrono::milliseconds timeout)
  -> Result<std::size_t> {
  static_cast<void>(timeout);
  std::scoped_lock const lock(impl_->mutex);
  if (!impl_->opened) {
    return std::unexpected(make_error(SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_MOCK_TRANSPORT_NOT_OPEN));
  }
  if (impl_->cancelled.load()) {
    return std::unexpected(make_error(SCANNER_STATUS_CANCELLED, SCANNER_DIAGNOSTIC_MOCK_TRANSPORT_CANCELLED));
  }
  impl_->history.emplace_back(data.begin(), data.end());
  if (data.empty()) {
    return 0;
  }

  if (impl_->upload_stage == 1) {
    impl_->handle_upload_payload(data);
    return data.size();
  }
  if (impl_->upload_stage == 2) {
    if (data.size() == 2 && as_u8(data.front()) == detail::kEscPrefix &&
        as_u8(detail::precondition_at(data, 1)) == detail::kEscFirmwareUploadEnd) {
      impl_->push({make_byte(detail::kAckByte)});
      impl_->upload_stage = 3;
      return 2;
    }
    return data.size();
  }
  if (impl_->upload_stage == 3 && data.size() == 1 && as_u8(data.front()) == detail::kFirmwareBootByte) {
    impl_->push({make_byte(detail::kAckByte)});
    impl_->firmware_loaded = true;
    impl_->upload_stage = 0;
    return 1;
  }

  if (impl_->expect_counter_payload) {
    if (data.size() == detail::kMaintenanceCounterKey.size() &&
        as_u8(detail::precondition_at(data, 0)) == detail::kMaintenanceCounterKey.at(0) &&
        as_u8(detail::precondition_at(data, 1)) == detail::kMaintenanceCounterKey.at(1) &&
        as_u8(detail::precondition_at(data, 2)) == detail::kMaintenanceCounterKey.at(2)) {
      impl_->push_counter_reply();
    } else {
      impl_->push({make_byte(detail::kErrorReplyByte)});
    }
    impl_->expect_counter_payload = false;
    return data.size();
  }

  if (impl_->expect_payload) {
    impl_->handle_payload(data);
    return data.size();
  }

  if (data.size() == 2 &&
      (as_u8(data.front()) == detail::kEscPrefix || as_u8(data.front()) == detail::kNativePrefix)) {
    impl_->handle_command(as_u8(data.front()), as_u8(detail::precondition_at(data, 1)));
    return 2;
  }

  impl_->stream_pending = false;
  return data.size();
}

auto MockTransport::read_bulk(std::span<std::byte> buffer, const std::chrono::milliseconds timeout)
  -> Result<std::size_t> {
  static_cast<void>(timeout);
  std::scoped_lock const lock(impl_->mutex);
  if (!impl_->opened) {
    return std::unexpected(make_error(SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_MOCK_TRANSPORT_NOT_OPEN));
  }
  if (impl_->cancelled.load()) {
    return std::unexpected(make_error(SCANNER_STATUS_CANCELLED, SCANNER_DIAGNOSTIC_MOCK_TRANSPORT_CANCELLED));
  }
  if (buffer.empty()) {
    return 0;
  }

  if (impl_->responses.empty() && impl_->stream_pending) {
    std::vector<Byte> generated;
    impl_->generate_stream(buffer.size(), generated);
    impl_->responses.push_back(Response{.data = std::move(generated), .offset = 0});
  }

  const std::size_t limit = impl_->options.max_read_chunk == 0
                              ? buffer.size()
                              : std::min(buffer.size(), impl_->options.max_read_chunk);
  if (impl_->responses.empty()) {
    std::fill_n(buffer.begin(), static_cast<std::ptrdiff_t>(limit), Byte{0});
    return limit;
  }

  auto& [data, offset] = impl_->responses.front();
  const std::size_t available = data.size() - offset;
  const std::size_t count = std::min(limit, available);
  std::copy_n(
    data.begin() + static_cast<std::ptrdiff_t>(offset), static_cast<std::ptrdiff_t>(count), buffer.begin());
  offset += count;
  if (offset == data.size()) {
    impl_->responses.pop_front();
  }
  return count;
}

auto MockTransport::cancel() -> Result<void> {
  impl_->cancelled.store(true);
  return {};
}

auto MockTransport::writes() const -> std::vector<std::vector<std::byte>> {
  std::scoped_lock const lock(impl_->mutex);
  return impl_->history;
}

void MockTransport::clear_cancel() noexcept {
  impl_->cancelled.store(false);
}

} // namespace scanner::core

namespace {

template <typename Fn> [[nodiscard]] auto guarded_mock_c_api(Fn&& fn) noexcept -> scanner_result {
  try {
    return std::forward<Fn>(fn)();
  } catch (const std::bad_alloc&) {
    return scanner::core::make_c_error(SCANNER_STATUS_OUT_OF_MEMORY, SCANNER_DIAGNOSTIC_OUT_OF_MEMORY);
  } catch (...) {
    return scanner::core::make_c_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_UNEXPECTED_EXCEPTION);
  }
}

} // namespace

extern "C" auto scanner_mock_install_transport_backend(void) -> int {
  const auto result = guarded_mock_c_api([] -> scanner_result {
    scanner::core::register_transport_factory(SCANNER_TRANSPORT_BACKEND_MOCK,
                                              [] -> std::shared_ptr<scanner::core::Transport> {
                                                return std::static_pointer_cast<scanner::core::Transport>(
                                                  std::make_shared<scanner::core::MockTransport>());
                                              });
    return scanner::core::make_c_success();
  });
  return static_cast<int>(result.status);
}
