#include "scanner/transport/usbscan_transport.hpp"

#include "scanner/core/backend_registry.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/transport.hpp"
#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "scanner/transport/usbscan_c_api.h"

// Keep SDK headers in dependency order: usbscan.h depends on declarations from windows.h.
// clang-format off
#include <windows.h> // IWYU pragma: keep
#include <setupapi.h>
#include <usbscan.h>
#include <winioctl.h>
// clang-format on

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace scanner::transport {
namespace {

// NOLINTBEGIN(misc-include-cleaner) -- Win32 USBSCAN symbols come from the ordered SDK headers.

constexpr GUID kStillImageInterfaceGuid{
  .Data1 = 0x6bdd1fc6UL,
  .Data2 = 0x810f,
  .Data3 = 0x11d0,
  .Data4 = {0xbe, 0xc7, 0x08, 0x00, 0x2b, 0xe2, 0x09, 0x2f},
};

// The DEVPROPKEY values published in devpkey.h; kept local so the static target does not
// require linking the property-key GUID library.
constexpr DEVPROPKEY kDeviceBusNumberProperty{
  .fmtid =
    {
      .Data1 = 0xa45c254eUL,
      .Data2 = 0xdf1c,
      .Data3 = 0x4efd,
      .Data4 = {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0},
    },
  .pid = 23UL,
};
constexpr DEVPROPKEY kDeviceAddressProperty{
  .fmtid =
    {
      .Data1 = 0xa45c254eUL,
      .Data2 = 0xdf1c,
      .Data3 = 0x4efd,
      .Data4 = {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0},
    },
  .pid = 30UL,
};

constexpr ULONG kDefaultUsbScanTimeoutSeconds = 120UL;
constexpr ULONG kMaximumUsbScanTimeoutSeconds = 214UL;

class WinHandle {
public:
  WinHandle() = default;

  explicit WinHandle(std::add_const_t<HANDLE> handle) noexcept
    : value_(handle == INVALID_HANDLE_VALUE ? nullptr : handle) {}

  ~WinHandle() { reset(); }

  WinHandle(const WinHandle&) = delete;
  auto operator=(const WinHandle&) -> WinHandle& = delete;

  WinHandle(WinHandle&& other) noexcept : value_(std::exchange(other.value_, nullptr)) {}

  auto operator=(WinHandle&& other) noexcept -> WinHandle& {
    if (this != &other) {
      reset(std::exchange(other.value_, nullptr));
    }
    return *this;
  }

  [[nodiscard]] explicit operator bool() const noexcept { return value_ != nullptr; }

  [[nodiscard]] auto get() const noexcept -> HANDLE { return value_; }

  void reset(std::add_const_t<HANDLE> value = nullptr) noexcept {
    if (value_ != nullptr) {
      (void)CloseHandle(value_);
    }
    value_ = value == INVALID_HANDLE_VALUE ? nullptr : value;
  }

private:
  HANDLE value_{nullptr};
};

class SetupInfoSet {
public:
  explicit SetupInfoSet(const HDEVINFO value) noexcept : value_(value) {}

  ~SetupInfoSet() {
    if (value_ != INVALID_HANDLE_VALUE) {
      (void)SetupDiDestroyDeviceInfoList(value_);
    }
  }

  SetupInfoSet(const SetupInfoSet&) = delete;
  auto operator=(const SetupInfoSet&) -> SetupInfoSet& = delete;
  SetupInfoSet(SetupInfoSet&&) = delete;
  auto operator=(SetupInfoSet&&) -> SetupInfoSet& = delete;

  [[nodiscard]] auto get() const noexcept -> HDEVINFO { return value_; }

private:
  HDEVINFO value_{INVALID_HANDLE_VALUE};
};

struct IoResult {
  bool ok{false};
  DWORD transferred{0};
  DWORD error{0};
};

struct UsbIdentity {
  std::uint16_t vendor_id{0};
  std::uint16_t product_id{0};
};

struct InterfacePath {
  std::wstring path;
  std::uint8_t bus_number{0};
  std::uint8_t address{0};
  std::string product;
  std::optional<UsbIdentity> identity;
};

struct BulkEndpoints {
  std::uint8_t bulk_in{0};
  std::uint8_t bulk_out{0};
  bool valid{false};
};

struct IoHandles {
  HANDLE handle{nullptr};
  HANDLE event{nullptr};
};

struct OverlappedIoState {
  std::mutex mutex;
  std::atomic<bool> cancel_requested{false};
  OVERLAPPED* active_overlapped{nullptr};
};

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

[[nodiscard]] auto wide_to_utf8(const wchar_t* const text, const std::size_t length) -> std::string {
  if (text == nullptr || length == 0) {
    return {};
  }
  const auto source_length = static_cast<int>(
    std::min<std::size_t>(length, static_cast<std::size_t>(std::numeric_limits<int>::max())));
  const int required = WideCharToMultiByte(CP_UTF8, 0, text, source_length, nullptr, 0, nullptr, nullptr);
  if (required <= 0) {
    return {};
  }
  std::string result(static_cast<std::size_t>(required), '\0');
  const int written =
    WideCharToMultiByte(CP_UTF8, 0, text, source_length, result.data(), required, nullptr, nullptr);
  if (written <= 0) {
    return {};
  }
  result.resize(static_cast<std::size_t>(written));
  return result;
}

template <typename Operation>
[[nodiscard]] auto run_overlapped(const IoHandles handles,
                                  OverlappedIoState* const state,
                                  Operation operation) noexcept -> IoResult {
  IoResult result;
  if (handles.handle == nullptr || handles.handle == INVALID_HANDLE_VALUE || handles.event == nullptr) {
    result.error = ERROR_INVALID_HANDLE;
    return result;
  }
  if (ResetEvent(handles.event) == FALSE) {
    result.error = GetLastError();
    return result;
  }
  if (state != nullptr) {
    const std::scoped_lock lock(state->mutex);
    if (state->cancel_requested.load(std::memory_order_acquire)) {
      result.error = ERROR_OPERATION_ABORTED;
      return result;
    }
  }

  OVERLAPPED overlapped{};
  overlapped.hEvent = handles.event;
  DWORD transferred = 0;
  if (operation(&overlapped, transferred)) {
    result.ok = true;
    result.transferred = transferred;
    return result;
  }

  if (const DWORD immediate_error = GetLastError(); immediate_error != ERROR_IO_PENDING) {
    result.error = immediate_error;
    return result;
  }

  if (state != nullptr) {
    {
      const std::scoped_lock lock(state->mutex);
      state->active_overlapped = &overlapped;
    }
    if (state->cancel_requested.load(std::memory_order_acquire)) {
      (void)CancelIoEx(handles.handle, &overlapped);
    }
  }

  const BOOL completed = GetOverlappedResult(handles.handle, &overlapped, &transferred, TRUE);
  const DWORD completion_error = completed == FALSE ? GetLastError() : 0U;
  if (state != nullptr) {
    const std::scoped_lock lock(state->mutex);
    if (state->active_overlapped == &overlapped) {
      state->active_overlapped = nullptr;
    }
  }
  if (completed != FALSE) {
    result.ok = true;
    result.transferred = transferred;
    return result;
  }
  result.error = completion_error;
  return result;
}

[[nodiscard]] auto overlapped_device_control(const IoHandles handles,
                                             OverlappedIoState* const state,
                                             const DWORD control_code,
                                             void* const input,
                                             const DWORD input_size,
                                             void* const output,
                                             const DWORD output_size) noexcept -> IoResult {
  return run_overlapped(handles, state, [&](OVERLAPPED* const overlapped, DWORD& transferred) -> bool {
    return DeviceIoControl(handles.handle,
                           control_code,
                           input,
                           input_size,
                           output,
                           output_size,
                           &transferred,
                           overlapped) != FALSE;
  });
}

[[nodiscard]] auto overlapped_read(const IoHandles handles,
                                   OverlappedIoState* const state,
                                   void* const data,
                                   const DWORD length) noexcept -> IoResult {
  return run_overlapped(handles, state, [&](OVERLAPPED* const overlapped, DWORD& transferred) -> bool {
    return ReadFile(handles.handle, data, length, &transferred, overlapped) != FALSE;
  });
}

[[nodiscard]] auto overlapped_write(const IoHandles handles,
                                    OverlappedIoState* const state,
                                    const void* const data,
                                    const DWORD length) noexcept -> IoResult {
  return run_overlapped(handles, state, [&](OVERLAPPED* const overlapped, DWORD& transferred) -> bool {
    return WriteFile(handles.handle, data, length, &transferred, overlapped) != FALSE;
  });
}

[[nodiscard]] auto query_descriptor(const IoHandles handles, DEVICE_DESCRIPTOR& descriptor) noexcept
  -> IoResult {
  descriptor = {};
  return overlapped_device_control(handles,
                                   nullptr,
                                   IOCTL_GET_DEVICE_DESCRIPTOR,
                                   &descriptor,
                                   sizeof(descriptor),
                                   &descriptor,
                                   sizeof(descriptor));
}

[[nodiscard]] auto query_pipe_configuration(const IoHandles handles,
                                            USBSCAN_PIPE_CONFIGURATION& configuration) noexcept -> IoResult {
  configuration = {};
  return overlapped_device_control(
    handles, nullptr, IOCTL_GET_PIPE_CONFIGURATION, nullptr, 0, &configuration, sizeof(configuration));
}

[[nodiscard]] auto select_bulk_endpoints(const USBSCAN_PIPE_CONFIGURATION& configuration) noexcept
  -> BulkEndpoints {
  BulkEndpoints selection;
  for (const ULONG count = std::min<ULONG>(configuration.NumberOfPipes, MAX_NUM_PIPES);
       // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-array-to-pointer-decay) -- fixed SDK pipe array.
       const auto& pipe : std::span(configuration.PipeInfo, static_cast<std::size_t>(count))) {
    if (pipe.PipeType != USBSCAN_PIPE_BULK) {
      continue;
    }
    if ((pipe.EndpointAddress & BULKIN_FLAG) != 0) {
      // CreateFileW on the base interface path binds the highest-numbered bulk IN endpoint.
      selection.bulk_in = pipe.EndpointAddress;
    } else {
      selection.bulk_out = pipe.EndpointAddress;
    }
  }
  selection.valid = selection.bulk_in != 0 && selection.bulk_out != 0;
  return selection;
}

[[nodiscard]] auto query_uint32_device_property(const HDEVINFO set,
                                                SP_DEVINFO_DATA& device_info,
                                                const DEVPROPKEY& property_key) noexcept
  -> std::optional<std::uint32_t> {
  DEVPROPTYPE property_type = 0;
  std::uint32_t value = 0;
  DWORD required = 0;
  if (SetupDiGetDevicePropertyW(set,
                                &device_info,
                                &property_key,
                                &property_type,
                                // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
                                reinterpret_cast<PBYTE>(&value),
                                sizeof(value),
                                &required,
                                0) == FALSE ||
      property_type != DEVPROP_TYPE_UINT32) {
    return std::nullopt;
  }
  return value;
}

[[nodiscard]] auto
query_registry_string(const HDEVINFO set, SP_DEVINFO_DATA& device_info, const DWORD property) -> std::string {
  DWORD property_type = 0;
  DWORD required = 0;
  (void)SetupDiGetDeviceRegistryPropertyW(set, &device_info, property, &property_type, nullptr, 0, &required);
  if (required == 0) {
    return {};
  }
  std::vector buffer((static_cast<std::size_t>(required) / sizeof(wchar_t)) + 1U, L'\0');
  if (SetupDiGetDeviceRegistryPropertyW(set,
                                        &device_info,
                                        property,
                                        &property_type,
                                        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
                                        reinterpret_cast<PBYTE>(buffer.data()),
                                        required,
                                        &required) == FALSE) {
    return {};
  }
  const auto terminator = std::ranges::find(buffer, L'\0');
  const auto length = static_cast<std::size_t>(terminator - buffer.begin());
  return wide_to_utf8(buffer.data(), length);
}

[[nodiscard]] constexpr auto ascii_upper(const wchar_t value) noexcept -> wchar_t {
  if (value >= L'a' && value <= L'z') {
    return static_cast<wchar_t>(value - L'a' + L'A');
  }
  return value;
}

constexpr std::uint16_t kInvalidHexDigit = std::numeric_limits<std::uint16_t>::max();
constexpr std::uint16_t kHexLetterValueOffset = 10U;

[[nodiscard]] constexpr auto hex_digit(const wchar_t value) noexcept -> std::uint16_t {
  if (value >= L'0' && value <= L'9') {
    return static_cast<std::uint16_t>(value - L'0');
  }
  if (value >= L'a' && value <= L'f') {
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(value - L'a') + kHexLetterValueOffset);
  }
  if (value >= L'A' && value <= L'F') {
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(value - L'A') + kHexLetterValueOffset);
  }
  return kInvalidHexDigit;
}

