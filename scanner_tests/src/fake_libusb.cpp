#include "fake_libusb.hpp"

#include "allocation_injection.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <libusb.h>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>

// ReSharper disable once CppClassNeverUsed, CppUseInternalLinkage
struct libusb_context {
  bool live{false};
};

// ReSharper disable once CppClassNeverUsed, CppUseInternalLinkage
struct libusb_device {
  int slot{-1};
};

// ReSharper disable once CppClassNeverUsed, CppUseInternalLinkage
struct libusb_device_handle {
  int device_index{-1};
  bool live{false};
  bool claimed{false};
  int claimed_interface{-1};
};

namespace scanner_test::fake_libusb {
namespace {

constexpr std::size_t kMaxDevices = 8U;
constexpr std::size_t kMaxLists = 4U;
constexpr std::size_t kMaxContexts = 4U;
constexpr std::size_t kMaxHandles = 8U;

struct DeviceSlot {
  DeviceSpec spec;
  bool config_live{false};
  libusb_device device;
  libusb_device_descriptor descriptor{};
  std::array<libusb_endpoint_descriptor, 2U> endpoints{};
  libusb_interface_descriptor interface_descriptor{};
  libusb_interface interface{};
  libusb_config_descriptor config{};
};

struct State {
  std::array<DeviceSlot, kMaxDevices> devices;
  std::array<libusb_context, kMaxContexts> contexts;
  std::array<std::array<libusb_device*, kMaxDevices + 1U>, kMaxLists> lists{};
  std::array<bool, kMaxLists> list_live{};
  std::array<int, kMaxLists> list_counts{};
  std::array<libusb_device_handle, kMaxHandles> handles;
  Statistics stats;
  std::size_t device_count{0};
  int init_result{LIBUSB_SUCCESS};
  int device_list_result{LIBUSB_SUCCESS};
  int get_config_descriptor_result{LIBUSB_SUCCESS};
  int open_result{LIBUSB_SUCCESS};
  int get_configuration_result{LIBUSB_SUCCESS};
  int set_configuration_result{LIBUSB_SUCCESS};
  int claim_interface_result{LIBUSB_SUCCESS};
  int active_configuration{1};
  ThrowPoint throw_point{ThrowPoint::none};
  ThrowMode throw_mode{ThrowMode::none};
};

auto state() noexcept -> State& {
  static State value;
  return value;
}

void maybe_throw(const ThrowPoint point) {
  if (state().throw_point != point) {
    return;
  }
  if (state().throw_mode == ThrowMode::none) {
    return;
  }
  if (state().throw_mode == ThrowMode::bad_alloc) {
    throw std::bad_alloc{};
  }
  throw std::runtime_error("fake libusb injected failure");
}

auto record_event() noexcept -> std::uint64_t {
  return ++state().stats.event_counter;
}

auto find_device_slot(const libusb_device* const device) noexcept -> int {
  if (device == nullptr || device->slot < 0) {
    return -1;
  }
  if (std::cmp_greater_equal(device->slot, state().device_count)) {
    return -1;
  }
  return device->slot;
}

auto rebuild_descriptors(DeviceSlot& slot, const int index) -> void {
  slot.device.slot = index;
  slot.descriptor = libusb_device_descriptor{
    .bLength = sizeof(libusb_device_descriptor),
    .bDescriptorType = 1U,
    .bcdUSB = 0x0200U,
    .bDeviceClass = 0U,
    .bDeviceSubClass = 0U,
    .bDeviceProtocol = 0U,
    .bMaxPacketSize0 = 64U,
    .idVendor = slot.spec.vendor_id,
    .idProduct = slot.spec.product_id,
    .bcdDevice = 0U,
    .iManufacturer = 0U,
    .iProduct = slot.spec.product.empty() ? std::uint8_t{0U} : std::uint8_t{1U},
    .iSerialNumber = slot.spec.serial.empty() ? std::uint8_t{0U} : std::uint8_t{2U},
    .bNumConfigurations = 1U,
  };
  slot.endpoints.front() = libusb_endpoint_descriptor{};
  slot.endpoints.front().bEndpointAddress = slot.spec.bulk_in_endpoint;
  slot.endpoints.front().bmAttributes = LIBUSB_TRANSFER_TYPE_BULK;
  slot.endpoints.back() = libusb_endpoint_descriptor{};
  slot.endpoints.back().bEndpointAddress = slot.spec.bulk_out_endpoint;
  slot.endpoints.back().bmAttributes = LIBUSB_TRANSFER_TYPE_BULK;
  slot.interface_descriptor = libusb_interface_descriptor{};
  slot.interface_descriptor.bInterfaceNumber = slot.spec.interface_number;
  slot.interface_descriptor.bNumEndpoints = slot.spec.has_bulk_endpoints ? 2U : 0U;
  slot.interface_descriptor.endpoint = slot.endpoints.data();
  slot.interface = libusb_interface{
    .altsetting = slot.spec.has_bulk_endpoints ? &slot.interface_descriptor : nullptr,
    .num_altsetting = slot.spec.has_bulk_endpoints ? 1 : 0,
  };
  slot.config = libusb_config_descriptor{};
  slot.config.bConfigurationValue = slot.spec.configuration_value;
  slot.config.bNumInterfaces = 1U;
  slot.config.interface = &slot.interface;
}

auto reset_live_objects() noexcept -> void {
  auto& value = state();
  for (auto& [live] : value.contexts) {
    live = false;
  }
  for (auto& list_live : value.list_live) {
    list_live = false;
  }
  for (auto& list_count : value.list_counts) {
    list_count = 0;
  }
  for (auto& handle : value.handles) {
    handle = libusb_device_handle{};
  }
  for (auto& device : value.devices) {
    device.config_live = false;
  }
  value.stats = Statistics{};
  value.init_result = LIBUSB_SUCCESS;
  value.device_list_result = LIBUSB_SUCCESS;
  value.get_config_descriptor_result = LIBUSB_SUCCESS;
  value.open_result = LIBUSB_SUCCESS;
  value.get_configuration_result = LIBUSB_SUCCESS;
  value.set_configuration_result = LIBUSB_SUCCESS;
  value.claim_interface_result = LIBUSB_SUCCESS;
  value.active_configuration = 1;
  value.throw_point = ThrowPoint::none;
  value.throw_mode = ThrowMode::none;
}

} // namespace

void reset() {
  auto& value = state();
  reset_live_objects();
  value.device_count = 0U;
  for (auto& device : value.devices) {
    device = DeviceSlot{};
  }
}

void reset_runtime() {
  reset_live_objects();
}

void add_device(DeviceSpec spec) {
  auto& value = state();
  if (value.device_count >= kMaxDevices) {
    throw std::length_error("too many fake libusb devices");
  }
  const auto index = static_cast<int>(value.device_count);
  auto& slot = value.devices.at(value.device_count);
  ++value.device_count;
  slot.spec = std::move(spec);
  slot.config_live = false;
  rebuild_descriptors(slot, index);
}

void set_init_result(const int result) noexcept {
  state().init_result = result;
}

void set_device_list_result(const int result) noexcept {
  state().device_list_result = result;
}

void set_get_config_descriptor_result(const int result) noexcept {
  state().get_config_descriptor_result = result;
}

void set_open_result(const int result) noexcept {
  state().open_result = result;
}

void set_get_configuration_result(const int result) noexcept {
  state().get_configuration_result = result;
}

void set_set_configuration_result(const int result) noexcept {
  state().set_configuration_result = result;
}

void set_claim_interface_result(const int result) noexcept {
  state().claim_interface_result = result;
}

void set_active_configuration(const int configuration) noexcept {
  state().active_configuration = configuration;
}

void set_throw(const ThrowPoint point, const ThrowMode mode) noexcept {
  state().throw_point = point;
  state().throw_mode = mode;
}

void clear_throw() noexcept {
  state().throw_point = ThrowPoint::none;
  state().throw_mode = ThrowMode::none;
}

void clear_overrides() noexcept {
  auto& value = state();
  value.init_result = LIBUSB_SUCCESS;
  value.device_list_result = LIBUSB_SUCCESS;
  value.get_config_descriptor_result = LIBUSB_SUCCESS;
  value.open_result = LIBUSB_SUCCESS;
  value.get_configuration_result = LIBUSB_SUCCESS;
  value.set_configuration_result = LIBUSB_SUCCESS;
  value.claim_interface_result = LIBUSB_SUCCESS;
  value.active_configuration = 1;
  clear_throw();
}

auto statistics() noexcept -> const Statistics& {
  return state().stats;
}

} // namespace scanner_test::fake_libusb

