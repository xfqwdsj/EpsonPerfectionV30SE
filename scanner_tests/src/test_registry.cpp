#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "scanner/scanner_transport_support.h"
#include "test_cases.hpp"
#include "test_support.hpp"

#include "scanner/core/backend_registry.hpp"
#include "scanner/core/transport.hpp"
#include "scanner/core/transport_backend_support.hpp"
#include "scanner/transport/registry_c_api.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <new>
#include <span>
#include <stdexcept>
#include <type_traits>

using namespace scanner_test;

namespace {

constexpr std::uint32_t kUnsupportedPlatformBackendId =
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
  1U;
#else
  2U;
#endif

#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
constexpr std::array<std::int64_t, 2U> kExpectedAllowedBackendIds{0, 2};
#else
constexpr std::array<std::int64_t, 2U> kExpectedAllowedBackendIds{0, 1};
#endif

static_assert(std::is_same_v<std::underlying_type_t<scanner_transport_backend>, std::uint32_t>);
static_assert(sizeof(scanner_transport_backend) == sizeof(std::uint32_t));
static_assert(scanner::core::kSupportedTransportBackends.size() == 2U);
static_assert(scanner::core::supported_transport_backend_index(SCANNER_TRANSPORT_BACKEND_MOCK) == 0U);
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
static_assert(scanner::core::supported_transport_backend_index(SCANNER_TRANSPORT_BACKEND_LIBUSB) == 1U);
#else
static_assert(!scanner::core::supported_transport_backend_index_by_id(1U).has_value());
#endif
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
static_assert(scanner::core::supported_transport_backend_index(SCANNER_TRANSPORT_BACKEND_USBSCAN) == 1U);
#else
static_assert(!scanner::core::supported_transport_backend_index_by_id(2U).has_value());
#endif

[[nodiscard]] constexpr auto unsupported_platform_backend() noexcept -> scanner_transport_backend {
  return static_cast<scanner_transport_backend>(kUnsupportedPlatformBackendId);
}

void expect_allowed_backend_payload(const scanner_result& result, const std::int64_t expected_value) {
  EXPECT_EQ(result.diagnostic.payload_kind, SCANNER_DIAGNOSTIC_PAYLOAD_ALLOWED_VALUES);
  EXPECT_EQ(result.diagnostic.allowed_values.value, expected_value);
  EXPECT_EQ(result.diagnostic.allowed_values.count, kExpectedAllowedBackendIds.size());
  EXPECT_TRUE(result.diagnostic.allowed_values.values != nullptr);
  if (result.diagnostic.allowed_values.values != nullptr) {
    const std::span actual{result.diagnostic.allowed_values.values, result.diagnostic.allowed_values.count};
    EXPECT_TRUE(std::ranges::equal(actual, kExpectedAllowedBackendIds));
  }
}

class ThrowingCopyFactory {
public:
  explicit ThrowingCopyFactory(const scanner_status status) noexcept : status_(status) {}

  ThrowingCopyFactory(const ThrowingCopyFactory& other) : status_(other.status_) {
    if (status_ == SCANNER_STATUS_OUT_OF_MEMORY) {
      throw std::bad_alloc{};
    }
    throw std::runtime_error("factory copy failed");
  }

  ThrowingCopyFactory(ThrowingCopyFactory&&) noexcept = default;
  auto operator=(const ThrowingCopyFactory&) -> ThrowingCopyFactory& = default;
  auto operator=(ThrowingCopyFactory&&) noexcept -> ThrowingCopyFactory& = default;
  ~ThrowingCopyFactory() = default;

  [[nodiscard]] auto operator()() const noexcept -> std::shared_ptr<scanner::core::Transport> {
    return nullptr;
  }

private:
  scanner_status status_;
};

void expect_registry_exception(const scanner_status status, const scanner_diagnostic_id diagnostic) {
  scanner::core::register_transport_factory(SCANNER_TRANSPORT_BACKEND_MOCK, ThrowingCopyFactory{status});
  scanner_transport_backend_info info{.compiled = 1U, .installed = 1U, .available = 1U, .reserved = 1U};
  auto result = scanner_transport_backend_get_info(SCANNER_TRANSPORT_BACKEND_MOCK, &info);
  EXPECT_EQ(result.status, status);
  EXPECT_EQ(result.diagnostic.id, diagnostic);
  EXPECT_EQ(info.compiled, std::uint8_t{0U});
  EXPECT_EQ(info.installed, std::uint8_t{0U});
  EXPECT_EQ(info.available, std::uint8_t{0U});
  EXPECT_EQ(info.reserved, std::uint8_t{0U});
  scanner_result_free(&result);

#if !SCANNER_HAVE_MOCK
  // Without a compiled mock, try_install queries the externally registered factory.
  info = {.compiled = 1U, .installed = 1U, .available = 1U, .reserved = 1U};
  result = scanner_transport_backend_try_install(SCANNER_TRANSPORT_BACKEND_MOCK, &info);
  EXPECT_EQ(result.status, status);
  EXPECT_EQ(result.diagnostic.id, diagnostic);
  EXPECT_EQ(info.compiled, std::uint8_t{0U});
  EXPECT_EQ(info.installed, std::uint8_t{0U});
  EXPECT_EQ(info.available, std::uint8_t{0U});
  EXPECT_EQ(info.reserved, std::uint8_t{0U});
  scanner_result_free(&result);
#endif
  scanner::core::register_transport_factory(SCANNER_TRANSPORT_BACKEND_MOCK, {});
}

void expect_backend_contract(const scanner_transport_backend backend, const bool compiled) {
  scanner_transport_backend_info info{
    .compiled = 1U,
    .installed = 1U,
    .available = 1U,
    .reserved = 1U,
  };
  auto query = scanner_transport_backend_get_info(backend, &info);
  EXPECT_EQ(query.status, SCANNER_STATUS_OK);
  EXPECT_EQ(info.compiled, compiled ? std::uint8_t{1U} : std::uint8_t{0U});
  EXPECT_EQ(info.installed, std::uint8_t{0U});
  EXPECT_EQ(info.available, std::uint8_t{0U});
  scanner_result_free(&query);

  auto install = scanner_transport_backend_try_install(backend, &info);
  if (compiled) {
    EXPECT_EQ(install.status, SCANNER_STATUS_OK);
    EXPECT_EQ(info.available, std::uint8_t{1U});
    scanner_result_free(&install);
    auto repeat = scanner_transport_backend_try_install(backend, &info);
    EXPECT_EQ(repeat.status, SCANNER_STATUS_OK);
    EXPECT_EQ(info.available, std::uint8_t{1U});
    scanner_result_free(&repeat);
  } else {
    EXPECT_EQ(install.status, SCANNER_STATUS_NOT_SUPPORTED);
    EXPECT_EQ(install.diagnostic.id, SCANNER_DIAGNOSTIC_BACKEND_FACTORY_MISSING);
    EXPECT_EQ(info.compiled, std::uint8_t{0U});
    EXPECT_EQ(info.installed, std::uint8_t{0U});
    EXPECT_EQ(info.available, std::uint8_t{0U});
    scanner_result_free(&install);
  }
}

} // namespace