[[nodiscard]] auto parse_usb_identity_token(const std::wstring_view token) noexcept
  -> std::optional<UsbIdentity> {
  const auto parse_marker_value =
    [&](const std::wstring_view marker) noexcept -> std::optional<std::uint16_t> {
    for (std::size_t index = 0; index + marker.size() + 4U <= token.size(); ++index) {
      bool matches = true;
      for (std::size_t offset = 0; offset < marker.size(); ++offset) {
        if (ascii_upper(token.at(index + offset)) != marker.at(offset)) {
          matches = false;
          break;
        }
      }
      if (!matches) {
        continue;
      }
      const std::size_t value_index = index + marker.size();
      std::uint16_t value = 0;
      for (std::size_t offset = 0; offset < 4U; ++offset) {
        const std::uint16_t digit = hex_digit(token.at(value_index + offset));
        if (digit == kInvalidHexDigit) {
          matches = false;
          break;
        }
        value = static_cast<std::uint16_t>((static_cast<std::uint32_t>(value) << 4U) |
                                           static_cast<std::uint32_t>(digit));
      }
      if (!matches) {
        continue;
      }
      if (value_index + 4U < token.size() && hex_digit(token.at(value_index + 4U)) != kInvalidHexDigit) {
        continue;
      }
      return value;
    }
    return std::nullopt;
  };

  const auto vendor_id = parse_marker_value(L"VID_");
  const auto product_id = parse_marker_value(L"PID_");
  if (!vendor_id || !product_id) {
    return std::nullopt;
  }
  return UsbIdentity{.vendor_id = *vendor_id, .product_id = *product_id};
}

