#include "scanner/transport/libusb_transport.hpp"

#include "scanner/core/backend_registry.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/transport.hpp"
#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "scanner/transport/libusb_c_api.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <expected>
#include <libusb.h>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace scanner::transport {
namespace {

constexpr std::size_t kStringDescriptorBufferBytes = 256U;

void copy_c_string(const std::span<char> destination, const std::string_view source) noexcept {
  if (destination.empty()) {
    return;
  }
  const auto length = std::min(source.size(), destination.size() - 1U);
  if (length != 0U) {
    std::memcpy(destination.data(), source.data(), length);
  }
  std::ranges::fill(destination.subspan(length, 1), '\0');
}

using core::UsbDeviceInfo;

struct ContextDeleter {
  void operator()(libusb_context* context) const noexcept {
    if (context != nullptr) {
      libusb_exit(context);
    }
  }
};

struct HandleDeleter {
  void operator()(libusb_device_handle* handle) const noexcept {
    if (handle != nullptr) {
      libusb_close(handle);
    }
  }
};

struct DeviceListDeleter {
  void operator()(libusb_device** list) const noexcept {
    if (list != nullptr) {
      libusb_free_device_list(list, 1);
    }
  }
};

struct ConfigDescriptorDeleter {
  void operator()(libusb_config_descriptor* config) const noexcept {
    if (config != nullptr) {
      libusb_free_config_descriptor(config);
    }
  }
};

using ContextPtr = std::unique_ptr<libusb_context, ContextDeleter>;
using HandlePtr = std::unique_ptr<libusb_device_handle, HandleDeleter>;
using DeviceListPtr = std::unique_ptr<libusb_device*, DeviceListDeleter>;
using ConfigDescriptorPtr = std::unique_ptr<libusb_config_descriptor, ConfigDescriptorDeleter>;

class AcquiredInterface {
public:
  AcquiredInterface() = default;

  ~AcquiredInterface() { reset(); }

  AcquiredInterface(const AcquiredInterface&) = delete;
  auto operator=(const AcquiredInterface&) -> AcquiredInterface& = delete;
  AcquiredInterface(AcquiredInterface&&) = delete;
  auto operator=(AcquiredInterface&&) -> AcquiredInterface& = delete;

  void reset() noexcept {
    if (handle && claimed) {
      (void)libusb_release_interface(handle.get(), static_cast<int>(interface_number));
      claimed = false;
    }
    handle.reset();
  }