extern "C" {

auto LIBUSB_CALL libusb_init(libusb_context** const ctx) -> int {
  if (ctx == nullptr) {
    return LIBUSB_ERROR_INVALID_PARAM;
  }
  *ctx = nullptr;
  scanner_test::fake_libusb::maybe_throw(scanner_test::fake_libusb::ThrowPoint::init);
  auto& value = scanner_test::fake_libusb::state();
  if (value.init_result != LIBUSB_SUCCESS) {
    return value.init_result;
  }
  for (auto& context : value.contexts) {
    if (!context.live) {
      context.live = true;
      ++value.stats.context_init_count;
      ++value.stats.live_contexts;
      *ctx = &context;
      return LIBUSB_SUCCESS;
    }
  }
  return LIBUSB_ERROR_NO_MEM;
}

auto LIBUSB_CALL libusb_exit(libusb_context* const ctx) -> void {
  if (ctx == nullptr || !ctx->live) {
    ++scanner_test::fake_libusb::state().stats.invalid_context_exits;
    return;
  }
  auto& value = scanner_test::fake_libusb::state();
  if (value.stats.live_device_lists > 0) {
    value.stats.exit_with_live_list = true;
  }
  if (value.stats.live_handles > 0) {
    value.stats.exit_with_live_handle = true;
  }
  if (value.stats.live_claims > 0) {
    value.stats.exit_with_live_claim = true;
  }
  ctx->live = false;
  ++value.stats.context_exit_count;
  --value.stats.live_contexts;
  value.stats.last_context_exit_event = scanner_test::fake_libusb::record_event();
}

// NOLINTNEXTLINE(misc-const-correctness,misc-include-cleaner) -- Mirrors libusb C API.
auto LIBUSB_CALL libusb_get_device_list(libusb_context* const ctx, libusb_device*** const list) -> ssize_t {
  if (list == nullptr) {
    return LIBUSB_ERROR_INVALID_PARAM;
  }
  *list = nullptr;
  if (ctx == nullptr || !ctx->live) {
    return LIBUSB_ERROR_INVALID_PARAM;
  }
  scanner_test::fake_libusb::maybe_throw(scanner_test::fake_libusb::ThrowPoint::get_device_list);
  auto& value = scanner_test::fake_libusb::state();
  if (value.device_list_result != LIBUSB_SUCCESS) {
    return value.device_list_result;
  }
  for (std::size_t index = 0U; index < scanner_test::fake_libusb::kMaxLists; ++index) {
    if (!value.list_live.at(index)) {
      value.list_live.at(index) = true;
      const auto count = static_cast<int>(value.device_count);
      value.list_counts.at(index) = count;
      for (std::size_t device_index = 0U; device_index < value.device_count; ++device_index) {
        value.lists.at(index).at(device_index) = &value.devices.at(device_index).device;
      }
      value.lists.at(index).at(value.device_count) = nullptr;
      *list = value.lists.at(index).data();
      ++value.stats.device_list_alloc_count;
      ++value.stats.live_device_lists;
      value.stats.outstanding_device_refs += count;
      return static_cast<ssize_t>(count);
    }
  }
  return LIBUSB_ERROR_NO_MEM;
}

// NOLINTNEXTLINE(misc-const-correctness) -- Mirrors libusb C API.
auto LIBUSB_CALL libusb_free_device_list(libusb_device** const list, const int unref_devices) -> void {
  auto& value = scanner_test::fake_libusb::state();
  for (std::size_t index = 0U; index < scanner_test::fake_libusb::kMaxLists; ++index) {
    if (value.lists.at(index).data() == list && value.list_live.at(index)) {
      value.list_live.at(index) = false;
      --value.stats.live_device_lists;
      if (unref_devices == 1) {
        value.stats.outstanding_device_refs -= value.list_counts.at(index);
      } else {
        ++value.stats.wrong_unref_flags;
      }
      ++value.stats.device_list_free_count;
      value.stats.last_list_free_event = scanner_test::fake_libusb::record_event();
      return;
    }
  }
  ++value.stats.invalid_device_list_frees;
}

// NOLINTNEXTLINE(misc-const-correctness) -- Mirrors libusb C API.
auto LIBUSB_CALL libusb_get_device_descriptor(libusb_device* const dev, libusb_device_descriptor* const desc)
  -> int {
  scanner_test::fake_libusb::maybe_throw(scanner_test::fake_libusb::ThrowPoint::get_device_descriptor);
  if (desc == nullptr) {
    return LIBUSB_ERROR_INVALID_PARAM;
  }
  const int slot = scanner_test::fake_libusb::find_device_slot(dev);
  if (slot < 0) {
    return LIBUSB_ERROR_INVALID_PARAM;
  }
  const auto& value = scanner_test::fake_libusb::state();
  *desc = value.devices.at(static_cast<std::size_t>(slot)).descriptor;
  return LIBUSB_SUCCESS;
}

// NOLINTNEXTLINE(misc-const-correctness) -- Mirrors libusb C API.
auto LIBUSB_CALL libusb_get_bus_number(libusb_device* const dev) -> uint8_t {
  const int slot = scanner_test::fake_libusb::find_device_slot(dev);
  if (slot < 0) {
    return 0U;
  }
  return scanner_test::fake_libusb::state().devices.at(static_cast<std::size_t>(slot)).spec.bus_number;
}

// NOLINTNEXTLINE(misc-const-correctness) -- Mirrors libusb C API.
auto LIBUSB_CALL libusb_get_device_address(libusb_device* const dev) -> uint8_t {
  const int slot = scanner_test::fake_libusb::find_device_slot(dev);
  if (slot < 0) {
    return 0U;
  }
  return scanner_test::fake_libusb::state().devices.at(static_cast<std::size_t>(slot)).spec.address;
}

// NOLINTNEXTLINE(misc-const-correctness) -- Mirrors libusb C API.
auto LIBUSB_CALL libusb_get_config_descriptor(libusb_device* const dev,
                                              const uint8_t config_index,
                                              libusb_config_descriptor** const config) -> int {
  if (config == nullptr) {
    return LIBUSB_ERROR_INVALID_PARAM;
  }
  *config = nullptr;
  scanner_test::fake_libusb::maybe_throw(scanner_test::fake_libusb::ThrowPoint::get_config_descriptor);
  auto& value = scanner_test::fake_libusb::state();
  if (value.get_config_descriptor_result != LIBUSB_SUCCESS) {
    return value.get_config_descriptor_result;
  }
  if (config_index != 0U) {
    return LIBUSB_ERROR_NOT_FOUND;
  }
  const int slot = scanner_test::fake_libusb::find_device_slot(dev);
  if (slot < 0) {
    return LIBUSB_ERROR_INVALID_PARAM;
  }
  auto& device = value.devices.at(static_cast<std::size_t>(slot));
  if (device.config_live) {
    return LIBUSB_ERROR_BUSY;
  }
  device.config_live = true;
  ++value.stats.config_alloc_count;
  ++value.stats.live_configs;
  *config = &device.config;
  return LIBUSB_SUCCESS;
}

// NOLINTNEXTLINE(misc-const-correctness) -- Mirrors libusb C API.
auto LIBUSB_CALL libusb_free_config_descriptor(libusb_config_descriptor* const config) -> void {
  auto& value = scanner_test::fake_libusb::state();
  for (auto& device : value.devices) {
    if (&device.config == config && device.config_live) {
      device.config_live = false;
      --value.stats.live_configs;
      ++value.stats.config_free_count;
      value.stats.last_config_free_event = scanner_test::fake_libusb::record_event();
      return;
    }
  }
  ++value.stats.invalid_config_frees;
}

// NOLINTNEXTLINE(misc-const-correctness) -- Mirrors libusb C API.
auto LIBUSB_CALL libusb_open(libusb_device* const dev, libusb_device_handle** const dev_handle) -> int {
  if (dev_handle == nullptr) {
    return LIBUSB_ERROR_INVALID_PARAM;
  }
  *dev_handle = nullptr;
  scanner_test::fake_libusb::maybe_throw(scanner_test::fake_libusb::ThrowPoint::open);
  auto& value = scanner_test::fake_libusb::state();
  if (value.open_result != LIBUSB_SUCCESS) {
    return value.open_result;
  }
  const int device_index = scanner_test::fake_libusb::find_device_slot(dev);
  if (device_index < 0) {
    return LIBUSB_ERROR_INVALID_PARAM;
  }
  for (std::size_t index = 0U; index < scanner_test::fake_libusb::kMaxHandles; ++index) {
    auto& handle = value.handles.at(index);
    if (!handle.live) {
      handle = libusb_device_handle{
        .device_index = device_index,
        .live = true,
        .claimed = false,
        .claimed_interface = -1,
      };
      ++value.stats.open_count;
      ++value.stats.live_handles;
      *dev_handle = &handle;
      return LIBUSB_SUCCESS;
    }
  }
  return LIBUSB_ERROR_NO_MEM;
}

auto LIBUSB_CALL libusb_close(libusb_device_handle* const dev_handle) -> void {
  auto& value = scanner_test::fake_libusb::state();
  if (dev_handle == nullptr || !dev_handle->live) {
    ++value.stats.invalid_handle_closes;
    return;
  }
  if (dev_handle->claimed) {
    ++value.stats.close_with_live_claim;
  }
  dev_handle->live = false;
  ++value.stats.close_count;
  --value.stats.live_handles;
  value.stats.last_handle_close_event = scanner_test::fake_libusb::record_event();
}

// NOLINTNEXTLINE(misc-const-correctness) -- Mirrors libusb C API.
auto LIBUSB_CALL libusb_get_configuration(libusb_device_handle* const dev, int* const config) -> int {
  if (config == nullptr) {
    return LIBUSB_ERROR_INVALID_PARAM;
  }
  scanner_test::fake_libusb::maybe_throw(scanner_test::fake_libusb::ThrowPoint::get_configuration);
  const auto& value = scanner_test::fake_libusb::state();
  if (dev == nullptr || !dev->live) {
    return LIBUSB_ERROR_INVALID_PARAM;
  }
  if (value.get_configuration_result != LIBUSB_SUCCESS) {
    return value.get_configuration_result;
  }
  *config = value.active_configuration;
  return LIBUSB_SUCCESS;
}

// NOLINTNEXTLINE(misc-const-correctness) -- Mirrors libusb C API.
auto LIBUSB_CALL libusb_set_configuration(libusb_device_handle* const dev_handle, const int configuration)
  -> int {
  scanner_test::fake_libusb::maybe_throw(scanner_test::fake_libusb::ThrowPoint::set_configuration);
  auto& value = scanner_test::fake_libusb::state();
  if (dev_handle == nullptr || !dev_handle->live) {
    return LIBUSB_ERROR_INVALID_PARAM;
  }
  if (value.set_configuration_result != LIBUSB_SUCCESS) {
    return value.set_configuration_result;
  }
  value.active_configuration = configuration;
  return LIBUSB_SUCCESS;
}

auto LIBUSB_CALL libusb_claim_interface(libusb_device_handle* const dev_handle, const int interface_number)
  -> int {
  scanner_test::fake_libusb::maybe_throw(scanner_test::fake_libusb::ThrowPoint::claim_interface);
  auto& value = scanner_test::fake_libusb::state();
  if (dev_handle == nullptr || !dev_handle->live) {
    return LIBUSB_ERROR_INVALID_PARAM;
  }
  if (value.claim_interface_result != LIBUSB_SUCCESS) {
    return value.claim_interface_result;
  }
  if (dev_handle->claimed) {
    return LIBUSB_ERROR_BUSY;
  }
  dev_handle->claimed = true;
  dev_handle->claimed_interface = interface_number;
  ++value.stats.claim_count;
  ++value.stats.live_claims;
  value.stats.last_claim_event = scanner_test::fake_libusb::record_event();
  value.stats.allocation_count_at_claim = scanner_test::allocation_count();
  return LIBUSB_SUCCESS;
}

auto LIBUSB_CALL libusb_release_interface(libusb_device_handle* const dev_handle, const int interface_number)
  -> int {
  auto& value = scanner_test::fake_libusb::state();
  if (dev_handle == nullptr || !dev_handle->live || !dev_handle->claimed ||
      dev_handle->claimed_interface != interface_number) {
    ++value.stats.release_without_claim;
    return LIBUSB_ERROR_NOT_FOUND;
  }
  dev_handle->claimed = false;
  dev_handle->claimed_interface = -1;
  ++value.stats.release_count;
  --value.stats.live_claims;
  return LIBUSB_SUCCESS;
}

// NOLINTNEXTLINE(misc-const-correctness) -- Mirrors libusb C API.
auto LIBUSB_CALL libusb_reset_device(libusb_device_handle* const dev_handle) -> int {
  if (dev_handle == nullptr || !dev_handle->live) {
    return LIBUSB_ERROR_INVALID_PARAM;
  }
  return LIBUSB_SUCCESS;
}

// NOLINTNEXTLINE(misc-const-correctness) -- Mirrors libusb C API.
auto LIBUSB_CALL libusb_get_string_descriptor_ascii(libusb_device_handle* const dev_handle,
                                                    const uint8_t desc_index,
                                                    unsigned char* const data,
                                                    const int length) -> int {
  scanner_test::fake_libusb::maybe_throw(scanner_test::fake_libusb::ThrowPoint::get_string_descriptor);
  if (dev_handle == nullptr || !dev_handle->live || data == nullptr || length <= 0) {
    return LIBUSB_ERROR_INVALID_PARAM;
  }
  const auto& value = scanner_test::fake_libusb::state();
  if (dev_handle->device_index < 0 || std::cmp_greater_equal(dev_handle->device_index, value.device_count)) {
    return LIBUSB_ERROR_INVALID_PARAM;
  }
  const auto& spec = value.devices.at(static_cast<std::size_t>(dev_handle->device_index)).spec;
  const std::string* string = nullptr;
  if (desc_index == 1U) {
    string = &spec.product;
  } else if (desc_index == 2U) {
    string = &spec.serial;
  } else {
    return LIBUSB_ERROR_NOT_FOUND;
  }
  const std::size_t count = std::min(string->size(), static_cast<std::size_t>(length));
  if (count != 0U) {
    std::copy_n(string->data(), count, data);
  }
  return static_cast<int>(count);
}

// Mirrors libusb C API; non-const pointee signatures are fixed by libusb.h.
// NOLINTBEGIN(misc-const-correctness,readability-non-const-parameter)
auto LIBUSB_CALL libusb_bulk_transfer(libusb_device_handle* const dev_handle,
                                      const unsigned char endpoint,
                                      unsigned char* const data,
                                      const int length,
                                      int* const transferred,
                                      const unsigned int timeout) -> int {
  // NOLINTEND(misc-const-correctness,readability-non-const-parameter)
  (void)dev_handle;
  (void)endpoint;
  (void)data;
  (void)length;
  (void)timeout;
  if (transferred != nullptr) {
    *transferred = 0;
  }
  return LIBUSB_SUCCESS;
}

// NOLINTNEXTLINE(misc-const-correctness) -- Mirrors libusb C API.
auto LIBUSB_CALL libusb_kernel_driver_active(libusb_device_handle* const dev_handle,
                                             const int interface_number) -> int {
  (void)dev_handle;
  (void)interface_number;
  return 0;
}

// NOLINTNEXTLINE(misc-const-correctness) -- Mirrors libusb C API.
auto LIBUSB_CALL libusb_detach_kernel_driver(libusb_device_handle* const dev_handle,
                                             const int interface_number) -> int {
  (void)dev_handle;
  (void)interface_number;
  return LIBUSB_SUCCESS;
}

} // extern "C"