[[nodiscard]] auto query_registry_multi_string(const HDEVINFO set,
                                               SP_DEVINFO_DATA& device_info,
                                               const DWORD property) -> std::vector<std::wstring> {
  DWORD property_type = 0;
  DWORD required = 0;
  (void)SetupDiGetDeviceRegistryPropertyW(set, &device_info, property, &property_type, nullptr, 0, &required);
  if (required == 0) {
    return {};
  }
  std::vector<wchar_t> buffer((static_cast<std::size_t>(required) / sizeof(wchar_t)) + 1U, L'\0');
  if (SetupDiGetDeviceRegistryPropertyW(set,
                                        &device_info,
                                        property,
                                        &property_type,
                                        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
                                        reinterpret_cast<PBYTE>(buffer.data()),
                                        required,
                                        &required) == FALSE) {
    return {};
  }

  std::vector<std::wstring> values;
  for (std::size_t offset = 0; offset < buffer.size();) {
    const auto remaining = std::span{buffer}.subspan(offset);
    const auto terminator = std::ranges::find(remaining, L'\0');
    const auto length = static_cast<std::size_t>(terminator - remaining.begin());
    if (length == 0U) {
      break;
    }
    values.emplace_back(remaining.data(), length);
    offset += length + 1U;
  }
  return values;
}