  HandlePtr handle;
  std::uint8_t interface_number{0};
  bool claimed{false};
};

static_assert(std::is_nothrow_move_assignable_v<UsbDeviceInfo>);
static_assert(std::is_nothrow_move_constructible_v<core::Result<UsbDeviceInfo>>);

[[nodiscard]] auto read_string(libusb_device_handle* handle, const std::uint8_t index) -> std::string {
  if (index == 0 || handle == nullptr) {
    return {};
  }
  std::array<unsigned char, kStringDescriptorBufferBytes> buffer{};
  const int length = libusb_get_string_descriptor_ascii(handle, index, buffer.data(), buffer.size());
  if (length <= 0) {
    return {};
  }
  std::string result(static_cast<std::size_t>(length), '\0');
  std::memcpy(result.data(), buffer.data(), result.size());
  return result;
}

struct EndpointSelection {
  std::uint8_t configuration_value{};
  std::uint8_t interface_number{};
  std::uint8_t bulk_in{};
  std::uint8_t bulk_out{};
  bool valid{false};
};

[[nodiscard]] auto find_bulk_endpoints(libusb_device* device) -> EndpointSelection {
  EndpointSelection selection;
  if (device == nullptr) {
    return selection;
  }
  libusb_config_descriptor* raw_config = nullptr;
  const int config_rc = libusb_get_config_descriptor(device, 0, &raw_config);
  ConfigDescriptorPtr const config(raw_config);
  if (config_rc != LIBUSB_SUCCESS || !config) {
    return selection;
  }

  for (const auto& [altsetting, num_altsetting] : std::span(config->interface, config->bNumInterfaces)) {
    if (num_altsetting == 0) {
      continue;
    }
    const auto settings = std::span(altsetting, num_altsetting);
    const auto& setting = settings.front();
    std::uint8_t bulk_in = 0;
    std::uint8_t bulk_out = 0;
    for (const auto& endpoint : std::span(setting.endpoint, setting.bNumEndpoints)) {
      if (const bool is_bulk =
            (endpoint.bmAttributes & LIBUSB_TRANSFER_TYPE_MASK) == LIBUSB_TRANSFER_TYPE_BULK;
          !is_bulk) {
        continue;
      }
      if ((endpoint.bEndpointAddress & LIBUSB_ENDPOINT_DIR_MASK) == LIBUSB_ENDPOINT_IN) {
        if (bulk_in == 0) {
          bulk_in = endpoint.bEndpointAddress;
        }
      } else if (bulk_out == 0) {
        bulk_out = endpoint.bEndpointAddress;
      }
    }
    if (bulk_in != 0 && bulk_out != 0) {
      selection.configuration_value = config->bConfigurationValue;
      selection.interface_number = setting.bInterfaceNumber;
      selection.bulk_in = bulk_in;
      selection.bulk_out = bulk_out;
      selection.valid = true;
      break;
    }
  }
  return selection;
}

[[nodiscard]] auto describe_device(libusb_device* device, libusb_device_handle* handle)
  -> core::Result<UsbDeviceInfo> {
  if (device == nullptr) {
    return std::unexpected(
      core::make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_USB_DEVICE_NULL));
  }
  libusb_device_descriptor descriptor{};
  if (const int rc = libusb_get_device_descriptor(device, &descriptor); rc != LIBUSB_SUCCESS) {
    return std::unexpected(core::make_libusb_error(
      SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_LIBUSB_DESCRIPTOR_FAILED, SCANNER_USB_OPERATION_DESCRIPTOR, rc));
  }
  const auto [configuration_value, interface_number, bulk_in, bulk_out, valid] = find_bulk_endpoints(device);
  if (!valid) {
    return std::unexpected(
      core::make_error(SCANNER_STATUS_NOT_SUPPORTED, SCANNER_DIAGNOSTIC_USB_NO_BULK_ENDPOINTS));
  }
  UsbDeviceInfo info;
  info.vendor_id = descriptor.idVendor;
  info.product_id = descriptor.idProduct;
  info.bus_number = libusb_get_bus_number(device);
  info.address = libusb_get_device_address(device);
  info.configuration_value = configuration_value;
  info.interface_number = interface_number;
  info.bulk_in_endpoint = bulk_in;
  info.bulk_out_endpoint = bulk_out;
  info.product = read_string(handle, descriptor.iProduct);
  info.serial = read_string(handle, descriptor.iSerialNumber);
  return info;
}

[[nodiscard]] auto bulk_transfer(libusb_device_handle* handle,
                                 const std::uint8_t endpoint,
                                 unsigned char* data,
                                 const int length,
                                 const std::chrono::milliseconds timeout,
                                 const std::atomic<bool>& cancel_requested,
                                 const scanner_usb_direction direction) -> core::Result<std::size_t> {
  if (length <= 0) {
    return std::size_t{0};
  }
  if (cancel_requested.load()) {
    return std::unexpected(core::make_transfer_error(
      SCANNER_STATUS_CANCELLED, SCANNER_DIAGNOSTIC_LIBUSB_BULK_CANCELLED, direction, timeout.count()));
  }
  const auto timeout_ms = static_cast<unsigned int>(
    std::min<std::int64_t>(timeout.count(), std::numeric_limits<unsigned int>::max()));
  int transferred = 0;
  const int rc = libusb_bulk_transfer(handle, endpoint, data, length, &transferred, timeout_ms);
  if (rc == LIBUSB_SUCCESS) {
    return static_cast<std::size_t>(transferred);
  }
  if (rc == LIBUSB_ERROR_TIMEOUT) {
    return std::unexpected(core::make_transfer_error(
      SCANNER_STATUS_TIMEOUT, SCANNER_DIAGNOSTIC_LIBUSB_BULK_TIMEOUT, direction, timeout.count(), rc));
  }
  if (rc == LIBUSB_ERROR_NO_DEVICE) {
    return std::unexpected(core::make_transfer_error(SCANNER_STATUS_DEVICE_MISMATCH,
                                                     SCANNER_DIAGNOSTIC_USB_DEVICE_DISCONNECTED,
                                                     direction,
                                                     timeout.count(),
                                                     rc));
  }
  if (rc == LIBUSB_ERROR_INTERRUPTED && cancel_requested.load()) {
    return std::unexpected(core::make_transfer_error(
      SCANNER_STATUS_CANCELLED, SCANNER_DIAGNOSTIC_LIBUSB_BULK_CANCELLED, direction, timeout.count()));
  }
  return std::unexpected(core::make_transfer_error(
    SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_LIBUSB_BULK_FAILED, direction, timeout.count(), rc));
}

} // namespace

