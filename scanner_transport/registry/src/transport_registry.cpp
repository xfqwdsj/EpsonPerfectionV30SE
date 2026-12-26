#include "scanner/transport/registry.hpp"
#include "scanner/transport/registry_c_api.h"

#include "scanner/core/backend_registry.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/transport.hpp"
#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"

#if SCANNER_TRANSPORT_HAVE_MOCK
#include "scanner/transport/mock_c_api.h"
#endif
#if SCANNER_TRANSPORT_HAVE_LIBUSB
#include "scanner/transport/libusb_c_api.h"
#endif

#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>

namespace {

template <typename Enum>
[[nodiscard]] auto raw_enum_storage(const Enum value) noexcept -> std::underlying_type_t<Enum> {
  static_assert(std::is_trivially_copyable_v<Enum>);
  std::underlying_type_t<Enum> raw{};
  std::memcpy(&raw, &value, sizeof(value));
  return raw;
}

[[nodiscard]] auto decode_backend(const scanner_transport_backend backend) noexcept
  -> std::optional<scanner_transport_backend> {
  switch (raw_enum_storage(backend)) {
  case std::to_underlying(SCANNER_TRANSPORT_BACKEND_MOCK):
    return SCANNER_TRANSPORT_BACKEND_MOCK;
  case std::to_underlying(SCANNER_TRANSPORT_BACKEND_LIBUSB):
    return SCANNER_TRANSPORT_BACKEND_LIBUSB;
  default:
    return std::nullopt;
  }
}

[[nodiscard]] auto invalid_backend_result(const scanner_transport_backend backend) noexcept
  -> scanner_result {
  return scanner::core::make_c_result(
    scanner::core::make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                    SCANNER_DIAGNOSTIC_INVALID_BACKEND_KIND,
                                    static_cast<double>(raw_enum_storage(backend)),
                                    0.0,
                                    1.0,
                                    true));
}

[[nodiscard]] auto compiled_in_registry(const scanner_transport_backend backend) noexcept -> bool {
  if (backend == SCANNER_TRANSPORT_BACKEND_MOCK) {
    return SCANNER_TRANSPORT_HAVE_MOCK != 0;
  }
  if (backend == SCANNER_TRANSPORT_BACKEND_LIBUSB) {
    return SCANNER_TRANSPORT_HAVE_LIBUSB != 0;
  }
  return false;
}

[[nodiscard]] auto fill_backend_info(const scanner_transport_backend backend) noexcept
  -> scanner_transport_backend_info {
  const bool installed = static_cast<bool>(scanner::core::registered_transport_factory(backend));
  return scanner_transport_backend_info{
    .compiled = static_cast<std::uint8_t>((compiled_in_registry(backend) || installed) ? 1U : 0U),
    .installed = static_cast<std::uint8_t>(installed ? 1U : 0U),
    .available = static_cast<std::uint8_t>(installed ? 1U : 0U),
    .reserved = 0U,
  };
}

[[nodiscard]] auto install_backend(const scanner_transport_backend backend) noexcept -> int {
  switch (backend) {
  case SCANNER_TRANSPORT_BACKEND_MOCK:
#if SCANNER_TRANSPORT_HAVE_MOCK
    return scanner_mock_install_transport_backend();
#else
    return 1;
#endif
  case SCANNER_TRANSPORT_BACKEND_LIBUSB:
#if SCANNER_TRANSPORT_HAVE_LIBUSB
    return scanner_libusb_install_transport_backend();
#else
    return 1;
#endif
  }
  return 1;
}

} // namespace

extern "C" auto scanner_transport_backend_try_install(const scanner_transport_backend backend,
                                                      scanner_transport_backend_info* const out_info)
  -> scanner_result {
  if (out_info == nullptr) {
    return scanner::core::make_c_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_NULL_POINTER);
  }
  *out_info = {};
  const auto decoded = decode_backend(backend);
  if (!decoded) {
    return invalid_backend_result(backend);
  }

  if (compiled_in_registry(*decoded) && install_backend(*decoded) != 0) {
    *out_info = fill_backend_info(*decoded);
    return scanner::core::make_c_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_BACKEND_FACTORY_MISSING);
  }

  *out_info = fill_backend_info(*decoded);
  if (out_info->available == 0U) {
    return scanner::core::make_c_error(SCANNER_STATUS_NOT_SUPPORTED,
                                       SCANNER_DIAGNOSTIC_BACKEND_FACTORY_MISSING);
  }
  return scanner::core::make_c_success();
}

extern "C" auto scanner_transport_backend_get_info(const scanner_transport_backend backend,
                                                   scanner_transport_backend_info* const out_info)
  -> scanner_result {
  if (out_info == nullptr) {
    return scanner::core::make_c_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_NULL_POINTER);
  }
  *out_info = {};
  const auto decoded = decode_backend(backend);
  if (!decoded) {
    return invalid_backend_result(backend);
  }
  *out_info = fill_backend_info(*decoded);
  return scanner::core::make_c_success();
}

namespace scanner::transport {

auto create_transport(const scanner_transport_backend backend) -> std::shared_ptr<core::Transport> {
  const auto decoded = decode_backend(backend);
  if (!decoded) {
    return nullptr;
  }
  const auto factory = core::registered_transport_factory(*decoded);
  return factory ? factory() : nullptr;
}

} // namespace scanner::transport