[[nodiscard]] auto query_device_instance_id(const HDEVINFO set, SP_DEVINFO_DATA& device_info)
  -> std::wstring {
  DWORD required = 0;
  if (SetupDiGetDeviceInstanceIdW(set, &device_info, nullptr, 0, &required) == FALSE && required == 0) {
    return {};
  }
  std::vector<wchar_t> buffer(static_cast<std::size_t>(required) + 1U, L'\0');
  if (SetupDiGetDeviceInstanceIdW(set, &device_info, buffer.data(), required, &required) == FALSE) {
    return {};
  }
  return {buffer.data()};
}

[[nodiscard]] auto query_usb_identity(const HDEVINFO set, SP_DEVINFO_DATA& device_info)
  -> std::optional<UsbIdentity> {
  for (const auto& hardware_id : query_registry_multi_string(set, device_info, SPDRP_HARDWAREID)) {
    if (const auto identity = parse_usb_identity_token(hardware_id); identity) {
      return identity;
    }
  }
  for (const auto& compatible_id : query_registry_multi_string(set, device_info, SPDRP_COMPATIBLEIDS)) {
    if (const auto identity = parse_usb_identity_token(compatible_id); identity) {
      return identity;
    }
  }
  const std::wstring instance_id = query_device_instance_id(set, device_info);
  if (!instance_id.empty()) {
    return parse_usb_identity_token(instance_id);
  }
  return std::nullopt;
}

[[nodiscard]] auto device_interface_paths() -> core::Result<std::vector<InterfacePath>> {
  const HDEVINFO raw_set =
    SetupDiGetClassDevsW(&kStillImageInterfaceGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
  if (raw_set == INVALID_HANDLE_VALUE) {
    return std::unexpected(core::make_platform_error(SCANNER_STATUS_IO,
                                                     SCANNER_DIAGNOSTIC_USBSCAN_ENUMERATION_FAILED,
                                                     static_cast<std::int64_t>(GetLastError())));
  }
  const SetupInfoSet set(raw_set);
  std::vector<InterfacePath> paths;

  for (DWORD index = 0;; ++index) {
    SP_DEVICE_INTERFACE_DATA interface_data{};
    interface_data.cbSize = sizeof(interface_data);
    if (SetupDiEnumDeviceInterfaces(set.get(), nullptr, &kStillImageInterfaceGuid, index, &interface_data) ==
        FALSE) {
      const DWORD error = GetLastError();
      if (error == ERROR_NO_MORE_ITEMS) {
        break;
      }
      return std::unexpected(core::make_platform_error(
        SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_USBSCAN_ENUMERATION_FAILED, static_cast<std::int64_t>(error)));
    }

    DWORD required = 0;
    (void)SetupDiGetDeviceInterfaceDetailW(set.get(), &interface_data, nullptr, 0, &required, nullptr);
    if (required == 0) {
      continue;
    }
    std::vector<std::byte> buffer(static_cast<std::size_t>(required));
    // The SDK returns a variable-sized detail structure whose layout requires byte-buffer storage.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    auto* const detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buffer.data());
    detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
    SP_DEVINFO_DATA device_info{};
    device_info.cbSize = sizeof(device_info);
    if (SetupDiGetDeviceInterfaceDetailW(
          set.get(), &interface_data, detail, required, &required, &device_info) == FALSE) {
      continue;
    }

    const auto identity = query_usb_identity(set.get(), device_info);
    if (!identity) {
      continue;
    }

    InterfacePath candidate;
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-array-to-pointer-decay) -- flexible path array.
    candidate.path = detail->DevicePath;
    candidate.identity = identity;
    if (const auto bus = query_uint32_device_property(set.get(), device_info, kDeviceBusNumberProperty);
        bus && *bus <= std::numeric_limits<std::uint8_t>::max()) {
      candidate.bus_number = static_cast<std::uint8_t>(*bus);
    }
    if (const auto address = query_uint32_device_property(set.get(), device_info, kDeviceAddressProperty);
        address && *address <= std::numeric_limits<std::uint8_t>::max()) {
      candidate.address = static_cast<std::uint8_t>(*address);
    }
    candidate.product = query_registry_string(set.get(), device_info, SPDRP_FRIENDLYNAME);
    if (candidate.product.empty()) {
      candidate.product = query_registry_string(set.get(), device_info, SPDRP_DEVICEDESC);
    }
    paths.push_back(std::move(candidate));
  }

  return paths;
}

[[nodiscard]] auto open_interface(const std::wstring& path) noexcept -> WinHandle {
  return WinHandle(CreateFileW(path.c_str(),
                               GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr,
                               OPEN_EXISTING,
                               FILE_FLAG_OVERLAPPED,
                               nullptr));
}

[[nodiscard]] auto create_transfer_event() noexcept -> WinHandle {
  return WinHandle(CreateEventW(nullptr, TRUE, FALSE, nullptr));
}

[[nodiscard]] auto timeout_seconds(const std::chrono::milliseconds timeout) noexcept -> ULONG {
  if (timeout.count() <= 0) {
    return 0UL;
  }
  const auto milliseconds = static_cast<std::uint64_t>(timeout.count());
  const std::uint64_t rounded = (milliseconds / 1000U) + ((milliseconds % 1000U) != 0U ? 1U : 0U);
  return static_cast<ULONG>(
    std::min<std::uint64_t>(rounded, static_cast<std::uint64_t>(kMaximumUsbScanTimeoutSeconds)));
}