struct LibUsbTransport::Impl {
  ContextPtr context;
  HandlePtr handle;
  UsbDeviceInfo info;
  bool opened{false};
  bool claimed{false};
  int init_result{LIBUSB_ERROR_OTHER};
  std::atomic<bool> cancel_requested{false};
  std::vector<std::byte> pending_read;
  std::size_t pending_read_offset{0};
  std::vector<unsigned char> host_read_buffer;
};

LibUsbTransport::LibUsbTransport() : impl_(std::make_unique<Impl>()) {
  libusb_context* raw = nullptr;
  impl_->init_result = libusb_init(&raw);
  if (impl_->init_result == LIBUSB_SUCCESS) {
    impl_->context.reset(raw);
  }
}

LibUsbTransport::~LibUsbTransport() {
  [[maybe_unused]] const auto close_result = close();
}

auto LibUsbTransport::enumerate(std::uint16_t vendor_id, std::uint16_t product_id)
  -> core::Result<std::vector<UsbDeviceInfo>> {
  libusb_context* raw = nullptr;
  if (const int init_rc = libusb_init(&raw); init_rc != LIBUSB_SUCCESS) {
    return std::unexpected(core::make_libusb_error(
      SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_LIBUSB_INIT_FAILED, SCANNER_USB_OPERATION_INIT, init_rc));
  }
  ContextPtr const context(raw);

  libusb_device** raw_list = nullptr;
  const auto count = libusb_get_device_list(context.get(), &raw_list);
  DeviceListPtr const device_list(raw_list);
  if (count < 0) {
    return std::unexpected(core::make_libusb_error(SCANNER_STATUS_IO,
                                                   SCANNER_DIAGNOSTIC_LIBUSB_DEVICE_LIST_FAILED,
                                                   SCANNER_USB_OPERATION_DEVICE_LIST,
                                                   static_cast<int>(count)));
  }

  const auto devices_span =
    count > 0 ? std::span(device_list.get(), static_cast<std::size_t>(count)) : std::span<libusb_device*>{};
  std::vector<UsbDeviceInfo> devices;
  for (libusb_device* const device : devices_span) {
    libusb_device_descriptor descriptor{};
    if (libusb_get_device_descriptor(device, &descriptor) != LIBUSB_SUCCESS) {
      continue;
    }
    if (descriptor.idVendor != vendor_id || descriptor.idProduct != product_id) {
      continue;
    }
    libusb_device_handle* raw_handle = nullptr;
    const int open_rc = libusb_open(device, &raw_handle);
    HandlePtr const temporary(open_rc == LIBUSB_SUCCESS ? raw_handle : nullptr);
    if (auto info = describe_device(device, open_rc == LIBUSB_SUCCESS ? temporary.get() : nullptr); info) {
      devices.push_back(std::move(*info));
    }
  }
  return devices;
}

