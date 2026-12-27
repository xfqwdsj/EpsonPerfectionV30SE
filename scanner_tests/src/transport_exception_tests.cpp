#include "allocation_injection.hpp"
#include "test_support.hpp"

#include "scanner/core/backend_registry.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/transport.hpp"
#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "scanner/scanner_transport_support.h"
#include "scanner/transport/mock_c_api.h"
#include "scanner/transport/registry_c_api.h"

#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
#include "fake_libusb.hpp"
#include "scanner/transport/libusb_c_api.h"
#include "scanner/transport/libusb_transport.hpp"

#include <libusb.h>
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <expected>
#include <functional>
#include <memory>
#include <new>
#include <optional>
#include <print>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>

using namespace scanner_test;

namespace {

using TransportFactory = std::function<std::shared_ptr<scanner::core::Transport>()>;

enum class RegistryInjection : std::uint8_t {
  none,
  bad_alloc,
  runtime_error,
};

auto registry_factories() -> std::array<TransportFactory, 2U>& {
  static std::array<TransportFactory, 2U> factories;
  return factories;
}

auto registry_injection() -> RegistryInjection& {
  static auto injection{RegistryInjection::none};
  return injection;
}

[[nodiscard]] auto backend_factory_index(const scanner_transport_backend backend) noexcept
  -> std::optional<std::size_t> {
  if (backend == SCANNER_TRANSPORT_BACKEND_MOCK) {
    return 0U;
  }
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  if (backend == SCANNER_TRANSPORT_BACKEND_LIBUSB) {
    return 1U;
  }
#endif
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
  if (backend == SCANNER_TRANSPORT_BACKEND_USBSCAN) {
    return 1U;
  }
#endif
  return std::nullopt;
}

void clear_registry_state() {
  registry_factories() = {};
  registry_injection() = RegistryInjection::none;
}

[[nodiscard]] auto has_registered_factory(const scanner_transport_backend backend) -> bool {
  return static_cast<bool>(scanner::core::registered_transport_factory(backend));
}

void expect_error_result(scanner_result result,
                         const scanner_status expected_status,
                         const scanner_diagnostic_id expected_diagnostic) {
  EXPECT_EQ(result.status, expected_status);
  EXPECT_EQ(result.diagnostic.id, expected_diagnostic);
  scanner_result_free(&result);
}

[[nodiscard]] auto call_install_catching(const auto& call) -> int {
  try {
    return call();
  } catch (...) {
    return -1000;
  }
}

[[nodiscard]] auto call_enumerate_catching(scanner_result& result, const auto& call) -> bool {
  try {
    result = call();
    return true;
  } catch (...) {
    return false;
  }
}

template <typename Exception, typename Call>
[[nodiscard]] auto call_throws_exception(Call&& call) noexcept -> bool {
  try {
    const auto result = std::forward<Call>(call)();
    static_cast<void>(result);
    return false;
  } catch (const Exception&) {
    return true;
  } catch (...) {
    return false;
  }
}

} // namespace

namespace scanner::core {

void register_transport_factory(const scanner_transport_backend backend, TransportFactory factory) {
  switch (registry_injection()) {
  case RegistryInjection::bad_alloc:
    throw std::bad_alloc{};
  case RegistryInjection::runtime_error:
    throw std::runtime_error("injected transport factory registration failure");
  case RegistryInjection::none:
    break;
  }
  if (const auto index = backend_factory_index(backend); index.has_value()) {
    registry_factories().at(*index) = std::move(factory);
  }
}

auto registered_transport_factory(const scanner_transport_backend backend) -> TransportFactory {
  if (const auto index = backend_factory_index(backend); index.has_value()) {
    return registry_factories().at(*index);
  }
  return {};
}

} // namespace scanner::core

