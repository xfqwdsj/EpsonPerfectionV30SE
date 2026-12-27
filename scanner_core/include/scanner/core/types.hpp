#ifndef SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_TYPES_HPP
#define SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_TYPES_HPP

#include "scanner/scanner_gpu_support.h"

#include <cstdint>

namespace scanner::core {

/** @brief Requested color output mode. */
enum class ColorMode : std::uint8_t { rgb, grayscale, binary };

/** @brief Requested per-channel sample depth. */
enum class BitDepth : std::uint8_t { eight = 8, sixteen = 16 };

/** @brief How an image is mapped onto a requested output canvas. */
enum class ScaleMode : std::uint8_t {
  none,
  fit,     // Preserve aspect ratio and pad with white.
  fill,    // Preserve aspect ratio and center-crop overflow.
  stretch, // Map independently to both output dimensions.
};

/** @brief Final output-size policy selected by the user-facing configuration. */
enum class OutputTarget : std::uint8_t { source, paper, custom_pixels };

/**
 * @brief Selects the image-processing implementation.
 * @details Stable numeric IDs are preserved across platforms and build configurations. Only
 * backends supported by the target platform are declared; unsupported platform IDs are invalid
 * inputs rather than runtime-unavailable backends.
 */
enum class ProcessingBackend : std::uint8_t {
  automatic = 0,
  cpu = 1,
#if SCANNER_GPU_SUPPORTS_METAL
  metal = 2,
#endif
#if SCANNER_GPU_SUPPORTS_VULKAN
  vulkan = 3,
#endif
};

} // namespace scanner::core

#endif