auto LibUsbTransport::open(const core::TransportOpenOptions& options) -> core::Result<UsbDeviceInfo> {
  if (impl_->init_result != LIBUSB_SUCCESS || !impl_->context) {
    return std::unexpected(core::make_libusb_error(SCANNER_STATUS_IO,
                                                   SCANNER_DIAGNOSTIC_LIBUSB_CONTEXT_UNINITIALIZED,
                                                   SCANNER_USB_OPERATION_INIT,
                                                   impl_->init_result));
  }
  if (impl_->opened) {
    return std::unexpected(
      core::make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_USB_TRANSPORT_ALREADY_OPEN));
  }
  impl_->cancel_requested.store(false);
  impl_->pending_read.clear();
  impl_->pending_read_offset = 0;

  libusb_device** raw_list = nullptr;
  const auto count = libusb_get_device_list(impl_->context.get(), &raw_list);
  DeviceListPtr const device_list(raw_list);
  if (count < 0) {
    return std::unexpected(core::make_libusb_error(SCANNER_STATUS_IO,
                                                   SCANNER_DIAGNOSTIC_LIBUSB_DEVICE_LIST_FAILED,
                                                   SCANNER_USB_OPERATION_DEVICE_LIST,
                                                   static_cast<int>(count)));
  }

  const auto devices_span =
    count > 0 ? std::span(device_list.get(), static_cast<std::size_t>(count)) : std::span<libusb_device*>{};
  scanner_usb_operation last_operation = SCANNER_USB_OPERATION_NONE;
  std::int32_t last_error_code = 0;

  for (libusb_device* const device : devices_span) {
    libusb_device_descriptor descriptor{};
    if (libusb_get_device_descriptor(device, &descriptor) != LIBUSB_SUCCESS) {
      continue;
    }
    if (descriptor.idVendor != options.vendor_id || descriptor.idProduct != options.product_id) {
      continue;
    }

    libusb_device_handle* raw_handle = nullptr;
    if (const int open_rc = libusb_open(device, &raw_handle); open_rc != LIBUSB_SUCCESS) {
      last_operation = SCANNER_USB_OPERATION_OPEN;
      last_error_code = open_rc;
      continue;
    }
    HandlePtr handle(raw_handle);
    auto info_result = describe_device(device, handle.get());
    if (!info_result) {
      last_operation = SCANNER_USB_OPERATION_DESCRIPTOR;
      last_error_code = 0;
      continue;
    }
    UsbDeviceInfo candidate_info = std::move(*info_result);
    if (!options.serial.empty() && candidate_info.serial != options.serial) {
      continue;
    }

    if ((options.bus_number != 0 || options.address != 0) && options.allow_bus_address_match &&
        (candidate_info.bus_number != options.bus_number || candidate_info.address != options.address)) {
      continue;
    }

    // Prepare every fallible return value before changing device state or claiming the
    // interface. All state changes below are non-throwing, and AcquiredInterface releases a
    // claimed interface on any exception before ownership is fully committed to Impl.
    core::Result<UsbDeviceInfo> returned_info(std::in_place, candidate_info);

#ifdef __linux__
    if (libusb_kernel_driver_active(handle.get(), candidate_info.interface_number) == 1) {
      (void)libusb_detach_kernel_driver(handle.get(), candidate_info.interface_number);
    }
#endif
    int active_configuration = -1;
    if (const int get_config_rc = libusb_get_configuration(handle.get(), &active_configuration);
        get_config_rc == LIBUSB_SUCCESS &&
        std::cmp_not_equal(active_configuration, candidate_info.configuration_value)) {
      if (const int set_rc = libusb_set_configuration(handle.get(), candidate_info.configuration_value);
          set_rc != LIBUSB_SUCCESS) {
        last_operation = SCANNER_USB_OPERATION_OPEN;
        last_error_code = set_rc;
        continue;
      }
    }

    AcquiredInterface acquired;
    acquired.handle = std::move(handle);
    if (const int claim_rc =
          libusb_claim_interface(acquired.handle.get(), static_cast<int>(candidate_info.interface_number));
        claim_rc != LIBUSB_SUCCESS) {
      last_operation = SCANNER_USB_OPERATION_OPEN;
      last_error_code = claim_rc;
      continue;
    }
    acquired.interface_number = candidate_info.interface_number;
    acquired.claimed = true;

    impl_->info = std::move(candidate_info);
    impl_->handle = std::move(acquired.handle);
    impl_->claimed = std::exchange(acquired.claimed, false);
    impl_->opened = true;
    return returned_info;
  }

  return std::unexpected(core::make_usb_device_error(SCANNER_STATUS_DEVICE_MISMATCH,
                                                     SCANNER_DIAGNOSTIC_USB_NO_MATCHING_DEVICE,
                                                     options.vendor_id,
                                                     options.product_id,
                                                     0,
                                                     0,
                                                     last_operation,
                                                     last_error_code));
}

auto LibUsbTransport::close() noexcept -> core::Result<void> {
  if (!impl_) {
    return {};
  }
  if (impl_->handle && impl_->claimed) {
    (void)libusb_release_interface(impl_->handle.get(), static_cast<int>(impl_->info.interface_number));
  }
  impl_->claimed = false;
  impl_->handle.reset();
  impl_->opened = false;
  impl_->info = {};
  impl_->pending_read.clear();
  impl_->pending_read_offset = 0;
  impl_->cancel_requested.store(false);
  return {};
}

auto LibUsbTransport::reset() -> core::Result<void> {
  if (!impl_->opened || !impl_->handle) {
    return std::unexpected(core::make_error(SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_USB_TRANSPORT_NOT_OPEN));
  }
  if (const int rc = libusb_reset_device(impl_->handle.get()); rc != LIBUSB_SUCCESS) {
    return std::unexpected(core::make_libusb_error(
      SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_LIBUSB_RESET_FAILED, SCANNER_USB_OPERATION_RESET, rc));
  }
  impl_->claimed = true;
  impl_->pending_read.clear();
  impl_->pending_read_offset = 0;
  return {};
}

