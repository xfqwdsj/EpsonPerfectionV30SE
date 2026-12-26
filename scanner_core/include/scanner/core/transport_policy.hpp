#ifndef SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_TRANSPORT_POLICY_HPP
#define SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_TRANSPORT_POLICY_HPP

#include "scanner/scanner_c_api.h"
#include "scanner/scanner_transport_support.h"

#include <array>

namespace scanner::core {

/**
 * @brief Ordered automatic transport backend preference for real-device operations.
 * @details This selection policy is independent from the platform support set and from build
 * inclusion. Windows prefers usbscan; non-Windows platforms prefer libusb. Additional real
 * backends supported by the target may follow in support order. The mock backend is intentionally
 * excluded so real-device operations never silently fall back to mock. Callers resolve this
 * order against runtime availability.
 */
inline constexpr std::array kDefaultTransportBackendPreference{
#if defined(_WIN32)
  SCANNER_TRANSPORT_BACKEND_USBSCAN,
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  SCANNER_TRANSPORT_BACKEND_LIBUSB,
#endif
#else
  SCANNER_TRANSPORT_BACKEND_LIBUSB,
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
  SCANNER_TRANSPORT_BACKEND_USBSCAN,
#endif
#endif
};

static_assert(!kDefaultTransportBackendPreference.empty());

/** @brief Returns the preferred default real transport backend for the target platform. */
[[nodiscard]] constexpr auto default_transport_backend() noexcept -> scanner_transport_backend {
  return kDefaultTransportBackendPreference.front();
}

} // namespace scanner::core

#endif // SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_TRANSPORT_POLICY_HPP