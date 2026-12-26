#ifndef SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_TRANSPORT_BACKEND_SUPPORT_HPP
#define SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_TRANSPORT_BACKEND_SUPPORT_HPP

#include "scanner/scanner_c_api.h"
#include "scanner/scanner_transport_support.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

namespace scanner::core {

/** @brief Transport backends supported by the project on the target platform, in support order. */
inline constexpr std::array kSupportedTransportBackends{
  SCANNER_TRANSPORT_BACKEND_MOCK,
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  SCANNER_TRANSPORT_BACKEND_LIBUSB,
#endif
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
  SCANNER_TRANSPORT_BACKEND_USBSCAN,
#endif
};

/** @brief Stable numeric IDs corresponding to kSupportedTransportBackends. */
inline constexpr auto kSupportedTransportBackendIds =
  [] constexpr->std::array<std::int64_t, kSupportedTransportBackends.size()> {
  std::array<std::int64_t, kSupportedTransportBackends.size()> ids{};
  for (std::size_t index = 0; index < kSupportedTransportBackends.size(); ++index) {
    ids.at(index) = static_cast<std::int64_t>(std::to_underlying(kSupportedTransportBackends.at(index)));
  }
  return ids;
}
();

/**
 * @brief Maps a stable backend ID to its compact ordinal in the target support set.
 * @details The support set is the authoritative list. Stable ABI IDs are not array indexes, so
 * platforms with non-contiguous IDs (for example Windows mock=0, usbscan=2) map to ordinals
 * 0, 1 without empty slots. Unsupported or unknown IDs return std::nullopt.
 * @param backend_id Stable numeric backend ID.
 * @return Ordinal in kSupportedTransportBackends, or std::nullopt.
 */
[[nodiscard]] constexpr auto supported_transport_backend_index_by_id(const std::uint32_t backend_id) noexcept
  -> std::optional<std::size_t> {
  for (std::size_t index = 0; index < kSupportedTransportBackends.size(); ++index) {
    const auto candidate =
      static_cast<std::uint32_t>(std::to_underlying(kSupportedTransportBackends.at(index)));
    if (candidate == backend_id) {
      return index;
    }
  }
  return std::nullopt;
}

/** @brief Maps a typed backend value to its compact support-set ordinal. */
[[nodiscard]] constexpr auto
supported_transport_backend_index(const scanner_transport_backend backend) noexcept
  -> std::optional<std::size_t> {
  return supported_transport_backend_index_by_id(static_cast<std::uint32_t>(std::to_underlying(backend)));
}

/**
 * @brief Checks a raw stable backend ID against the target platform support set.
 * @details IDs are not contiguous on every platform, so membership is tested explicitly.
 * @param backend_id Stable numeric backend ID.
 * @return true when the target platform supports the backend ID.
 */
[[nodiscard]] constexpr auto is_supported_transport_backend_id(const std::uint32_t backend_id) noexcept
  -> bool {
  return supported_transport_backend_index_by_id(backend_id).has_value();
}

/**
 * @brief Checks whether a typed backend value is supported by the target platform.
 * @param backend Backend value, possibly produced from an unchecked integer cast.
 * @return true when the backend is in the target platform support set.
 */
[[nodiscard]] constexpr auto is_supported_transport_backend(const scanner_transport_backend backend) noexcept
  -> bool {
  return supported_transport_backend_index(backend).has_value();
}

/**
 * @brief Returns the immutable static legal-ID set for transport backend diagnostics.
 * @details The returned span references inline constexpr storage and remains valid for the
 * process lifetime.
 */
[[nodiscard]] constexpr auto supported_transport_backend_ids() noexcept -> std::span<const std::int64_t> {
  return std::span<const std::int64_t>{kSupportedTransportBackendIds};
}

} // namespace scanner::core

#endif // SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_TRANSPORT_BACKEND_SUPPORT_HPP