auto LibUsbTransport::write_bulk(const std::span<const std::byte> data,
                                 const std::chrono::milliseconds timeout) -> core::Result<std::size_t> {
  if (!impl_->opened || !impl_->handle) {
    return std::unexpected(core::make_error(SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_USB_TRANSPORT_NOT_OPEN));
  }
  if (data.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    return std::unexpected(core::make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                                 SCANNER_DIAGNOSTIC_USB_WRITE_TOO_LARGE,
                                                 std::numeric_limits<int>::max(),
                                                 data.size()));
  }
  if (timeout.count() < 0) {
    return std::unexpected(core::make_transfer_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                                     SCANNER_DIAGNOSTIC_USB_NEGATIVE_TIMEOUT,
                                                     SCANNER_USB_DIRECTION_WRITE,
                                                     timeout.count(),
                                                     0,
                                                     false));
  }
  // libusb_bulk_transfer takes a mutable byte pointer for both directions.
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast,cppcoreguidelines-pro-type-reinterpret-cast)
  auto* const bytes = const_cast<unsigned char*>(reinterpret_cast<const unsigned char*>(data.data()));
  return bulk_transfer(impl_->handle.get(),
                       impl_->info.bulk_out_endpoint,
                       bytes,
                       static_cast<int>(data.size()),
                       timeout,
                       impl_->cancel_requested,
                       SCANNER_USB_DIRECTION_WRITE);
}

auto LibUsbTransport::read_bulk(std::span<std::byte> buffer, const std::chrono::milliseconds timeout)
  -> core::Result<std::size_t> {
  if (!impl_->opened || !impl_->handle) {
    return std::unexpected(core::make_error(SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_USB_TRANSPORT_NOT_OPEN));
  }
  if (buffer.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    return std::unexpected(core::make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                                 SCANNER_DIAGNOSTIC_USB_READ_TOO_LARGE,
                                                 std::numeric_limits<int>::max(),
                                                 buffer.size()));
  }
  if (timeout.count() < 0) {
    return std::unexpected(core::make_transfer_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                                     SCANNER_DIAGNOSTIC_USB_NEGATIVE_TIMEOUT,
                                                     SCANNER_USB_DIRECTION_READ,
                                                     timeout.count(),
                                                     0,
                                                     false));
  }
  if (buffer.empty()) {
    return std::size_t{0};
  }
  if (impl_->cancel_requested.load()) {
    return std::unexpected(core::make_transfer_error(SCANNER_STATUS_CANCELLED,
                                                     SCANNER_DIAGNOSTIC_USB_READ_CANCELLED,
                                                     SCANNER_USB_DIRECTION_READ,
                                                     timeout.count()));
  }

  // macOS IOUSBHost reports kIOReturnOverrun when a stream of full 512-byte
  // packets fills a non-packet-aligned buffer (for example the protocol's
  // 65535-byte logical read). Always submit a 64 KiB-aligned host transfer and
  // retain excess bytes for subsequent logical reads.
  constexpr std::size_t kHostTransferQuantum = 65536;
  const std::size_t aligned_size =
    (buffer.size() + kHostTransferQuantum - 1) / kHostTransferQuantum * kHostTransferQuantum;
  if (aligned_size > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    return std::unexpected(core::make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                                 SCANNER_DIAGNOSTIC_USB_HOST_BUFFER_TOO_LARGE,
                                                 std::numeric_limits<int>::max(),
                                                 aligned_size));
  }

  if (const std::size_t pending_available = impl_->pending_read.size() - impl_->pending_read_offset;
      pending_available > 0) {
    const std::size_t count = std::min(buffer.size(), pending_available);
    std::copy_n(impl_->pending_read.begin() + static_cast<std::ptrdiff_t>(impl_->pending_read_offset),
                static_cast<std::ptrdiff_t>(count),
                buffer.begin());
    impl_->pending_read_offset += count;
    if (impl_->pending_read_offset == impl_->pending_read.size()) {
      impl_->pending_read.clear();
      impl_->pending_read_offset = 0;
    }
    return count;
  }

  impl_->host_read_buffer.resize(aligned_size);
  auto result = bulk_transfer(impl_->handle.get(),
                              impl_->info.bulk_in_endpoint,
                              impl_->host_read_buffer.data(),
                              static_cast<int>(aligned_size),
                              timeout,
                              impl_->cancel_requested,
                              SCANNER_USB_DIRECTION_READ);
  if (!result) {
    return std::unexpected(result.error());
  }
  const std::size_t transferred = *result;
  const std::size_t count = std::min(buffer.size(), transferred);
  if (count > 0) {
    std::memcpy(buffer.data(), impl_->host_read_buffer.data(), count);
  }
  if (transferred > count) {
    const std::size_t extra = transferred - count;
    impl_->pending_read.resize(extra);
    const auto remaining = std::span(impl_->host_read_buffer).subspan(count).first(extra);
    std::memcpy(impl_->pending_read.data(), remaining.data(), extra);
    impl_->pending_read_offset = 0;
  } else {
    impl_->pending_read.clear();
    impl_->pending_read_offset = 0;
  }
  return count;
}