[[nodiscard]] auto is_disconnect_error(const DWORD error) noexcept -> bool {
  return error == ERROR_DEVICE_NOT_CONNECTED || error == ERROR_DEV_NOT_EXIST ||
         error == ERROR_NO_SUCH_DEVICE || error == ERROR_DEVICE_REMOVED || error == ERROR_FILE_NOT_FOUND;
}

[[nodiscard]] auto make_bulk_error(const DWORD win32_error,
                                   const bool reading,
                                   const scanner_usb_direction direction,
                                   const std::int64_t timeout_ms,
                                   const bool cancel_requested) -> core::Error {
  const auto error_code = static_cast<std::int32_t>(win32_error);
  if (cancel_requested) {
    return core::make_transfer_error(
      SCANNER_STATUS_CANCELLED, SCANNER_DIAGNOSTIC_USBSCAN_BULK_CANCELLED, direction, timeout_ms, error_code);
  }
  if (win32_error == ERROR_SEM_TIMEOUT || win32_error == WAIT_TIMEOUT) {
    return core::make_transfer_error(
      SCANNER_STATUS_TIMEOUT, SCANNER_DIAGNOSTIC_USBSCAN_BULK_TIMEOUT, direction, timeout_ms, error_code);
  }
  if (is_disconnect_error(win32_error)) {
    return core::make_transfer_error(SCANNER_STATUS_DEVICE_MISMATCH,
                                     SCANNER_DIAGNOSTIC_USB_DEVICE_DISCONNECTED,
                                     direction,
                                     timeout_ms,
                                     error_code);
  }
  return core::make_transfer_error(SCANNER_STATUS_IO,
                                   reading ? SCANNER_DIAGNOSTIC_USBSCAN_BULK_READ_FAILED
                                           : SCANNER_DIAGNOSTIC_USBSCAN_BULK_WRITE_FAILED,
                                   direction,
                                   timeout_ms,
                                   error_code);
}

} // namespace

struct UsbScanTransport::Impl {
  WinHandle handle;
  WinHandle event;
  core::UsbDeviceInfo info;
  bool opened{false};
  OverlappedIoState io_state;
  std::atomic<HANDLE> raw_handle{nullptr};
  ULONG read_timeout_seconds{kDefaultUsbScanTimeoutSeconds};
  ULONG write_timeout_seconds{kDefaultUsbScanTimeoutSeconds};
};

UsbScanTransport::UsbScanTransport() : impl_(std::make_unique<Impl>()) {
  impl_->event = create_transfer_event();
}

UsbScanTransport::~UsbScanTransport() {
  [[maybe_unused]] const auto closed = close();
}

auto UsbScanTransport::enumerate(const std::uint16_t vendor_id, const std::uint16_t product_id)
  -> core::Result<std::vector<core::UsbDeviceInfo>> {
  auto paths = device_interface_paths();
  if (!paths) {
    return std::unexpected(std::move(paths.error()));
  }

  const auto matches_requested_device = [&](const InterfacePath& candidate) noexcept -> bool {
    return candidate.identity && candidate.identity->vendor_id == vendor_id &&
           candidate.identity->product_id == product_id;
  };
  if (std::ranges::none_of(*paths, matches_requested_device)) {
    return std::vector<core::UsbDeviceInfo>{};
  }

  const WinHandle event = create_transfer_event();
  if (!event) {
    return std::unexpected(core::make_platform_error(SCANNER_STATUS_IO,
                                                     SCANNER_DIAGNOSTIC_USBSCAN_ENUMERATION_FAILED,
                                                     static_cast<std::int64_t>(GetLastError())));
  }

  std::vector<core::UsbDeviceInfo> devices;
  std::optional<core::Error> first_error;
  const auto remember_error = [&](core::Error error) -> void {
    if (!first_error) {
      first_error = std::move(error);
    }
  };

  for (const auto& candidate : *paths) {
    if (!matches_requested_device(candidate)) {
      continue;
    }
    const WinHandle handle = open_interface(candidate.path);
    if (!handle) {
      remember_error(core::make_platform_error(SCANNER_STATUS_IO,
                                               SCANNER_DIAGNOSTIC_USBSCAN_OPEN_FAILED,
                                               static_cast<std::int64_t>(GetLastError())));
      continue;
    }
    const IoHandles handles{.handle = handle.get(), .event = event.get()};
    DEVICE_DESCRIPTOR descriptor{};
    const IoResult descriptor_result = query_descriptor(handles, descriptor);
    if (!descriptor_result.ok) {
      remember_error(core::make_platform_error(SCANNER_STATUS_IO,
                                               SCANNER_DIAGNOSTIC_USBSCAN_DESCRIPTOR_FAILED,
                                               static_cast<std::int64_t>(descriptor_result.error)));
      continue;
    }
    if (descriptor.usVendorId != vendor_id || descriptor.usProductId != product_id) {
      continue;
    }
    USBSCAN_PIPE_CONFIGURATION pipe_configuration{};
    const IoResult pipe_result = query_pipe_configuration(handles, pipe_configuration);
    if (!pipe_result.ok) {
      remember_error(core::make_platform_error(SCANNER_STATUS_IO,
                                               SCANNER_DIAGNOSTIC_USBSCAN_PIPE_CONFIGURATION_FAILED,
                                               static_cast<std::int64_t>(pipe_result.error)));
      continue;
    }
    const auto [bulk_in, bulk_out, valid] = select_bulk_endpoints(pipe_configuration);
    if (!valid) {
      remember_error(
        core::make_error(SCANNER_STATUS_NOT_SUPPORTED, SCANNER_DIAGNOSTIC_USB_NO_BULK_ENDPOINTS));
      continue;
    }

    core::UsbDeviceInfo info;
    info.vendor_id = descriptor.usVendorId;
    info.product_id = descriptor.usProductId;
    info.bus_number = candidate.bus_number;
    info.address = candidate.address;
    info.configuration_value = 0;
    info.interface_number = 0;
    info.bulk_in_endpoint = bulk_in;
    info.bulk_out_endpoint = bulk_out;
    info.product = candidate.product;
    devices.push_back(std::move(info));
  }
  if (!devices.empty()) {
    return devices;
  }
  if (first_error) {
    return std::unexpected(std::move(*first_error));
  }
  return devices;
}

