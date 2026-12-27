#ifndef SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_GPU_BACKEND_POLICY_HPP
#define SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_GPU_BACKEND_POLICY_HPP

#include "scanner/core/types.hpp"
#include "scanner/scanner_gpu_support.h"

#include <array>

namespace scanner::core {

/**
 * @brief Ordered automatic GPU backend preference for the target platform.
 * @details This selection policy is independent from the platform support set and from build
 * inclusion. The ordered candidates are Vulkan followed by Metal, filtered to the target
 * platform's declared backends; callers resolve the list against runtime availability and fall
 * back to CPU when no candidate is available.
 */
inline constexpr std::array kDefaultGpuBackendPreference{
#if SCANNER_GPU_SUPPORTS_VULKAN
  ProcessingBackend::vulkan,
#endif
#if SCANNER_GPU_SUPPORTS_METAL
  ProcessingBackend::metal,
#endif
};

} // namespace scanner::core

#endif // SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_GPU_BACKEND_POLICY_HPP
