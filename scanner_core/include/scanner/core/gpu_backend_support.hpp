#ifndef SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_GPU_BACKEND_SUPPORT_HPP
#define SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_GPU_BACKEND_SUPPORT_HPP

#include "scanner/core/types.hpp"
#include "scanner/scanner_c_api.h"
#include "scanner/scanner_gpu_support.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

namespace scanner::core {

/** @brief Processing backends supported by the project on the target platform, in support order. */
inline constexpr std::array kSupportedProcessingBackends{
  ProcessingBackend::automatic,
  ProcessingBackend::cpu,
#if SCANNER_GPU_SUPPORTS_METAL
  ProcessingBackend::metal,
#endif
#if SCANNER_GPU_SUPPORTS_VULKAN
  ProcessingBackend::vulkan,
#endif
};

static_assert(std::to_underlying(ProcessingBackend::automatic) == SCANNER_PROCESSING_BACKEND_AUTO);
static_assert(std::to_underlying(ProcessingBackend::cpu) == SCANNER_PROCESSING_BACKEND_CPU);
#if SCANNER_GPU_SUPPORTS_METAL
static_assert(std::to_underlying(ProcessingBackend::metal) == SCANNER_PROCESSING_BACKEND_METAL);
#endif
#if SCANNER_GPU_SUPPORTS_VULKAN
static_assert(std::to_underlying(ProcessingBackend::vulkan) == SCANNER_PROCESSING_BACKEND_VULKAN);
#endif

/** @brief Stable numeric IDs corresponding to kSupportedProcessingBackends. */
inline constexpr auto kSupportedProcessingBackendIds =
  [] constexpr->std::array<std::int64_t, kSupportedProcessingBackends.size()> {
  std::array<std::int64_t, kSupportedProcessingBackends.size()> ids{};
  for (std::size_t index = 0; index < kSupportedProcessingBackends.size(); ++index) {
    ids.at(index) = static_cast<std::int64_t>(std::to_underlying(kSupportedProcessingBackends.at(index)));
  }
  return ids;
}
();

/** @brief Maps a stable backend ID to its compact ordinal in the target support set. */
[[nodiscard]] constexpr auto supported_processing_backend_index_by_id(const std::uint32_t backend_id) noexcept
  -> std::optional<std::size_t> {
  for (std::size_t index = 0; index < kSupportedProcessingBackends.size(); ++index) {
    const auto candidate =
      static_cast<std::uint32_t>(std::to_underlying(kSupportedProcessingBackends.at(index)));
    if (candidate == backend_id) {
      return index;
    }
  }
  return std::nullopt;
}

/** @brief Maps a typed backend value to its compact support-set ordinal. */
[[nodiscard]] constexpr auto supported_processing_backend_index(const ProcessingBackend backend) noexcept
  -> std::optional<std::size_t> {
  return supported_processing_backend_index_by_id(static_cast<std::uint32_t>(std::to_underlying(backend)));
}

/** @brief Resolves a supported stable ID to its typed backend value. */
[[nodiscard]] constexpr auto supported_processing_backend_from_id(const std::uint32_t backend_id) noexcept
  -> std::optional<ProcessingBackend> {
  const auto index = supported_processing_backend_index_by_id(backend_id);
  if (!index) {
    return std::nullopt;
  }
  return kSupportedProcessingBackends.at(*index);
}

/** @brief Checks a raw stable backend ID against the target platform support set. */
[[nodiscard]] constexpr auto is_supported_processing_backend_id(const std::uint32_t backend_id) noexcept
  -> bool {
  return supported_processing_backend_index_by_id(backend_id).has_value();
}

/** @brief Checks whether a typed backend value is supported by the target platform. */
[[nodiscard]] constexpr auto is_supported_processing_backend(const ProcessingBackend backend) noexcept
  -> bool {
  return supported_processing_backend_index(backend).has_value();
}

/**
 * @brief Returns the immutable static legal-ID set for processing backend diagnostics.
 * @details The returned span references inline constexpr storage and remains valid for the
 * process lifetime.
 */
[[nodiscard]] constexpr auto supported_processing_backend_ids() noexcept -> std::span<const std::int64_t> {
  return std::span<const std::int64_t>{kSupportedProcessingBackendIds};
}

} // namespace scanner::core

#endif // SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_GPU_BACKEND_SUPPORT_HPP