auto UsbScanTransport::open(const core::TransportOpenOptions& options) -> core::Result<core::UsbDeviceInfo> {
  if (impl_->opened) {
    return std::unexpected(
      core::make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_USB_TRANSPORT_ALREADY_OPEN));
  }
  impl_->io_state.cancel_requested.store(false, std::memory_order_release);
  if (!impl_->event) {
    impl_->event = create_transfer_event();
    if (!impl_->event) {
      return std::unexpected(core::make_platform_error(SCANNER_STATUS_IO,
                                                       SCANNER_DIAGNOSTIC_USBSCAN_OPEN_FAILED,
                                                       static_cast<std::int64_t>(GetLastError())));
    }
  }

  auto paths = device_interface_paths();
  if (!paths) {
    return std::unexpected(std::move(paths.error()));
  }

  std::optional<core::Error> first_error;
  const auto remember_error = [&](core::Error error) -> void {
    if (!first_error) {
      first_error = std::move(error);
    }
  };

  for (const auto& candidate : *paths) {
    if (!candidate.identity || candidate.identity->vendor_id != options.vendor_id ||
        candidate.identity->product_id != options.product_id) {
      continue;
    }
    WinHandle handle = open_interface(candidate.path);
    if (!handle) {
      remember_error(core::make_platform_error(SCANNER_STATUS_IO,
                                               SCANNER_DIAGNOSTIC_USBSCAN_OPEN_FAILED,
                                               static_cast<std::int64_t>(GetLastError())));
      continue;
    }
    const IoHandles handles{.handle = handle.get(), .event = impl_->event.get()};
    DEVICE_DESCRIPTOR descriptor{};
    const IoResult descriptor_result = query_descriptor(handles, descriptor);
    if (!descriptor_result.ok) {
      remember_error(core::make_platform_error(SCANNER_STATUS_IO,
                                               SCANNER_DIAGNOSTIC_USBSCAN_DESCRIPTOR_FAILED,
                                               static_cast<std::int64_t>(descriptor_result.error)));
      continue;
    }
    if (descriptor.usVendorId != options.vendor_id || descriptor.usProductId != options.product_id) {
      continue;
    }

    USBSCAN_PIPE_CONFIGURATION pipe_configuration{};
    const IoResult pipe_result = query_pipe_configuration(handles, pipe_configuration);
    if (!pipe_result.ok) {
      remember_error(core::make_platform_error(SCANNER_STATUS_IO,
                                               SCANNER_DIAGNOSTIC_USBSCAN_PIPE_CONFIGURATION_FAILED,
                                               static_cast<std::int64_t>(pipe_result.error)));
      continue;
    }
    const auto [bulk_in, bulk_out, valid] = select_bulk_endpoints(pipe_configuration);
    if (!valid) {
      remember_error(
        core::make_error(SCANNER_STATUS_NOT_SUPPORTED, SCANNER_DIAGNOSTIC_USB_NO_BULK_ENDPOINTS));
      continue;
    }

    core::UsbDeviceInfo info;
    info.vendor_id = descriptor.usVendorId;
    info.product_id = descriptor.usProductId;
    info.bus_number = candidate.bus_number;
    info.address = candidate.address;
    info.configuration_value = 0;
    info.interface_number = 0;
    info.bulk_in_endpoint = bulk_in;
    info.bulk_out_endpoint = bulk_out;
    info.product = candidate.product;
    if (!options.serial.empty() && info.serial != options.serial) {
      continue;
    }
    if ((options.bus_number != 0 || options.address != 0) && options.allow_bus_address_match &&
        (info.bus_number != options.bus_number || info.address != options.address)) {
      continue;
    }

    impl_->handle = std::move(handle);
    impl_->raw_handle.store(impl_->handle.get(), std::memory_order_release);
    impl_->info = info;
    impl_->opened = true;
    impl_->read_timeout_seconds = kDefaultUsbScanTimeoutSeconds;
    impl_->write_timeout_seconds = kDefaultUsbScanTimeoutSeconds;
    return info;
  }

  if (first_error) {
    return std::unexpected(std::move(*first_error));
  }
  return std::unexpected(core::make_usb_device_error(SCANNER_STATUS_DEVICE_MISMATCH,
                                                     SCANNER_DIAGNOSTIC_USB_NO_MATCHING_DEVICE,
                                                     options.vendor_id,
                                                     options.product_id,
                                                     0,
                                                     0,
                                                     SCANNER_USB_OPERATION_NONE,
                                                     0));
}