auto LibUsbTransport::cancel() -> core::Result<void> {
  impl_->cancel_requested.store(true);
  return {};
}

void LibUsbTransport::clear_cancel() noexcept {
  impl_->cancel_requested.store(false);
  impl_->pending_read.clear();
  impl_->pending_read_offset = 0;
}

} // namespace scanner::transport

namespace {

template <typename Fn> [[nodiscard]] auto guarded_libusb_c_api(Fn&& fn) noexcept -> scanner_result {
  try {
    return std::forward<Fn>(fn)();
  } catch (const std::bad_alloc&) {
    return scanner::core::make_c_error(SCANNER_STATUS_OUT_OF_MEMORY, SCANNER_DIAGNOSTIC_OUT_OF_MEMORY);
  } catch (...) {
    return scanner::core::make_c_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_UNEXPECTED_EXCEPTION);
  }
}

} // namespace

extern "C" auto scanner_libusb_install_transport_backend(void) -> int {
  const auto result = guarded_libusb_c_api([] -> scanner_result {
    scanner::core::register_transport_factory(SCANNER_TRANSPORT_BACKEND_LIBUSB,
                                              [] -> std::shared_ptr<scanner::core::Transport> {
                                                return std::static_pointer_cast<scanner::core::Transport>(
                                                  std::make_shared<scanner::transport::LibUsbTransport>());
                                              });
    return scanner::core::make_c_success();
  });
  return static_cast<int>(result.status);
}

extern "C" auto scanner_libusb_enumerate_devices(const std::uint16_t vendor_id,
                                                 const std::uint16_t product_id,
                                                 scanner_libusb_device_info* const out_devices,
                                                 const std::size_t capacity,
                                                 std::size_t* const out_count) -> scanner_result {
  using scanner::core::make_c_error;
  using scanner::core::make_c_result;
  using scanner::core::make_c_success;
  using scanner::core::make_error;
  using scanner::core::make_size_error;
  if (out_count == nullptr) {
    return make_c_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_INVALID_REQUIRED_SIZE_POINTER);
  }
  *out_count = 0;
  if (out_devices == nullptr && capacity != 0) {
    return make_c_result(make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_NULL_POINTER));
  }

  return guarded_libusb_c_api([&] -> scanner_result {
    const auto enumerated = scanner::transport::LibUsbTransport::enumerate(vendor_id, product_id);
    if (!enumerated) {
      return make_c_result(enumerated.error());
    }

    const auto required = enumerated->size();
    if (out_devices == nullptr) {
      *out_count = required;
      return make_c_success();
    }
    if (capacity < required) {
      *out_count = required;
      return make_c_result(make_size_error(
        SCANNER_STATUS_BUFFER_TOO_SMALL, SCANNER_DIAGNOSTIC_OUTPUT_BUFFER_TOO_SMALL, required, capacity));
    }

    auto destination_output = std::span(out_devices, required).begin();
    for (const auto& enumerated_device : *enumerated) {
      const auto& [source_vendor_id,
                   source_product_id,
                   bus_number,
                   address,
                   configuration_value,
                   interface_number,
                   bulk_in_endpoint,
                   bulk_out_endpoint,
                   product,
                   serial] = enumerated_device;
      auto& destination = *destination_output++;
      std::memset(&destination, 0, sizeof(destination));
      destination.vendor_id = source_vendor_id;
      destination.product_id = source_product_id;
      destination.bus_number = bus_number;
      destination.address = address;
      destination.configuration_value = configuration_value;
      destination.interface_number = interface_number;
      destination.bulk_in_endpoint = bulk_in_endpoint;
      destination.bulk_out_endpoint = bulk_out_endpoint;
      scanner::transport::copy_c_string(destination.product, product);
      scanner::transport::copy_c_string(destination.serial, serial);
    }
    *out_count = required;
    return make_c_success();
  });
}
