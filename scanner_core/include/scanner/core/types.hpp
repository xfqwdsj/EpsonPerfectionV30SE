#ifndef SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_TYPES_HPP
#define SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_TYPES_HPP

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

/** @brief Selects the image-processing implementation. */
enum class ProcessingBackend : std::uint8_t {
  automatic,
  cpu,
  metal,
};

} // namespace scanner::core

#endif