auto UsbScanTransport::close() noexcept -> core::Result<void> {
  if (!impl_) {
    return {};
  }
  if (std::add_const_t<HANDLE> raw = impl_->raw_handle.exchange(nullptr, std::memory_order_acq_rel);
      raw != nullptr && raw != INVALID_HANDLE_VALUE) {
    (void)CancelIoEx(raw, nullptr);
  }
  impl_->handle.reset();
  impl_->opened = false;
  impl_->info = {};
  impl_->io_state.cancel_requested.store(false, std::memory_order_release);
  impl_->read_timeout_seconds = kDefaultUsbScanTimeoutSeconds;
  impl_->write_timeout_seconds = kDefaultUsbScanTimeoutSeconds;
  return {};
}

auto UsbScanTransport::reset() -> core::Result<void> {
  if (!impl_->opened || !impl_->handle) {
    return std::unexpected(core::make_error(SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_USB_TRANSPORT_NOT_OPEN));
  }
  return std::unexpected(
    core::make_error(SCANNER_STATUS_NOT_SUPPORTED, SCANNER_DIAGNOSTIC_USBSCAN_RESET_UNSUPPORTED));
}

auto UsbScanTransport::write_bulk(const std::span<const std::byte> data,
                                  const std::chrono::milliseconds timeout) -> core::Result<std::size_t> {
  if (!impl_->opened || !impl_->handle) {
    return std::unexpected(core::make_error(SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_USB_TRANSPORT_NOT_OPEN));
  }
  if (data.size() > static_cast<std::size_t>(std::numeric_limits<DWORD>::max())) {
    return std::unexpected(core::make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                                 SCANNER_DIAGNOSTIC_USB_WRITE_TOO_LARGE,
                                                 std::numeric_limits<DWORD>::max(),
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
  if (data.empty()) {
    return std::size_t{0};
  }
  if (impl_->io_state.cancel_requested.load(std::memory_order_acquire)) {
    return std::unexpected(core::make_transfer_error(SCANNER_STATUS_CANCELLED,
                                                     SCANNER_DIAGNOSTIC_USBSCAN_BULK_CANCELLED,
                                                     SCANNER_USB_DIRECTION_WRITE,
                                                     timeout.count()));
  }

  if (const ULONG seconds = timeout_seconds(timeout); seconds != impl_->write_timeout_seconds) {
    USBSCAN_TIMEOUT driver_timeout{
      .TimeoutRead = impl_->read_timeout_seconds,
      .TimeoutWrite = seconds,
      .TimeoutEvent = kDefaultUsbScanTimeoutSeconds,
    };
    const IoResult timeout_result =
      overlapped_device_control(IoHandles{.handle = impl_->handle.get(), .event = impl_->event.get()},
                                &impl_->io_state,
                                IOCTL_SET_TIMEOUT,
                                &driver_timeout,
                                sizeof(driver_timeout),
                                nullptr,
                                0);
    if (!timeout_result.ok) {
      if (impl_->io_state.cancel_requested.load(std::memory_order_acquire)) {
        return std::unexpected(core::make_transfer_error(SCANNER_STATUS_CANCELLED,
                                                         SCANNER_DIAGNOSTIC_USBSCAN_BULK_CANCELLED,
                                                         SCANNER_USB_DIRECTION_WRITE,
                                                         timeout.count(),
                                                         static_cast<std::int32_t>(timeout_result.error)));
      }
      return std::unexpected(core::make_transfer_error(SCANNER_STATUS_IO,
                                                       SCANNER_DIAGNOSTIC_USBSCAN_TIMEOUT_FAILED,
                                                       SCANNER_USB_DIRECTION_WRITE,
                                                       timeout.count(),
                                                       static_cast<std::int32_t>(timeout_result.error)));
    }
    impl_->write_timeout_seconds = seconds;
  }

  const auto [ok, transferred, error] =
    overlapped_write(IoHandles{.handle = impl_->handle.get(), .event = impl_->event.get()},
                     &impl_->io_state,
                     data.data(),
                     static_cast<DWORD>(data.size()));
  if (ok) {
    return static_cast<std::size_t>(transferred);
  }
  return std::unexpected(make_bulk_error(error,
                                         false,
                                         SCANNER_USB_DIRECTION_WRITE,
                                         timeout.count(),
                                         impl_->io_state.cancel_requested.load(std::memory_order_acquire)));
}

auto UsbScanTransport::read_bulk(std::span<std::byte> buffer, const std::chrono::milliseconds timeout)
  -> core::Result<std::size_t> {
  if (!impl_->opened || !impl_->handle) {
    return std::unexpected(core::make_error(SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_USB_TRANSPORT_NOT_OPEN));
  }
  if (buffer.size() > static_cast<std::size_t>(std::numeric_limits<DWORD>::max())) {
    return std::unexpected(core::make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                                 SCANNER_DIAGNOSTIC_USB_READ_TOO_LARGE,
                                                 std::numeric_limits<DWORD>::max(),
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
  if (impl_->io_state.cancel_requested.load(std::memory_order_acquire)) {
    return std::unexpected(core::make_transfer_error(SCANNER_STATUS_CANCELLED,
                                                     SCANNER_DIAGNOSTIC_USBSCAN_BULK_CANCELLED,
                                                     SCANNER_USB_DIRECTION_READ,
                                                     timeout.count()));
  }

  if (const ULONG seconds = timeout_seconds(timeout); seconds != impl_->read_timeout_seconds) {
    USBSCAN_TIMEOUT driver_timeout{
      .TimeoutRead = seconds,
      .TimeoutWrite = impl_->write_timeout_seconds,
      .TimeoutEvent = kDefaultUsbScanTimeoutSeconds,
    };
    const IoResult timeout_result =
      overlapped_device_control(IoHandles{.handle = impl_->handle.get(), .event = impl_->event.get()},
                                &impl_->io_state,
                                IOCTL_SET_TIMEOUT,
                                &driver_timeout,
                                sizeof(driver_timeout),
                                nullptr,
                                0);
    if (!timeout_result.ok) {
      if (impl_->io_state.cancel_requested.load(std::memory_order_acquire)) {
        return std::unexpected(core::make_transfer_error(SCANNER_STATUS_CANCELLED,
                                                         SCANNER_DIAGNOSTIC_USBSCAN_BULK_CANCELLED,
                                                         SCANNER_USB_DIRECTION_READ,
                                                         timeout.count(),
                                                         static_cast<std::int32_t>(timeout_result.error)));
      }
      return std::unexpected(core::make_transfer_error(SCANNER_STATUS_IO,
                                                       SCANNER_DIAGNOSTIC_USBSCAN_TIMEOUT_FAILED,
                                                       SCANNER_USB_DIRECTION_READ,
                                                       timeout.count(),
                                                       static_cast<std::int32_t>(timeout_result.error)));
    }
    impl_->read_timeout_seconds = seconds;
  }

  const auto [ok, transferred, error] =
    overlapped_read(IoHandles{.handle = impl_->handle.get(), .event = impl_->event.get()},
                    &impl_->io_state,
                    buffer.data(),
                    static_cast<DWORD>(buffer.size()));
  if (ok) {
    return static_cast<std::size_t>(transferred);
  }
  return std::unexpected(make_bulk_error(error,
                                         true,
                                         SCANNER_USB_DIRECTION_READ,
                                         timeout.count(),
                                         impl_->io_state.cancel_requested.load(std::memory_order_acquire)));
}

auto UsbScanTransport::cancel() -> core::Result<void> {
  impl_->io_state.cancel_requested.store(true, std::memory_order_release);
  const std::scoped_lock lock(impl_->io_state.mutex);
  if (std::add_const_t<HANDLE> handle = impl_->raw_handle.load(std::memory_order_acquire);
      handle != nullptr && handle != INVALID_HANDLE_VALUE && impl_->io_state.active_overlapped != nullptr) {
    if (CancelIoEx(handle, impl_->io_state.active_overlapped) == FALSE) {
      if (const DWORD error = GetLastError(); error != ERROR_NOT_FOUND) {
        return std::unexpected(core::make_platform_error(
          SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_USBSCAN_CANCEL_FAILED, static_cast<std::int64_t>(error)));
      }
    }
  }
  return {};
}

void UsbScanTransport::clear_cancel() noexcept {
  impl_->io_state.cancel_requested.store(false, std::memory_order_release);
}

} // namespace scanner::transport

namespace {

template <typename Fn> [[nodiscard]] auto guarded_usbscan_c_api(Fn&& fn) noexcept -> scanner_result {
  try {
    return std::forward<Fn>(fn)();
  } catch (const std::bad_alloc&) {
    return scanner::core::make_c_error(SCANNER_STATUS_OUT_OF_MEMORY, SCANNER_DIAGNOSTIC_OUT_OF_MEMORY);
  } catch (...) {
    return scanner::core::make_c_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_UNEXPECTED_EXCEPTION);
  }
}

} // namespace

extern "C" auto scanner_usbscan_install_transport_backend(void) -> int {
  const auto result = guarded_usbscan_c_api([] -> scanner_result {
    scanner::core::register_transport_factory(SCANNER_TRANSPORT_BACKEND_USBSCAN,
                                              [] -> std::shared_ptr<scanner::core::Transport> {
                                                return std::static_pointer_cast<scanner::core::Transport>(
                                                  std::make_shared<scanner::transport::UsbScanTransport>());
                                              });
    return scanner::core::make_c_success();
  });
  return static_cast<int>(result.status);
}

extern "C" auto scanner_usbscan_enumerate_devices(const std::uint16_t vendor_id,
                                                  const std::uint16_t product_id,
                                                  scanner_usbscan_device_info* const out_devices,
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

  return guarded_usbscan_c_api([&] -> scanner_result {
    const auto enumerated = scanner::transport::UsbScanTransport::enumerate(vendor_id, product_id);
    if (!enumerated) {
      return make_c_result(enumerated.error());
    }

    *out_count = enumerated->size();
    if (out_devices == nullptr) {
      return make_c_success();
    }
    if (capacity < enumerated->size()) {
      return make_c_result(make_size_error(SCANNER_STATUS_BUFFER_TOO_SMALL,
                                           SCANNER_DIAGNOSTIC_OUTPUT_BUFFER_TOO_SMALL,
                                           enumerated->size(),
                                           capacity));
    }

    auto destination_output = std::span(out_devices, enumerated->size()).begin();
    for (const auto& [source_vendor_id,
                      source_product_id,
                      bus_number,
                      address,
                      configuration_value,
                      interface_number,
                      bulk_in_endpoint,
                      bulk_out_endpoint,
                      product,
                      serial] : *enumerated) {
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
    return make_c_success();
  });
}

// NOLINTEND(misc-include-cleaner)