void test_transport_registry_contract() {
  scanner::core::register_transport_factory(SCANNER_TRANSPORT_BACKEND_MOCK, {});
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  scanner::core::register_transport_factory(SCANNER_TRANSPORT_BACKEND_LIBUSB, {});
#endif
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
  scanner::core::register_transport_factory(SCANNER_TRANSPORT_BACKEND_USBSCAN, {});
#endif

  scanner::core::register_transport_factory(
    unsupported_platform_backend(), [] -> std::shared_ptr<scanner::core::Transport> { return nullptr; });
  EXPECT_FALSE(
    static_cast<bool>(scanner::core::registered_transport_factory(unsupported_platform_backend())));

  scanner_transport_backend_info unsupported_info{
    .compiled = 1U,
    .installed = 1U,
    .available = 1U,
    .reserved = 1U,
  };
  auto unsupported_query =
    scanner_transport_backend_get_info(unsupported_platform_backend(), &unsupported_info);
  EXPECT_EQ(unsupported_query.status, SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(unsupported_query.diagnostic.id, SCANNER_DIAGNOSTIC_INVALID_BACKEND_KIND);
  expect_allowed_backend_payload(unsupported_query, static_cast<std::int64_t>(kUnsupportedPlatformBackendId));
  EXPECT_EQ(unsupported_info.compiled, std::uint8_t{0U});
  EXPECT_EQ(unsupported_info.installed, std::uint8_t{0U});
  EXPECT_EQ(unsupported_info.available, std::uint8_t{0U});
  scanner_result_free(&unsupported_query);

  auto unsupported_install =
    scanner_transport_backend_try_install(unsupported_platform_backend(), &unsupported_info);
  EXPECT_EQ(unsupported_install.status, SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(unsupported_install.diagnostic.id, SCANNER_DIAGNOSTIC_INVALID_BACKEND_KIND);
  expect_allowed_backend_payload(unsupported_install,
                                 static_cast<std::int64_t>(kUnsupportedPlatformBackendId));
  EXPECT_EQ(unsupported_info.available, std::uint8_t{0U});
  scanner_result_free(&unsupported_install);

  // Registry diagnostics preserve the raw 32-bit enum storage as an unsigned value before promotion.
  constexpr std::uint32_t kRawUint32Max = 0xFFFFFFFFU;
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) -- Intentional raw ABI storage probe.
  // ReSharper disable once CppVariableCanBeMadeConstexpr
  const auto raw_uint32_backend = static_cast<scanner_transport_backend>(kRawUint32Max);
  auto raw_uint32_result = scanner_transport_backend_get_info(raw_uint32_backend, &unsupported_info);
  EXPECT_EQ(raw_uint32_result.status, SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(raw_uint32_result.diagnostic.id, SCANNER_DIAGNOSTIC_INVALID_BACKEND_KIND);
  expect_allowed_backend_payload(raw_uint32_result, static_cast<std::int64_t>(kRawUint32Max));
  scanner_result_free(&raw_uint32_result);

  auto null_query = scanner_transport_backend_get_info(SCANNER_TRANSPORT_BACKEND_MOCK, nullptr);
  EXPECT_EQ(null_query.status, SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(null_query.diagnostic.id, SCANNER_DIAGNOSTIC_NULL_POINTER);
  scanner_result_free(&null_query);

  expect_registry_exception(SCANNER_STATUS_OUT_OF_MEMORY, SCANNER_DIAGNOSTIC_OUT_OF_MEMORY);
  expect_registry_exception(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_UNEXPECTED_EXCEPTION);

  expect_backend_contract(SCANNER_TRANSPORT_BACKEND_MOCK, SCANNER_HAVE_MOCK != 0);
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  expect_backend_contract(SCANNER_TRANSPORT_BACKEND_LIBUSB, SCANNER_HAVE_LIBUSB != 0);
#endif
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
  expect_backend_contract(SCANNER_TRANSPORT_BACKEND_USBSCAN, SCANNER_HAVE_USBSCAN != 0);
#endif
}
