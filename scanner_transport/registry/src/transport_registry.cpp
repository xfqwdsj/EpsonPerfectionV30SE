#include "scanner/transport/registry.hpp"
#include "scanner/transport/registry_c_api.h"

#include "scanner/core/backend_registry.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/transport.hpp"
#include "scanner/core/transport_backend_support.hpp"
#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "scanner/scanner_transport_support.h"

#if SCANNER_HAVE_MOCK
#include "scanner/transport/mock_c_api.h"
#endif
#if SCANNER_HAVE_LIBUSB
#include "scanner/transport/libusb_c_api.h"
#endif
#if SCANNER_HAVE_USBSCAN
#include "scanner/transport/usbscan_c_api.h"
#endif

#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>

namespace {

template <typename Fn> [[nodiscard]] auto guarded_registry_c_api(Fn&& fn) noexcept -> scanner_result {
  try {
    return std::forward<Fn>(fn)();
  } catch (const std::bad_alloc&) {
    return scanner::core::make_c_error(SCANNER_STATUS_OUT_OF_MEMORY, SCANNER_DIAGNOSTIC_OUT_OF_MEMORY);
  } catch (...) {
    return scanner::core::make_c_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_UNEXPECTED_EXCEPTION);
  }
}

template <typename Enum>
[[nodiscard]] auto raw_enum_storage(const Enum value) noexcept -> std::underlying_type_t<Enum> {
  static_assert(std::is_trivially_copyable_v<Enum>);
  std::underlying_type_t<Enum> raw{};
  std::memcpy(&raw, &value, sizeof(value));
  return raw;
}

[[nodiscard]] auto decode_backend(const scanner_transport_backend backend) noexcept
  -> std::optional<scanner_transport_backend> {
  const auto raw = raw_enum_storage(backend);
  if (!scanner::core::is_supported_transport_backend_id(static_cast<std::uint32_t>(raw))) {
    return std::nullopt;
  }
  return static_cast<scanner_transport_backend>(raw);
}

[[nodiscard]] auto invalid_backend_result(const scanner_transport_backend backend) noexcept
  -> scanner_result {
  const auto raw = static_cast<std::uint32_t>(raw_enum_storage(backend));
  return scanner::core::make_c_result(
    scanner::core::make_allowed_values_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                             SCANNER_DIAGNOSTIC_INVALID_BACKEND_KIND,
                                             static_cast<std::int64_t>(raw),
                                             scanner::core::supported_transport_backend_ids()));
}

[[nodiscard]] auto compiled_in_registry(const scanner_transport_backend backend) noexcept -> bool {
  if (backend == SCANNER_TRANSPORT_BACKEND_MOCK) {
    return SCANNER_HAVE_MOCK != 0;
  }
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  if (backend == SCANNER_TRANSPORT_BACKEND_LIBUSB) {
    return SCANNER_HAVE_LIBUSB != 0;
  }
#endif
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
  if (backend == SCANNER_TRANSPORT_BACKEND_USBSCAN) {
    return SCANNER_HAVE_USBSCAN != 0;
  }
#endif
  return false;
}

[[nodiscard]] auto fill_backend_info(const scanner_transport_backend backend)
  -> scanner_transport_backend_info {
  const bool installed = static_cast<bool>(scanner::core::registered_transport_factory(backend));
  return scanner_transport_backend_info{
    .compiled = static_cast<std::uint8_t>((compiled_in_registry(backend) || installed) ? 1U : 0U),
    .installed = static_cast<std::uint8_t>(installed ? 1U : 0U),
    .available = static_cast<std::uint8_t>(installed ? 1U : 0U),
    .reserved = 0U,
  };
}

[[nodiscard]] auto install_backend(const scanner_transport_backend backend) -> int {
  switch (backend) {
  case SCANNER_TRANSPORT_BACKEND_MOCK:
#if SCANNER_HAVE_MOCK
    return scanner_mock_install_transport_backend();
#else
    return 1;
#endif
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  case SCANNER_TRANSPORT_BACKEND_LIBUSB:
#if SCANNER_HAVE_LIBUSB
    return scanner_libusb_install_transport_backend();
#else
    return 1;
#endif
#endif
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
  case SCANNER_TRANSPORT_BACKEND_USBSCAN:
#if SCANNER_HAVE_USBSCAN
    return scanner_usbscan_install_transport_backend();
#else
    return 1;
#endif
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

  return guarded_registry_c_api([&] -> scanner_result {
    if (compiled_in_registry(*decoded)) {
      const int status = install_backend(*decoded);
      if (status != 0) {
        if (status == static_cast<int>(SCANNER_STATUS_OUT_OF_MEMORY)) {
          return scanner::core::make_c_error(SCANNER_STATUS_OUT_OF_MEMORY, SCANNER_DIAGNOSTIC_OUT_OF_MEMORY);
        }
        if (status == static_cast<int>(SCANNER_STATUS_INTERNAL)) {
          return scanner::core::make_c_error(SCANNER_STATUS_INTERNAL,
                                             SCANNER_DIAGNOSTIC_UNEXPECTED_EXCEPTION);
        }
        *out_info = fill_backend_info(*decoded);
        return scanner::core::make_c_error(SCANNER_STATUS_INTERNAL,
                                           SCANNER_DIAGNOSTIC_BACKEND_FACTORY_MISSING);
      }
    }

    *out_info = fill_backend_info(*decoded);
    if (out_info->available == 0U) {
      return scanner::core::make_c_error(SCANNER_STATUS_NOT_SUPPORTED,
                                         SCANNER_DIAGNOSTIC_BACKEND_FACTORY_MISSING);
    }
    return scanner::core::make_c_success();
  });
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
  return guarded_registry_c_api([&] -> scanner_result {
    *out_info = fill_backend_info(*decoded);
    return scanner::core::make_c_success();
  });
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