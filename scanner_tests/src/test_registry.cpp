#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "test_cases.hpp"
#include "test_support.hpp"

#include "scanner/core/backend_registry.hpp"
#include "scanner/transport/registry_c_api.h"

#include <cstdint>

using namespace scanner_test;

void test_transport_registry_contract() {
  scanner::core::register_transport_factory(SCANNER_TRANSPORT_BACKEND_MOCK, {});
  scanner::core::register_transport_factory(SCANNER_TRANSPORT_BACKEND_LIBUSB, {});

  scanner_transport_backend_info info{
    .compiled = 1U,
    .installed = 1U,
    .available = 1U,
    .reserved = 1U,
  };
  auto null_query = scanner_transport_backend_get_info(SCANNER_TRANSPORT_BACKEND_MOCK, nullptr);
  EXPECT_EQ(null_query.status, SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(null_query.diagnostic.id, SCANNER_DIAGNOSTIC_NULL_POINTER);
  scanner_result_free(&null_query);

  auto query = scanner_transport_backend_get_info(SCANNER_TRANSPORT_BACKEND_MOCK, &info);
  EXPECT_EQ(query.status, SCANNER_STATUS_OK);
  EXPECT_EQ(info.compiled, SCANNER_ENABLE_MOCK ? std::uint8_t{1U} : std::uint8_t{0U});
  EXPECT_EQ(info.installed, std::uint8_t{0U});
  EXPECT_EQ(info.available, std::uint8_t{0U});
  scanner_result_free(&query);

  auto install = scanner_transport_backend_try_install(SCANNER_TRANSPORT_BACKEND_MOCK, &info);
  if constexpr (SCANNER_ENABLE_MOCK) {
    EXPECT_EQ(install.status, SCANNER_STATUS_OK);
    EXPECT_EQ(info.compiled, std::uint8_t{1U});
    EXPECT_EQ(info.installed, std::uint8_t{1U});
    EXPECT_EQ(info.available, std::uint8_t{1U});
    scanner_result_free(&install);
    auto repeat = scanner_transport_backend_try_install(SCANNER_TRANSPORT_BACKEND_MOCK, &info);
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

  auto libusb_query = scanner_transport_backend_get_info(SCANNER_TRANSPORT_BACKEND_LIBUSB, &info);
  EXPECT_EQ(libusb_query.status, SCANNER_STATUS_OK);
  EXPECT_EQ(info.compiled, SCANNER_HAVE_LIBUSB ? std::uint8_t{1U} : std::uint8_t{0U});
  EXPECT_EQ(info.installed, std::uint8_t{0U});
  EXPECT_EQ(info.available, std::uint8_t{0U});
  scanner_result_free(&libusb_query);

  auto libusb_install = scanner_transport_backend_try_install(SCANNER_TRANSPORT_BACKEND_LIBUSB, &info);
  if constexpr (SCANNER_HAVE_LIBUSB) {
    EXPECT_EQ(libusb_install.status, SCANNER_STATUS_OK);
    EXPECT_EQ(info.available, std::uint8_t{1U});
  } else {
    EXPECT_EQ(libusb_install.status, SCANNER_STATUS_NOT_SUPPORTED);
    EXPECT_EQ(info.available, std::uint8_t{0U});
  }
  scanner_result_free(&libusb_install);
}
