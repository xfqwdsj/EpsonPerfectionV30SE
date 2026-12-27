#ifndef SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_IMAGE_GPU_HPP
#define SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_IMAGE_GPU_HPP

#include "scanner/core/configuration_defaults.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/image.hpp"
#include "scanner/core/image_pipeline.hpp"
#include "scanner/core/types.hpp"

#include <cstdint>
#include <string_view>

namespace scanner::core {

/** @brief Compile-time and runtime availability of a processing backend. */
struct ProcessingBackendInfo {
  bool compiled{false};
  bool available{false};
};

/** @brief Result of a backend-aware image pipeline execution. */
struct ProcessingResult {
  Image image;
  ProcessingBackend backend_used{ProcessingBackend::cpu};
};

/**
 * @brief Returns compile-time and runtime availability for a processing backend.
 * @details `automatic` reports whether any accelerated backend is compiled and available;
 * `cpu` is always compiled and available. Calling this function does not initialize an image
 * processing session.
 * @param backend Backend selection to query.
 * @return Availability flags for the requested selection.
 */
[[nodiscard]] auto processing_backend_info(ProcessingBackend backend) noexcept -> ProcessingBackendInfo;

/**
 * @brief Returns the stable lowercase name of a processing backend.
 * @param backend Backend selection.
 * @return Static string view (`auto`, `cpu`, or a target-supported accelerated backend name), or
 * `unknown` for an invalid value.
 */
[[nodiscard]] auto processing_backend_name(ProcessingBackend backend) noexcept -> std::string_view;

/**
 * @brief Applies the complete image pipeline using a requested backend.
 * @details `automatic` uses an available accelerated backend when supported by the input and
 * falls back to the CPU reference implementation otherwise. `cpu` always uses the CPU path.
 * Accelerated backend values declared for the target platform require that backend to be
 * compiled and available, and return a structured error when it cannot execute the request.
 * The CPU reference implementation defines the reference result and comparison baseline.
 * @param image Owned input image.
 * @param options Complete post-processing options.
 * @param requested Backend selection.
 * @return Processed image and the backend that produced it.
 */
[[nodiscard]] auto apply_image_pipeline_with_backend(
  Image image, const PipelineOptions& options, ProcessingBackend requested = defaults::kProcessingBackend)
  -> Result<ProcessingResult>;

} // namespace scanner::core

#endif // SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_IMAGE_GPU_HPP