namespace {

void test_transport_install_c_api_and_registry_exceptions() {
  clear_registry_state();

  registry_injection() = RegistryInjection::bad_alloc;
  EXPECT_EQ(call_install_catching(scanner_mock_install_transport_backend),
            static_cast<int>(SCANNER_STATUS_OUT_OF_MEMORY));
  registry_injection() = RegistryInjection::runtime_error;
  EXPECT_EQ(call_install_catching(scanner_mock_install_transport_backend),
            static_cast<int>(SCANNER_STATUS_INTERNAL));
  registry_injection() = RegistryInjection::none;
  EXPECT_EQ(call_install_catching(scanner_mock_install_transport_backend), 0);
  EXPECT_TRUE(has_registered_factory(SCANNER_TRANSPORT_BACKEND_MOCK));

  clear_registry_state();
  registry_injection() = RegistryInjection::bad_alloc;
  {
    scanner_transport_backend_info info{.compiled = 1U, .installed = 1U, .available = 1U, .reserved = 1U};
    auto result = scanner_transport_backend_try_install(SCANNER_TRANSPORT_BACKEND_MOCK, &info);
    EXPECT_EQ(result.status, SCANNER_STATUS_OUT_OF_MEMORY);
    EXPECT_EQ(result.diagnostic.id, SCANNER_DIAGNOSTIC_OUT_OF_MEMORY);
    EXPECT_EQ(info.compiled, std::uint8_t{0U});
    EXPECT_EQ(info.installed, std::uint8_t{0U});
    EXPECT_EQ(info.available, std::uint8_t{0U});
    EXPECT_EQ(info.reserved, std::uint8_t{0U});
    scanner_result_free(&result);
  }

  registry_injection() = RegistryInjection::runtime_error;
  {
    scanner_transport_backend_info info{.compiled = 1U, .installed = 1U, .available = 1U, .reserved = 1U};
    auto result = scanner_transport_backend_try_install(SCANNER_TRANSPORT_BACKEND_MOCK, &info);
    EXPECT_EQ(result.status, SCANNER_STATUS_INTERNAL);
    EXPECT_EQ(result.diagnostic.id, SCANNER_DIAGNOSTIC_UNEXPECTED_EXCEPTION);
    EXPECT_EQ(info.compiled, std::uint8_t{0U});
    EXPECT_EQ(info.installed, std::uint8_t{0U});
    EXPECT_EQ(info.available, std::uint8_t{0U});
    EXPECT_EQ(info.reserved, std::uint8_t{0U});
    scanner_result_free(&result);
  }

  clear_registry_state();
  {
    scanner_transport_backend_info info{.compiled = 0U, .installed = 0U, .available = 0U, .reserved = 9U};
    auto result = scanner_transport_backend_try_install(SCANNER_TRANSPORT_BACKEND_MOCK, &info);
    EXPECT_EQ(result.status, SCANNER_STATUS_OK);
    EXPECT_EQ(info.compiled, std::uint8_t{1U});
    EXPECT_EQ(info.installed, std::uint8_t{1U});
    EXPECT_EQ(info.available, std::uint8_t{1U});
    EXPECT_EQ(info.reserved, std::uint8_t{0U});
    scanner_result_free(&result);
  }

#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  clear_registry_state();
  registry_injection() = RegistryInjection::bad_alloc;
  EXPECT_EQ(call_install_catching(scanner_libusb_install_transport_backend),
            static_cast<int>(SCANNER_STATUS_OUT_OF_MEMORY));
  registry_injection() = RegistryInjection::runtime_error;
  EXPECT_EQ(call_install_catching(scanner_libusb_install_transport_backend),
            static_cast<int>(SCANNER_STATUS_INTERNAL));
  registry_injection() = RegistryInjection::none;
  EXPECT_EQ(call_install_catching(scanner_libusb_install_transport_backend), 0);
  EXPECT_TRUE(has_registered_factory(SCANNER_TRANSPORT_BACKEND_LIBUSB));

  clear_registry_state();
  registry_injection() = RegistryInjection::bad_alloc;
  {
    scanner_transport_backend_info info{.compiled = 1U, .installed = 1U, .available = 1U, .reserved = 1U};
    auto result = scanner_transport_backend_try_install(SCANNER_TRANSPORT_BACKEND_LIBUSB, &info);
    EXPECT_EQ(result.status, SCANNER_STATUS_OUT_OF_MEMORY);
    EXPECT_EQ(result.diagnostic.id, SCANNER_DIAGNOSTIC_OUT_OF_MEMORY);
    EXPECT_EQ(info.available, std::uint8_t{0U});
    scanner_result_free(&result);
  }

  registry_injection() = RegistryInjection::runtime_error;
  {
    scanner_transport_backend_info info{.compiled = 1U, .installed = 1U, .available = 1U, .reserved = 1U};
    auto result = scanner_transport_backend_try_install(SCANNER_TRANSPORT_BACKEND_LIBUSB, &info);
    EXPECT_EQ(result.status, SCANNER_STATUS_INTERNAL);
    EXPECT_EQ(result.diagnostic.id, SCANNER_DIAGNOSTIC_UNEXPECTED_EXCEPTION);
    EXPECT_EQ(info.available, std::uint8_t{0U});
    scanner_result_free(&result);
  }

  clear_registry_state();
  {
    scanner_transport_backend_info info{};
    auto result = scanner_transport_backend_try_install(SCANNER_TRANSPORT_BACKEND_LIBUSB, &info);
    EXPECT_EQ(result.status, SCANNER_STATUS_OK);
    EXPECT_EQ(info.compiled, std::uint8_t{1U});
    EXPECT_EQ(info.installed, std::uint8_t{1U});
    EXPECT_EQ(info.available, std::uint8_t{1U});
    scanner_result_free(&result);
  }
#endif

  clear_registry_state();
}

#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB

namespace fake = fake_libusb;

constexpr std::uint16_t kTargetVendorId = 0x04B8U;
constexpr std::uint16_t kTargetProductId = 0x0139U;
constexpr std::uint8_t kSentinelByte = 0xA5U;

[[nodiscard]] auto long_product() -> std::string {
  return "Epson Perfection V30 SE long-product-" + std::string(70U, 'P');
}

[[nodiscard]] auto long_serial() -> std::string {
  return "SERIAL-long-" + std::string(70U, 'S');
}

[[nodiscard]] auto make_primary_device() -> fake::DeviceSpec {
  fake::DeviceSpec primary;
  primary.vendor_id = kTargetVendorId;
  primary.product_id = kTargetProductId;
  primary.bus_number = 3U;
  primary.address = 7U;
  primary.configuration_value = 1U;
  primary.interface_number = 0U;
  primary.bulk_in_endpoint = 0x82U;
  primary.bulk_out_endpoint = 0x01U;
  primary.product = long_product();
  primary.serial = long_serial();
  return primary;
}

void configure_open_device() {
  fake::reset();
  fake::add_device(make_primary_device());
}

void configure_matching_devices() {
  fake::reset();
  fake::add_device(make_primary_device());

  fake::DeviceSpec second;
  second.vendor_id = kTargetVendorId;
  second.product_id = kTargetProductId;
  second.bus_number = 4U;
  second.address = 9U;
  second.product = "Epson Perfection V30 SE";
  second.serial = "SERIAL-SECOND";
  fake::add_device(std::move(second));

  fake::DeviceSpec other;
  other.vendor_id = 0x1234U;
  other.product_id = 0x5678U;
  other.product = "Other device";
  other.serial = "OTHER";
  fake::add_device(std::move(other));

  fake::DeviceSpec no_bulk;
  no_bulk.vendor_id = kTargetVendorId;
  no_bulk.product_id = kTargetProductId;
  no_bulk.bus_number = 5U;
  no_bulk.address = 11U;
  no_bulk.product = "No bulk endpoints";
  no_bulk.serial = "NO-BULK";
  no_bulk.has_bulk_endpoints = false;
  fake::add_device(std::move(no_bulk));
}

void fill_sentinel(std::array<scanner_libusb_device_info, 4U>& output) {
  std::memset(output.data(), static_cast<int>(kSentinelByte), sizeof(output));
}

void expect_output_untouched(const std::array<scanner_libusb_device_info, 4U>& output) {
  std::array<scanner_libusb_device_info, 4U> expected{};
  fill_sentinel(expected);
  EXPECT_EQ(std::memcmp(output.data(), expected.data(), sizeof(output)), 0);
}

[[nodiscard]] auto has_nul_terminator(const std::span<const char> data) noexcept -> bool {
  return std::ranges::find(data, '\0') != data.end();
}

[[nodiscard]] auto bounded_string(const std::span<const char> data) -> std::string {
  const auto end = std::ranges::find(data, '\0');
  return {data.begin(), end};
}

[[nodiscard]] auto expected_truncated(const std::string& value) -> std::string {
  return value.substr(0U,
                      std::min(value.size(), static_cast<std::size_t>(SCANNER_LIBUSB_STRING_CAPACITY - 1U)));
}

void expect_enumerate_resources_clean() {
  const auto& stats = fake::statistics();
  EXPECT_EQ(stats.live_contexts, 0);
  EXPECT_EQ(stats.context_init_count, stats.context_exit_count);
  EXPECT_EQ(stats.invalid_context_exits, 0);
  EXPECT_EQ(stats.live_device_lists, 0);
  EXPECT_EQ(stats.device_list_alloc_count, stats.device_list_free_count);
  EXPECT_EQ(stats.invalid_device_list_frees, 0);
  EXPECT_EQ(stats.wrong_unref_flags, 0);
  EXPECT_EQ(stats.outstanding_device_refs, 0);
  EXPECT_EQ(stats.live_handles, 0);
  EXPECT_EQ(stats.open_count, stats.close_count);
  EXPECT_EQ(stats.invalid_handle_closes, 0);
  EXPECT_EQ(stats.live_claims, 0);
  EXPECT_EQ(stats.close_with_live_claim, 0);
  EXPECT_EQ(stats.release_without_claim, 0);
  EXPECT_EQ(stats.live_configs, 0);
  EXPECT_EQ(stats.config_alloc_count, stats.config_free_count);
  EXPECT_EQ(stats.invalid_config_frees, 0);
  EXPECT_FALSE(stats.exit_with_live_list);
  EXPECT_FALSE(stats.exit_with_live_handle);
  EXPECT_FALSE(stats.exit_with_live_claim);
  if (stats.last_list_free_event != 0U && stats.last_context_exit_event != 0U) {
    EXPECT_TRUE(stats.last_list_free_event < stats.last_context_exit_event);
  }
  if (stats.last_handle_close_event != 0U && stats.last_context_exit_event != 0U) {
    EXPECT_TRUE(stats.last_handle_close_event < stats.last_context_exit_event);
  }
  if (stats.last_config_free_event != 0U && stats.last_context_exit_event != 0U) {
    EXPECT_TRUE(stats.last_config_free_event < stats.last_context_exit_event);
  }
  if (stats.last_handle_close_event != 0U && stats.last_list_free_event != 0U) {
    EXPECT_TRUE(stats.last_handle_close_event < stats.last_list_free_event);
  }
  if (stats.last_config_free_event != 0U && stats.last_list_free_event != 0U) {
    EXPECT_TRUE(stats.last_config_free_event < stats.last_list_free_event);
  }
}

void expect_enumerate_throw_path(const fake::ThrowPoint point,
                                 const fake::ThrowMode mode,
                                 const scanner_status expected_status,
                                 const scanner_diagnostic_id expected_diagnostic) {
  fake::reset_runtime();
  fake::set_throw(point, mode);
  std::array<scanner_libusb_device_info, 4U> output{};
  fill_sentinel(output);
  std::size_t count = 99U;
  scanner_result result{};
  const bool called = call_enumerate_catching(result, [&] -> scanner_result {
    return scanner_libusb_enumerate_devices(
      kTargetVendorId, kTargetProductId, output.data(), output.size(), &count);
  });
  EXPECT_TRUE(called);
  EXPECT_EQ(result.status, expected_status);
  EXPECT_EQ(result.diagnostic.id, expected_diagnostic);
  EXPECT_EQ(count, 0U);
  expect_output_untouched(output);
  scanner_result_free(&result);
  expect_enumerate_resources_clean();
}

void test_libusb_enumerate_c_api_contract() {
  configure_matching_devices();

  expect_error_result(
    scanner_libusb_enumerate_devices(kTargetVendorId, kTargetProductId, nullptr, 0U, nullptr),
    SCANNER_STATUS_INVALID_ARGUMENT,
    SCANNER_DIAGNOSTIC_INVALID_REQUIRED_SIZE_POINTER);

  std::array<scanner_libusb_device_info, 4U> output{};
  fill_sentinel(output);
  std::size_t count = 77U;
  auto null_array = scanner_libusb_enumerate_devices(kTargetVendorId, kTargetProductId, nullptr, 1U, &count);
  EXPECT_EQ(null_array.status, SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(null_array.diagnostic.id, SCANNER_DIAGNOSTIC_NULL_POINTER);
  EXPECT_EQ(count, 0U);
  scanner_result_free(&null_array);

  fake::reset_runtime();
  count = 77U;
  auto count_query = scanner_libusb_enumerate_devices(kTargetVendorId, kTargetProductId, nullptr, 0U, &count);
  EXPECT_EQ(count_query.status, SCANNER_STATUS_OK);
  EXPECT_EQ(count, 2U);
  scanner_result_free(&count_query);
  expect_enumerate_resources_clean();

  fake::reset_runtime();
  fill_sentinel(output);
  count = 77U;
  auto too_small =
    scanner_libusb_enumerate_devices(kTargetVendorId, kTargetProductId, output.data(), 1U, &count);
  EXPECT_EQ(too_small.status, SCANNER_STATUS_BUFFER_TOO_SMALL);
  EXPECT_EQ(too_small.diagnostic.id, SCANNER_DIAGNOSTIC_OUTPUT_BUFFER_TOO_SMALL);
  EXPECT_EQ(too_small.diagnostic.payload_kind, SCANNER_DIAGNOSTIC_PAYLOAD_SIZE);
  EXPECT_EQ(too_small.diagnostic.size.expected, std::uint64_t{2U});
  EXPECT_EQ(too_small.diagnostic.size.actual, std::uint64_t{1U});
  EXPECT_EQ(count, 2U);
  expect_output_untouched(output);
  scanner_result_free(&too_small);
  expect_enumerate_resources_clean();

  fake::reset_runtime();
  fill_sentinel(output);
  count = 77U;
  auto success =
    scanner_libusb_enumerate_devices(kTargetVendorId, kTargetProductId, output.data(), output.size(), &count);
  EXPECT_EQ(success.status, SCANNER_STATUS_OK);
  EXPECT_EQ(success.diagnostic.id, SCANNER_DIAGNOSTIC_NONE);
  EXPECT_EQ(count, 2U);
  scanner_result_free(&success);

  const auto& [vendor_id,
               product_id,
               bus_number,
               address,
               configuration_value,
               interface_number,
               bulk_in_endpoint,
               bulk_out_endpoint,
               product,
               serial] = output.at(0U);
  const auto& second_output = output.at(1U);
  EXPECT_EQ(vendor_id, kTargetVendorId);
  EXPECT_EQ(product_id, kTargetProductId);
  EXPECT_EQ(bus_number, std::uint8_t{3U});
  EXPECT_EQ(address, std::uint8_t{7U});
  EXPECT_EQ(configuration_value, std::uint8_t{1U});
  EXPECT_EQ(interface_number, std::uint8_t{0U});
  EXPECT_EQ(bulk_in_endpoint, std::uint8_t{0x82U});
  EXPECT_EQ(bulk_out_endpoint, std::uint8_t{0x01U});
  EXPECT_TRUE(has_nul_terminator(std::span{product}));
  EXPECT_TRUE(has_nul_terminator(std::span{serial}));
  EXPECT_EQ(bounded_string(std::span{product}), expected_truncated(long_product()));
  EXPECT_EQ(bounded_string(std::span{serial}), expected_truncated(long_serial()));
  EXPECT_EQ(bounded_string(std::span{second_output.product}), std::string("Epson Perfection V30 SE"));
  EXPECT_EQ(bounded_string(std::span{second_output.serial}), std::string("SERIAL-SECOND"));
  EXPECT_EQ(second_output.bus_number, std::uint8_t{4U});
  EXPECT_EQ(second_output.address, std::uint8_t{9U});
  EXPECT_EQ(output.at(2U).vendor_id, std::uint16_t{0xA5A5U});
  expect_enumerate_resources_clean();

  fake::reset_runtime();
  fake::set_device_list_result(LIBUSB_ERROR_IO);
  fill_sentinel(output);
  count = 77U;
  auto list_error =
    scanner_libusb_enumerate_devices(kTargetVendorId, kTargetProductId, output.data(), output.size(), &count);
  EXPECT_EQ(list_error.status, SCANNER_STATUS_IO);
  EXPECT_EQ(list_error.diagnostic.id, SCANNER_DIAGNOSTIC_LIBUSB_DEVICE_LIST_FAILED);
  EXPECT_EQ(list_error.diagnostic.payload_kind, SCANNER_DIAGNOSTIC_PAYLOAD_LIBUSB);
  EXPECT_EQ(list_error.diagnostic.libusb.operation, SCANNER_USB_OPERATION_DEVICE_LIST);
  EXPECT_EQ(list_error.diagnostic.libusb.error_code, LIBUSB_ERROR_IO);
  EXPECT_EQ(count, 0U);
  expect_output_untouched(output);
  scanner_result_free(&list_error);
  expect_enumerate_resources_clean();

  fake::reset_runtime();
  fake::set_init_result(LIBUSB_ERROR_NOT_SUPPORTED);
  fill_sentinel(output);
  count = 77U;
  auto init_error =
    scanner_libusb_enumerate_devices(kTargetVendorId, kTargetProductId, output.data(), output.size(), &count);
  EXPECT_EQ(init_error.status, SCANNER_STATUS_IO);
  EXPECT_EQ(init_error.diagnostic.id, SCANNER_DIAGNOSTIC_LIBUSB_INIT_FAILED);
  EXPECT_EQ(init_error.diagnostic.payload_kind, SCANNER_DIAGNOSTIC_PAYLOAD_LIBUSB);
  EXPECT_EQ(init_error.diagnostic.libusb.operation, SCANNER_USB_OPERATION_INIT);
  EXPECT_EQ(init_error.diagnostic.libusb.error_code, LIBUSB_ERROR_NOT_SUPPORTED);
  EXPECT_EQ(count, 0U);
  expect_output_untouched(output);
  scanner_result_free(&init_error);
  expect_enumerate_resources_clean();

  fake::reset_runtime();
  fake::set_get_config_descriptor_result(LIBUSB_ERROR_IO);
  count = 77U;
  auto config_descriptor_error =
    scanner_libusb_enumerate_devices(kTargetVendorId, kTargetProductId, nullptr, 0U, &count);
  EXPECT_EQ(config_descriptor_error.status, SCANNER_STATUS_OK);
  EXPECT_EQ(count, 0U);
  scanner_result_free(&config_descriptor_error);
  expect_enumerate_resources_clean();

  expect_enumerate_throw_path(fake::ThrowPoint::get_device_list,
                              fake::ThrowMode::bad_alloc,
                              SCANNER_STATUS_OUT_OF_MEMORY,
                              SCANNER_DIAGNOSTIC_OUT_OF_MEMORY);
  expect_enumerate_throw_path(fake::ThrowPoint::init,
                              fake::ThrowMode::bad_alloc,
                              SCANNER_STATUS_OUT_OF_MEMORY,
                              SCANNER_DIAGNOSTIC_OUT_OF_MEMORY);
  expect_enumerate_throw_path(fake::ThrowPoint::get_device_list,
                              fake::ThrowMode::runtime_error,
                              SCANNER_STATUS_INTERNAL,
                              SCANNER_DIAGNOSTIC_UNEXPECTED_EXCEPTION);
  expect_enumerate_throw_path(fake::ThrowPoint::get_device_descriptor,
                              fake::ThrowMode::bad_alloc,
                              SCANNER_STATUS_OUT_OF_MEMORY,
                              SCANNER_DIAGNOSTIC_OUT_OF_MEMORY);
  expect_enumerate_throw_path(fake::ThrowPoint::open,
                              fake::ThrowMode::runtime_error,
                              SCANNER_STATUS_INTERNAL,
                              SCANNER_DIAGNOSTIC_UNEXPECTED_EXCEPTION);
  expect_enumerate_throw_path(fake::ThrowPoint::get_config_descriptor,
                              fake::ThrowMode::bad_alloc,
                              SCANNER_STATUS_OUT_OF_MEMORY,
                              SCANNER_DIAGNOSTIC_OUT_OF_MEMORY);
  expect_enumerate_throw_path(fake::ThrowPoint::get_config_descriptor,
                              fake::ThrowMode::runtime_error,
                              SCANNER_STATUS_INTERNAL,
                              SCANNER_DIAGNOSTIC_UNEXPECTED_EXCEPTION);
  fake::reset_runtime();
  fake::set_throw(fake::ThrowPoint::get_string_descriptor, fake::ThrowMode::bad_alloc);
  fill_sentinel(output);
  count = 77U;
  scanner_result string_bad_alloc{};
  const bool string_bad_alloc_called = call_enumerate_catching(string_bad_alloc, [&] -> scanner_result {
    return scanner_libusb_enumerate_devices(
      kTargetVendorId, kTargetProductId, output.data(), output.size(), &count);
  });
  EXPECT_TRUE(string_bad_alloc_called);
  EXPECT_EQ(fake::statistics().device_list_alloc_count, 1);
  EXPECT_EQ(fake::statistics().device_list_free_count, 1);
  EXPECT_EQ(fake::statistics().open_count, 1);
  EXPECT_EQ(fake::statistics().close_count, 1);
  EXPECT_EQ(string_bad_alloc.status, SCANNER_STATUS_OUT_OF_MEMORY);
  EXPECT_EQ(string_bad_alloc.diagnostic.id, SCANNER_DIAGNOSTIC_OUT_OF_MEMORY);
  EXPECT_EQ(count, 0U);
  expect_output_untouched(output);
  scanner_result_free(&string_bad_alloc);
  expect_enumerate_resources_clean();

  fake::reset_runtime();
  fake::set_throw(fake::ThrowPoint::get_string_descriptor, fake::ThrowMode::runtime_error);
  fill_sentinel(output);
  count = 77U;
  scanner_result string_runtime_error{};
  const bool string_runtime_called = call_enumerate_catching(string_runtime_error, [&] -> scanner_result {
    return scanner_libusb_enumerate_devices(
      kTargetVendorId, kTargetProductId, output.data(), output.size(), &count);
  });
  EXPECT_TRUE(string_runtime_called);
  EXPECT_EQ(string_runtime_error.status, SCANNER_STATUS_INTERNAL);
  EXPECT_EQ(string_runtime_error.diagnostic.id, SCANNER_DIAGNOSTIC_UNEXPECTED_EXCEPTION);
  EXPECT_EQ(count, 0U);
  expect_output_untouched(output);
  scanner_result_free(&string_runtime_error);
  expect_enumerate_resources_clean();

  bool reached_success = false;
  for (int fail_after = 0; fail_after < 128 && !reached_success; ++fail_after) {
    fake::reset_runtime();
    fill_sentinel(output);
    count = 77U;
    scanner_result result{};
    bool threw = false;
    {
      const ScopedAllocationFailure failure(fail_after);
      try {
        result = scanner_libusb_enumerate_devices(
          kTargetVendorId, kTargetProductId, output.data(), output.size(), &count);
      } catch (...) {
        threw = true;
      }
    }
    EXPECT_FALSE(threw);
    if (threw) {
      scanner_result_free(&result);
      break;
    }
    if (result.status == SCANNER_STATUS_OK) {
      EXPECT_EQ(count, 2U);
      EXPECT_EQ(output.at(0U).vendor_id, kTargetVendorId);
      EXPECT_EQ(output.at(1U).vendor_id, kTargetVendorId);
      scanner_result_free(&result);
      expect_enumerate_resources_clean();
      reached_success = true;
      break;
    }
    EXPECT_EQ(result.status, SCANNER_STATUS_OUT_OF_MEMORY);
    EXPECT_EQ(result.diagnostic.id, SCANNER_DIAGNOSTIC_OUT_OF_MEMORY);
    EXPECT_EQ(count, 0U);
    expect_output_untouched(output);
    scanner_result_free(&result);
    expect_enumerate_resources_clean();
  }
  EXPECT_TRUE(reached_success);

  fake::reset_runtime();
}

[[nodiscard]] auto open_options() -> scanner::core::TransportOpenOptions {
  scanner::core::TransportOpenOptions options;
  options.vendor_id = kTargetVendorId;
  options.product_id = kTargetProductId;
  return options;
}

void expect_open_resources_clean() {
  const auto& stats = fake::statistics();
  EXPECT_EQ(stats.live_contexts, 1);
  EXPECT_EQ(stats.invalid_context_exits, 0);
  EXPECT_EQ(stats.live_device_lists, 0);
  EXPECT_EQ(stats.device_list_alloc_count, stats.device_list_free_count);
  EXPECT_EQ(stats.invalid_device_list_frees, 0);
  EXPECT_EQ(stats.wrong_unref_flags, 0);
  EXPECT_EQ(stats.outstanding_device_refs, 0);
  EXPECT_EQ(stats.live_handles, 0);
  EXPECT_EQ(stats.open_count, stats.close_count);
  EXPECT_EQ(stats.invalid_handle_closes, 0);
  EXPECT_EQ(stats.live_claims, 0);
  EXPECT_EQ(stats.close_with_live_claim, 0);
  EXPECT_EQ(stats.release_without_claim, 0);
  EXPECT_EQ(stats.live_configs, 0);
  EXPECT_EQ(stats.config_alloc_count, stats.config_free_count);
  EXPECT_EQ(stats.invalid_config_frees, 0);
  EXPECT_FALSE(stats.exit_with_live_list);
  EXPECT_FALSE(stats.exit_with_live_handle);
  EXPECT_FALSE(stats.exit_with_live_claim);
}

void expect_open_device_error_payload(const scanner::core::Result<scanner::core::UsbDeviceInfo>& result,
                                      const scanner_usb_operation expected_operation,
                                      const std::int32_t expected_error) {
  EXPECT_FALSE(result.has_value());
  if (result) {
    return;
  }
  EXPECT_EQ(result.error().status, SCANNER_STATUS_DEVICE_MISMATCH);
  EXPECT_EQ(result.error().id, SCANNER_DIAGNOSTIC_USB_NO_MATCHING_DEVICE);
  const auto* const usb_device = std::get_if<scanner::core::UsbDevicePayload>(&result.error().payload);
  EXPECT_TRUE(usb_device != nullptr);
  if (usb_device != nullptr) {
    EXPECT_EQ(usb_device->expected_vendor_id, kTargetVendorId);
    EXPECT_EQ(usb_device->expected_product_id, kTargetProductId);
    EXPECT_EQ(usb_device->actual_vendor_id, std::uint16_t{0U});
    EXPECT_EQ(usb_device->actual_product_id, std::uint16_t{0U});
    EXPECT_EQ(usb_device->last_operation, expected_operation);
    EXPECT_EQ(usb_device->last_error_code, expected_error);
  }
}

void expect_opened_device_info(const scanner::core::UsbDeviceInfo& info) {
  EXPECT_EQ(info.vendor_id, kTargetVendorId);
  EXPECT_EQ(info.product_id, kTargetProductId);
  EXPECT_EQ(info.bus_number, std::uint8_t{3U});
  EXPECT_EQ(info.address, std::uint8_t{7U});
  EXPECT_EQ(info.configuration_value, std::uint8_t{1U});
  EXPECT_EQ(info.interface_number, std::uint8_t{0U});
  EXPECT_EQ(info.bulk_in_endpoint, std::uint8_t{0x82U});
  EXPECT_EQ(info.bulk_out_endpoint, std::uint8_t{0x01U});
  EXPECT_EQ(info.product, long_product());
  EXPECT_EQ(info.serial, long_serial());
}

void test_open_normal_errors_and_state(scanner::transport::LibUsbTransport& transport,
                                       const scanner::core::TransportOpenOptions& options) {
  fake::set_device_list_result(LIBUSB_ERROR_IO);
  const auto list_error = transport.open(options);
  EXPECT_FALSE(list_error.has_value());
  if (!list_error) {
    EXPECT_EQ(list_error.error().status, SCANNER_STATUS_IO);
    EXPECT_EQ(list_error.error().id, SCANNER_DIAGNOSTIC_LIBUSB_DEVICE_LIST_FAILED);
    const auto* const payload = std::get_if<scanner::core::LibusbPayload>(&list_error.error().payload);
    EXPECT_TRUE(payload != nullptr);
    if (payload != nullptr) {
      EXPECT_EQ(payload->operation, SCANNER_USB_OPERATION_DEVICE_LIST);
      EXPECT_EQ(payload->error_code, LIBUSB_ERROR_IO);
    }
  }
  expect_open_resources_clean();
  EXPECT_OK(transport.close());

  fake::clear_overrides();
  fake::set_open_result(LIBUSB_ERROR_ACCESS);
  const auto open_error = transport.open(options);
  expect_open_device_error_payload(open_error, SCANNER_USB_OPERATION_OPEN, LIBUSB_ERROR_ACCESS);
  expect_open_resources_clean();
  EXPECT_OK(transport.close());

  fake::clear_overrides();
  fake::set_claim_interface_result(LIBUSB_ERROR_BUSY);
  const auto claim_error = transport.open(options);
  expect_open_device_error_payload(claim_error, SCANNER_USB_OPERATION_OPEN, LIBUSB_ERROR_BUSY);
  expect_open_resources_clean();
  EXPECT_OK(transport.close());

  fake::clear_overrides();
  fake::set_get_config_descriptor_result(LIBUSB_ERROR_IO);
  const auto descriptor_error = transport.open(options);
  expect_open_device_error_payload(descriptor_error, SCANNER_USB_OPERATION_DESCRIPTOR, 0);
  expect_open_resources_clean();
  EXPECT_OK(transport.close());

  fake::clear_overrides();
  fake::set_active_configuration(0);
  fake::set_set_configuration_result(LIBUSB_ERROR_PIPE);
  const auto config_error = transport.open(options);
  expect_open_device_error_payload(config_error, SCANNER_USB_OPERATION_OPEN, LIBUSB_ERROR_PIPE);
  expect_open_resources_clean();
  EXPECT_OK(transport.close());

  fake::clear_overrides();
  fake::set_active_configuration(0);
  const auto opened = transport.open(options);
  const auto allocations_after_open = allocation_count();
  EXPECT_TRUE(opened.has_value());
  if (opened) {
    expect_opened_device_info(*opened);
  }
  const auto& opened_stats = fake::statistics();
  EXPECT_EQ(opened_stats.live_device_lists, 0);
  EXPECT_EQ(opened_stats.live_handles, 1);
  EXPECT_EQ(opened_stats.live_claims, 1);
  EXPECT_EQ(opened_stats.live_configs, 0);
  if (opened_stats.claim_count > 0) {
    EXPECT_EQ(allocations_after_open, opened_stats.allocation_count_at_claim);
  }
  EXPECT_TRUE(opened_stats.last_claim_event != 0U);

  const int open_count_before_second = opened_stats.open_count;
  const auto already_open = transport.open(options);
  EXPECT_FALSE(already_open.has_value());
  if (!already_open) {
    EXPECT_EQ(already_open.error().status, SCANNER_STATUS_INVALID_ARGUMENT);
    EXPECT_EQ(already_open.error().id, SCANNER_DIAGNOSTIC_USB_TRANSPORT_ALREADY_OPEN);
  }
  EXPECT_EQ(fake::statistics().open_count, open_count_before_second);

  EXPECT_OK(transport.close());
  expect_open_resources_clean();
  EXPECT_TRUE(fake::statistics().last_claim_event < fake::statistics().last_handle_close_event);
  const int release_count_after_close = fake::statistics().release_count;
  const int close_count_after_close = fake::statistics().close_count;
  EXPECT_OK(transport.close());
  EXPECT_EQ(fake::statistics().release_count, release_count_after_close);
  EXPECT_EQ(fake::statistics().close_count, close_count_after_close);
  expect_open_resources_clean();

  fake::clear_overrides();
  const auto reopened = transport.open(options);
  EXPECT_TRUE(reopened.has_value());
  EXPECT_OK(transport.close());
  expect_open_resources_clean();
}

void test_open_exception_paths(scanner::transport::LibUsbTransport& transport,
                               const scanner::core::TransportOpenOptions& options) {
  fake::clear_overrides();
  fake::set_throw(fake::ThrowPoint::get_device_list, fake::ThrowMode::bad_alloc);
  EXPECT_TRUE(call_throws_exception<std::bad_alloc>(
    [&] -> scanner::core::Result<scanner::core::UsbDeviceInfo> { return transport.open(options); }));
  expect_open_resources_clean();
  EXPECT_OK(transport.close());

  fake::clear_overrides();
  fake::set_throw(fake::ThrowPoint::get_string_descriptor, fake::ThrowMode::bad_alloc);
  EXPECT_TRUE(call_throws_exception<std::bad_alloc>(
    [&] -> scanner::core::Result<scanner::core::UsbDeviceInfo> { return transport.open(options); }));
  expect_open_resources_clean();
  EXPECT_OK(transport.close());

  fake::clear_overrides();
  fake::set_throw(fake::ThrowPoint::get_string_descriptor, fake::ThrowMode::runtime_error);
  EXPECT_TRUE(call_throws_exception<std::runtime_error>(
    [&] -> scanner::core::Result<scanner::core::UsbDeviceInfo> { return transport.open(options); }));
  expect_open_resources_clean();
  EXPECT_OK(transport.close());

  fake::clear_overrides();
  fake::set_throw(fake::ThrowPoint::claim_interface, fake::ThrowMode::runtime_error);
  EXPECT_TRUE(call_throws_exception<std::runtime_error>(
    [&] -> scanner::core::Result<scanner::core::UsbDeviceInfo> { return transport.open(options); }));
  expect_open_resources_clean();
  EXPECT_OK(transport.close());

  fake::clear_overrides();
  fake::set_active_configuration(0);
  fake::set_throw(fake::ThrowPoint::set_configuration, fake::ThrowMode::bad_alloc);
  EXPECT_TRUE(call_throws_exception<std::bad_alloc>(
    [&] -> scanner::core::Result<scanner::core::UsbDeviceInfo> { return transport.open(options); }));
  expect_open_resources_clean();
  EXPECT_OK(transport.close());

  fake::clear_overrides();
  fake::set_throw(fake::ThrowPoint::get_config_descriptor, fake::ThrowMode::bad_alloc);
  EXPECT_TRUE(call_throws_exception<std::bad_alloc>(
    [&] -> scanner::core::Result<scanner::core::UsbDeviceInfo> { return transport.open(options); }));
  expect_open_resources_clean();
  EXPECT_OK(transport.close());

  fake::clear_overrides();
  fake::set_throw(fake::ThrowPoint::get_configuration, fake::ThrowMode::runtime_error);
  EXPECT_TRUE(call_throws_exception<std::runtime_error>(
    [&] -> scanner::core::Result<scanner::core::UsbDeviceInfo> { return transport.open(options); }));
  expect_open_resources_clean();
  EXPECT_OK(transport.close());

  fake::clear_overrides();
  fake::set_throw(fake::ThrowPoint::get_device_descriptor, fake::ThrowMode::bad_alloc);
  EXPECT_TRUE(call_throws_exception<std::bad_alloc>(
    [&] -> scanner::core::Result<scanner::core::UsbDeviceInfo> { return transport.open(options); }));
  expect_open_resources_clean();
  EXPECT_OK(transport.close());

  fake::clear_overrides();
  fake::set_throw(fake::ThrowPoint::open, fake::ThrowMode::runtime_error);
  EXPECT_TRUE(call_throws_exception<std::runtime_error>(
    [&] -> scanner::core::Result<scanner::core::UsbDeviceInfo> { return transport.open(options); }));
  expect_open_resources_clean();
  EXPECT_OK(transport.close());
}

struct OpenAttempt {
  scanner::core::Result<scanner::core::UsbDeviceInfo> result{
    std::unexpected(scanner::core::make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_NONE))};
  bool threw_bad_alloc{false};
  bool threw_other{false};
  std::size_t allocations_after_call{0};
  int claims_before{0};
};

[[nodiscard]] auto attempt_open_with_allocation_failure(scanner::transport::LibUsbTransport& transport,
                                                        const scanner::core::TransportOpenOptions& options,
                                                        const int fail_after) -> OpenAttempt {
  OpenAttempt attempt;
  attempt.claims_before = fake::statistics().claim_count;
  {
    const ScopedAllocationFailure failure(fail_after);
    try {
      attempt.result = transport.open(options);
    } catch (const std::bad_alloc&) {
      attempt.threw_bad_alloc = true;
    } catch (...) {
      attempt.threw_other = true;
    }
  }
  attempt.allocations_after_call = allocation_count();
  return attempt;
}

void test_open_allocation_failures(scanner::transport::LibUsbTransport& transport,
                                   const scanner::core::TransportOpenOptions& options) {
  bool reached_open_success = false;
  for (int fail_after = 0; fail_after < 128 && !reached_open_success; ++fail_after) {
    EXPECT_OK(transport.close());
    fake::clear_overrides();
    const auto [result, threw_bad_alloc, threw_other, allocations_after_call, claims_before] =
      attempt_open_with_allocation_failure(transport, options, fail_after);
    EXPECT_FALSE(threw_other);
    if (threw_other) {
      break;
    }
    if (threw_bad_alloc) {
      EXPECT_FALSE(result.has_value());
      expect_open_resources_clean();
      EXPECT_OK(transport.close());
      const auto retry = transport.open(options);
      EXPECT_TRUE(retry.has_value());
      EXPECT_OK(transport.close());
      expect_open_resources_clean();
      continue;
    }
    if (result.has_value()) {
      const auto& stats = fake::statistics();
      EXPECT_EQ(stats.live_handles, 1);
      EXPECT_EQ(stats.live_claims, 1);
      EXPECT_EQ(stats.live_device_lists, 0);
      EXPECT_TRUE(stats.claim_count > claims_before);
      if (stats.claim_count > claims_before) {
        EXPECT_EQ(allocations_after_call, stats.allocation_count_at_claim);
      }
      EXPECT_OK(transport.close());
      expect_open_resources_clean();
      reached_open_success = true;
      break;
    }
    EXPECT_TRUE(result.has_value());
    break;
  }
  EXPECT_TRUE(reached_open_success);
  EXPECT_OK(transport.close());
}

void test_libusb_transport_open_exception_safety() {
  configure_open_device();

  {
    const auto options = open_options();
    scanner::transport::LibUsbTransport transport;
    EXPECT_EQ(fake::statistics().live_contexts, 1);
    test_open_normal_errors_and_state(transport, options);
    test_open_exception_paths(transport, options);
    test_open_allocation_failures(transport, options);
  }

  const auto& final_stats = fake::statistics();
  EXPECT_EQ(final_stats.live_contexts, 0);
  EXPECT_EQ(final_stats.context_init_count, final_stats.context_exit_count);
  EXPECT_EQ(final_stats.live_handles, 0);
  EXPECT_EQ(final_stats.live_claims, 0);
  EXPECT_EQ(final_stats.live_device_lists, 0);
  EXPECT_EQ(final_stats.device_list_alloc_count, final_stats.device_list_free_count);
  EXPECT_EQ(final_stats.live_configs, 0);
  EXPECT_EQ(final_stats.config_alloc_count, final_stats.config_free_count);
  EXPECT_FALSE(final_stats.exit_with_live_list);
  EXPECT_FALSE(final_stats.exit_with_live_handle);
  EXPECT_FALSE(final_stats.exit_with_live_claim);
  if (final_stats.last_list_free_event != 0U && final_stats.last_context_exit_event != 0U) {
    EXPECT_TRUE(final_stats.last_list_free_event < final_stats.last_context_exit_event);
  }
}

#endif

} // namespace

auto main() -> int {
  try {
    test_transport_install_c_api_and_registry_exceptions();
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
    test_libusb_enumerate_c_api_contract();
    test_libusb_transport_open_exception_safety();
#endif
    if (test_counters().failures == 0) {
      std::println("scanner_transport_exception_tests: all {} checks passed", test_counters().checks);
      return 0;
    }
    std::println(stderr,
                 "scanner_transport_exception_tests: {} of {} checks failed",
                 test_counters().failures,
                 test_counters().checks);
    return 1;
  } catch (const std::exception& error) {
    return report_fatal("scanner_transport_exception_tests: fatal exception", error.what());
  } catch (...) {
    return report_fatal("scanner_transport_exception_tests", "fatal unknown exception");
  }
}
