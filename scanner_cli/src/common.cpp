#include "scanner/cli/common.hpp"
#include "diagnostic_format.hpp"

#include "scanner/core/configuration_defaults.hpp"
#include "scanner/core/detail/image_math.hpp"
#include "scanner/core/detail/numeric.hpp"
#include "scanner/core/detail/v30se_constants.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/image.hpp"
#include "scanner/core/image_gpu.hpp"
#include "scanner/core/image_pipeline.hpp"
#include "scanner/core/scan_options.hpp"
#include "scanner/core/transport.hpp"
#include "scanner/core/transport_policy.hpp"
#include "scanner/core/types.hpp"
#include "scanner/core/v30se_driver.hpp"
#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "scanner/scanner_gpu_support.h"
#include "scanner/scanner_transport_support.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <exception>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <initializer_list>
#include <ios>
#include <istream>
#include <map>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace scanner::cli {
namespace {

using core::BitDepth;
using core::ColorMode;
using core::DriverOptions;
using core::GeometryOptions;
using core::PipelineOptions;
using core::ProcessingBackend;
using core::ScaleMode;
using core::ScanOptions;
using core::ScanProgress;
using core::V30SeDevice;

constexpr double kCentimetersPerInch = core::defaults::kMillimetersPerInch / 10.0;
constexpr std::size_t kToneValueCount = 5U;
constexpr int kProgressReportStepPercent = 10;
constexpr double kMinPaperInches = 0.25;
constexpr double kMaxPaperWidthInches = 8.5;
constexpr double kMaxPaperHeightInches = 11.7;
constexpr std::string_view kCustomPaperMagic = "V30Scan-CustomPapers-1";
constexpr std::string_view kRecipeMagic = "V30Scan-Recipe-1";

[[nodiscard]] auto has_transport_backend(const PlatformServices& services,
                                         const scanner_transport_backend backend) -> bool {
  return services.transport_backend_available && services.transport_backend_available(backend);
}

[[nodiscard]] auto selected_real_transport_backend(const PlatformServices& services)
  -> std::optional<scanner_transport_backend> {
  for (const auto backend : core::kDefaultTransportBackendPreference) {
    if (has_transport_backend(services, backend)) {
      return backend;
    }
  }
  return std::nullopt;
}

auto trim_copy(const std::string_view text) -> std::string {
  std::size_t begin = 0;
  std::size_t end = text.size();
  while (begin < end && std::isspace(static_cast<unsigned char>(text.at(begin))) != 0) {
    ++begin;
  }
  while (end > begin && std::isspace(static_cast<unsigned char>(text.at(end - 1))) != 0) {
    --end;
  }
  return std::string(text.substr(begin, end - begin));
}

auto lower_copy(std::string text) -> std::string {
  std::ranges::transform(text, text.begin(), [](const unsigned char value) -> char {
    return static_cast<char>(std::tolower(value));
  });
  return text;
}

[[nodiscard]] auto recipe_color_mode_name(const ColorMode mode) noexcept -> std::string_view {
  switch (mode) {
  case ColorMode::rgb:
    return "rgb";
  case ColorMode::grayscale:
    return "gray";
  case ColorMode::binary:
    return "binary";
  }
  return "binary";
}

[[nodiscard]] auto recipe_scale_mode_name(const ScaleMode mode) noexcept -> std::string_view {
  switch (mode) {
  case ScaleMode::none:
    return "none";
  case ScaleMode::fit:
    return "fit";
  case ScaleMode::fill:
    return "fill";
  case ScaleMode::stretch:
    return "stretch";
  }
  return "none";
}

template <typename T> auto parse_number(const std::string_view text, T& value) -> bool {
  if (text.empty()) {
    return false;
  }
  const auto* const begin = std::to_address(text.begin());
  const auto* const end = std::to_address(text.end());
  const auto result = std::from_chars(begin, end, value);
  return result.ec == std::errc{} && result.ptr == end;
}

template <typename T> auto parse_number_trimmed(const std::string_view text, T& value) -> bool {
  const auto trimmed = trim_copy(text);
  return !trimmed.empty() && parse_number(trimmed, value);
}

auto split_comma(const std::string_view text) -> std::vector<std::string> {
  std::vector<std::string> parts;
  std::size_t start = 0;
  while (start <= text.size()) {
    const auto end = text.find(',', start);
    parts.push_back(
      trim_copy(end == std::string_view::npos ? text.substr(start) : text.substr(start, end - start)));
    if (end == std::string_view::npos) {
      break;
    }
    start = end + 1;
  }
  return parts;
}

auto parse_bool_token(const std::string_view text, bool& value) -> bool {
  const auto normalized = lower_copy(trim_copy(text));
  if (normalized == "1" || normalized == "true" || normalized == "on" || normalized == "yes") {
    value = true;
    return true;
  }
  if (normalized == "0" || normalized == "false" || normalized == "off" || normalized == "no") {
    value = false;
    return true;
  }
  return false;
}

auto sanitize_field(std::string text) -> std::string {
  std::ranges::replace_if(
    text, [](const char value) -> bool { return value == '\t' || value == '\r' || value == '\n'; }, ' ');
  return trim_copy(text);
}

struct OptionValue {
  bool found{false};
  std::optional<std::string> value;
};

auto option_value(const std::vector<std::string>& args, const std::string_view name) -> OptionValue {
  for (std::size_t i = 0; i < args.size(); ++i) {
    if (args.at(i) == name) {
      if (i + 1 >= args.size()) {
        return {.found = true, .value = std::nullopt};
      }
      return {.found = true, .value = args.at(i + 1)};
    }
  }
  return {};
}

auto has_flag(const std::vector<std::string>& args, const std::string_view name) -> bool {
  return std::ranges::any_of(args, [name](const std::string& value) -> bool { return value == name; });
}

auto validate_arguments(const std::vector<std::string>& args,
                        const std::initializer_list<std::string_view> flags,
                        const std::initializer_list<std::string_view> value_options) -> bool {
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string_view argument = args.at(i);
    if (std::ranges::find(flags, argument) != flags.end()) {
      continue;
    }
    if (std::ranges::find(value_options, argument) != value_options.end()) {
      if (i + 1 >= args.size()) {
        std::println(stderr, "option requires a value: {}", argument);
        return false;
      }
      ++i;
      continue;
    }
    std::println(stderr, "unknown option: {}", argument);
    return false;
  }
  return true;
}

[[nodiscard]] auto status_name(const scanner_status status) noexcept -> std::string_view {
  switch (status) {
  case SCANNER_STATUS_OK:
    return "ok";
  case SCANNER_STATUS_INVALID_ARGUMENT:
    return "invalid_argument";
  case SCANNER_STATUS_NOT_SUPPORTED:
    return "not_supported";
  case SCANNER_STATUS_IO:
    return "io_error";
  case SCANNER_STATUS_TIMEOUT:
    return "timeout";
  case SCANNER_STATUS_CANCELLED:
    return "cancelled";
  case SCANNER_STATUS_DEVICE_MISMATCH:
    return "device_mismatch";
  case SCANNER_STATUS_FIRMWARE_REQUIRED:
    return "firmware_required";
  case SCANNER_STATUS_FIRMWARE_MISMATCH:
    return "firmware_mismatch";
  case SCANNER_STATUS_PROTOCOL:
    return "protocol_error";
  case SCANNER_STATUS_OUT_OF_MEMORY:
    return "out_of_memory";
  case SCANNER_STATUS_IMAGE:
    return "image_error";
  case SCANNER_STATUS_INTERNAL:
    return "internal_error";
  case SCANNER_STATUS_BUFFER_TOO_SMALL:
    return "buffer_too_small";
  }
  return "unknown";
}

[[nodiscard]] constexpr auto processing_backend_choices() noexcept -> std::string_view {
#if SCANNER_GPU_SUPPORTS_METAL && SCANNER_GPU_SUPPORTS_VULKAN
  return "auto, cpu, metal, or vulkan";
#elif SCANNER_GPU_SUPPORTS_VULKAN
  return "auto, cpu, or vulkan";
#elif SCANNER_GPU_SUPPORTS_METAL
  return "auto, cpu, or metal";
#else
  return "auto or cpu";
#endif
}

[[nodiscard]] auto diagnostic_message(const scanner_diagnostic_id id) noexcept -> std::string_view {
  switch (id) {
  case SCANNER_DIAGNOSTIC_NONE:
    return "no diagnostic";
  case SCANNER_DIAGNOSTIC_OUT_OF_MEMORY:
    return "out of memory";
  case SCANNER_DIAGNOSTIC_HANDLE_ALLOCATION_FAILED:
    return "failed to allocate scanner handle";
  case SCANNER_DIAGNOSTIC_PNG_ALLOCATION_FAILED:
    return "failed to allocate PNG output data";
  case SCANNER_DIAGNOSTIC_GPU_BUFFER_ALLOCATION_FAILED:
    return "failed to allocate GPU buffer";
  case SCANNER_DIAGNOSTIC_UNEXPECTED_EXCEPTION:
    return "unexpected C++ exception crossed the scanner C ABI boundary";
  case SCANNER_DIAGNOSTIC_NULL_POINTER:
    return "a required pointer argument is null";
  case SCANNER_DIAGNOSTIC_INVALID_HANDLE:
    return "scanner handle is invalid";
  case SCANNER_DIAGNOSTIC_INVALID_BACKEND_KIND:
    return "invalid transport backend kind";
  case SCANNER_DIAGNOSTIC_BACKEND_FACTORY_MISSING:
  case SCANNER_DIAGNOSTIC_BACKEND_FACTORY_NULL_TRANSPORT:
    return "transport backend is not initialized";
  case SCANNER_DIAGNOSTIC_INTERNAL_INVARIANT:
    return "internal scanner invariant was violated";
  case SCANNER_DIAGNOSTIC_UNSUPPORTED_OUTPUT_EXTENSION:
    return "unsupported output extension; use .png, .ppm, or .pgm";
  case SCANNER_DIAGNOSTIC_UNKNOWN_COLOR_MODE:
    return "unknown scan color mode";
  case SCANNER_DIAGNOSTIC_INVALID_BIT_DEPTH:
    return "bit_depth must be 8 or 16";
  case SCANNER_DIAGNOSTIC_DPI_OUT_OF_RANGE:
    return "DPI is outside the supported range";
  case SCANNER_DIAGNOSTIC_INVALID_BLOCK_LINES:
    return "block_lines must be in 1..255";
  case SCANNER_DIAGNOSTIC_UNKNOWN_SCAN_FLAGS:
    return "scan options contain unsupported flags";
  case SCANNER_DIAGNOSTIC_INVALID_SCAN_DIMENSIONS:
    return "scan width and height must be positive";
  case SCANNER_DIAGNOSTIC_NON_SQUARE_DPI:
    return "this native 8B profile requires square pixels (x_dpi == y_dpi)";
  case SCANNER_DIAGNOSTIC_UNSUPPORTED_DPI:
    return "DPI must be one of 100, 200, 300, 600, 1200, 2400, 4800";
  case SCANNER_DIAGNOSTIC_SCAN_COORDINATES_OUT_OF_RANGE:
    return "native 8B coordinates exceed 16-bit legacy header limits";
  case SCANNER_DIAGNOSTIC_UNKNOWN_SCALE_MODE:
    return "unknown output scale mode";
  case SCANNER_DIAGNOSTIC_UNKNOWN_OUTPUT_COLOR_MODE:
    return "output color mode must be rgb, gray, or binary";
  case SCANNER_DIAGNOSTIC_INVALID_PIXEL_FORMAT:
    return "image pixel format is invalid";
  case SCANNER_DIAGNOSTIC_INVALID_IMAGE_DIMENSIONS:
  case SCANNER_DIAGNOSTIC_SOURCE_DIMENSIONS_INVALID:
  case SCANNER_DIAGNOSTIC_GPU_IMAGE_DIMENSIONS_INVALID:
    return "image dimensions must be positive";
  case SCANNER_DIAGNOSTIC_IMAGE_SIZE_OVERFLOW:
  case SCANNER_DIAGNOSTIC_GPU_IMAGE_SIZE_OVERFLOW:
    return "image byte size overflow";
  case SCANNER_DIAGNOSTIC_IMAGE_CHANNELS_MISMATCH:
    return "image channel count does not match the expected value";
  case SCANNER_DIAGNOSTIC_IMAGE_BIT_DEPTH_MISMATCH:
    return "image bit depth does not match the expected value";
  case SCANNER_DIAGNOSTIC_IMAGE_ROW_STRIDE_TOO_SMALL:
    return "image row stride is smaller than required";
  case SCANNER_DIAGNOSTIC_IMAGE_PIXELS_NULL:
    return "image pixel buffer is null";
  case SCANNER_DIAGNOSTIC_IMAGE_BUFFER_TOO_SMALL:
  case SCANNER_DIAGNOSTIC_OUTPUT_BUFFER_TOO_SMALL:
  case SCANNER_DIAGNOSTIC_PROCESSED_SIZE_EXCEEDS_CAPACITY:
    return "output buffer is smaller than required image size";
  case SCANNER_DIAGNOSTIC_OUTPUT_VIEW_SIZE_OVERFLOW:
    return "output view dimensions overflow";
  case SCANNER_DIAGNOSTIC_RGB_OUTPUT_REQUIRES_RGB:
    return "RGB output requires an RGB input image";
  case SCANNER_DIAGNOSTIC_GRAYSCALE_OUTPUT_REQUIRES_RGB_OR_GRAY:
    return "grayscale output requires an RGB or grayscale input image";
  case SCANNER_DIAGNOSTIC_ICC_PROFILE_POINTER_REQUIRED:
    return "an ICC profile path is required";
  case SCANNER_DIAGNOSTIC_ICC_PROFILE_TOO_LARGE:
    return "ICC profile exceeds the supported size";
  case SCANNER_DIAGNOSTIC_UNKNOWN_PROCESSING_BACKEND:
    return "unknown image processing backend";
  case SCANNER_DIAGNOSTIC_SHADING_PARAMETERS_INCONSISTENT:
    return "shading pointers, width, and channels must be consistent";
  case SCANNER_DIAGNOSTIC_SHADING_SIZE_OVERFLOW:
    return "shading map size overflows";
  case SCANNER_DIAGNOSTIC_SHADING_ARRAYS_REQUIRED:
    return "shading dimensions require dark and gain arrays";
  case SCANNER_DIAGNOSTIC_PROCESSED_SHAPE_MISMATCH:
    return "processed image shape does not match the requested output";
  case SCANNER_DIAGNOSTIC_PNM_REQUIRES_RGB:
    return "PNM output requires an RGB image";
  case SCANNER_DIAGNOSTIC_PNM_REQUIRES_GRAY_OR_BINARY:
    return "PNM output requires a grayscale or binary image";
  case SCANNER_DIAGNOSTIC_ICC_TRANSFORM_REQUIRES_RGB:
    return "ICC transform requires an RGB image";
  case SCANNER_DIAGNOSTIC_GRAYSCALE_CONVERSION_REQUIRES_RGB:
    return "grayscale conversion requires an RGB image";
  case SCANNER_DIAGNOSTIC_BINARY_ALREADY_SINGLE_CHANNEL:
    return "binary conversion requires a single-channel image";
  case SCANNER_DIAGNOSTIC_DARK_WHITE_LEVELS_PAIR_REQUIRED:
    return "both dark and white levels are required";
  case SCANNER_DIAGNOSTIC_BINARY_RESIZE_UNSUPPORTED:
    return "resizing binary images is not supported";
  case SCANNER_DIAGNOSTIC_NORMALIZED_CROP_INVALID:
    return "normalized crop rectangle is invalid";
  case SCANNER_DIAGNOSTIC_OUTPUT_DIMENSIONS_INVALID:
    return "output dimensions must be positive";
  case SCANNER_DIAGNOSTIC_SCALE_MODE_INVALID_FOR_RESIZE:
    return "scale mode is invalid for resizing";
  case SCANNER_DIAGNOSTIC_CALIBRATION_REQUIRES_GRAY_OR_RGB:
    return "calibration requires a grayscale or RGB image";
  case SCANNER_DIAGNOSTIC_CALIBRATION_VECTORS_INCOMPLETE:
    return "calibration vectors are incomplete";
  case SCANNER_DIAGNOSTIC_CALIBRATION_LEVELS_INVALID:
    return "calibration dark and white levels are invalid";
  case SCANNER_DIAGNOSTIC_CALIBRATION_STRENGTH_INVALID:
    return "calibration strength is invalid";
  case SCANNER_DIAGNOSTIC_SHADING_DIMENSIONS_MISMATCH:
    return "shading map dimensions do not match the image";
  case SCANNER_DIAGNOSTIC_SHADING_ARRAYS_MISMATCH:
    return "shading map arrays have inconsistent dimensions";
  case SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_STRENGTH_INVALID:
    return "background normalization strength is invalid";
  case SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_SCALE_INVALID:
    return "background normalization scale is invalid";
  case SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_SMOOTHING_INVALID:
    return "background normalization smoothing is invalid";
  case SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_INK_PROTECTION_INVALID:
    return "background normalization ink protection is invalid";
  case SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_COLOR_TOLERANCE_INVALID:
    return "background normalization color tolerance is invalid";
  case SCANNER_DIAGNOSTIC_COLOR_MATRIX_REQUIRES_RGB:
    return "color matrix adjustment requires an RGB image";
  case SCANNER_DIAGNOSTIC_GAMMA_INVALID:
    return "gamma is invalid";
  case SCANNER_DIAGNOSTIC_TONE_LEVELS_INVALID:
    return "tone levels are invalid";
  case SCANNER_DIAGNOSTIC_COLOR_ADJUSTMENTS_INVALID:
    return "color adjustment values are invalid";
  case SCANNER_DIAGNOSTIC_UNSHARP_AMOUNT_INVALID:
    return "unsharp mask amount is invalid";
  case SCANNER_DIAGNOSTIC_UNSHARP_RADIUS_INVALID:
    return "unsharp mask radius is invalid";
  case SCANNER_DIAGNOSTIC_DESCREEN_STRENGTH_INVALID:
    return "descreen strength is invalid";
  case SCANNER_DIAGNOSTIC_GRAIN_REDUCTION_STRENGTH_INVALID:
    return "grain reduction strength is invalid";
  case SCANNER_DIAGNOSTIC_DUST_REMOVAL_STRENGTH_INVALID:
    return "dust removal strength is invalid";
  case SCANNER_DIAGNOSTIC_BACKLIGHT_CORRECTION_STRENGTH_INVALID:
    return "backlight correction strength is invalid";
  case SCANNER_DIAGNOSTIC_AUTO_EXPOSURE_STRENGTH_INVALID:
    return "auto exposure strength is invalid";
  case SCANNER_DIAGNOSTIC_COLOR_RESTORATION_STRENGTH_INVALID:
    return "color restoration strength is invalid";
  case SCANNER_DIAGNOSTIC_ADE_STRENGTH_INVALID:
    return "automatic document enhancement strength is invalid";
  case SCANNER_DIAGNOSTIC_IMAGE_PIXEL_SIZE_MISMATCH:
    return "image pixel data size does not match its dimensions";
  case SCANNER_DIAGNOSTIC_IMAGE_CREATION_FAILED:
    return "could not create image";
  case SCANNER_DIAGNOSTIC_PNG_DIMENSIONS_LIMIT_EXCEEDED:
    return "PNG dimensions exceed the encoder limit";
  case SCANNER_DIAGNOSTIC_PNG_ENCODE_FAILED:
    return "PNG encoding failed";
  case SCANNER_DIAGNOSTIC_PNM_HEADER_WRITE_FAILED:
    return "failed to write PNM header";
  case SCANNER_DIAGNOSTIC_PNM_PIXELS_WRITE_FAILED:
    return "failed to write PNM pixel data";
  case SCANNER_DIAGNOSTIC_OUTPUT_FILE_OPEN_FAILED:
    return "unable to open output image";
  case SCANNER_DIAGNOSTIC_OUTPUT_FILE_FLUSH_FAILED:
    return "failed to flush output image";
  case SCANNER_DIAGNOSTIC_LCMS_PROFILE_OPEN_FAILED:
    return "unable to open ICC profile";
  case SCANNER_DIAGNOSTIC_LCMS_TRANSFORM_FAILED:
    return "Little CMS color transform failed";
  case SCANNER_DIAGNOSTIC_UNSHARP_KERNEL_TOO_LARGE:
    return "unsharp mask kernel is too large";
  case SCANNER_DIAGNOSTIC_GPU_IMAGE_TOO_LARGE_FOR_SAMPLING:
    return "image is too large for GPU sampling";
  case SCANNER_DIAGNOSTIC_GPU_DISPATCH_LIMITS_EXCEEDED:
    return "GPU dispatch limits are exceeded";
  case SCANNER_DIAGNOSTIC_GPU_BUFFER_REQUEST_TOO_LARGE:
    return "GPU buffer request is too large";
  case SCANNER_DIAGNOSTIC_GPU_BUFFER_WRITE_OUT_OF_BOUNDS:
    return "GPU buffer write is out of bounds";
  case SCANNER_DIAGNOSTIC_GPU_BUFFER_READ_OUT_OF_BOUNDS:
    return "GPU buffer read is out of bounds";
  case SCANNER_DIAGNOSTIC_GPU_KERNEL_PARAMETERS_TOO_LARGE:
    return "GPU kernel parameters are too large";
  case SCANNER_DIAGNOSTIC_GPU_PIPELINE_UNAVAILABLE:
    return "GPU processing pipeline is unavailable";
  case SCANNER_DIAGNOSTIC_GPU_COMMAND_ENCODER_FAILED:
    return "GPU command encoder failed";
  case SCANNER_DIAGNOSTIC_GPU_COMMAND_BUFFER_FAILED:
    return "GPU command buffer failed";
#if SCANNER_GPU_SUPPORTS_METAL
  case SCANNER_DIAGNOSTIC_GPU_METAL_UNAVAILABLE:
    return "Metal GPU image processing is unavailable";
  case SCANNER_DIAGNOSTIC_GPU_METAL_NOT_COMPILED:
    return "Metal GPU backend is not compiled";
#endif
  case SCANNER_DIAGNOSTIC_GPU_BINARY_INPUT_UNSUPPORTED:
    return "GPU image processing does not accept binary input";
#if SCANNER_GPU_SUPPORTS_VULKAN
  case SCANNER_DIAGNOSTIC_GPU_VULKAN_UNAVAILABLE:
    return "Vulkan GPU image processing is unavailable";
  case SCANNER_DIAGNOSTIC_GPU_VULKAN_NOT_COMPILED:
    return "Vulkan GPU backend is not compiled";
  case SCANNER_DIAGNOSTIC_GPU_VULKAN_INSTANCE_FAILED:
    return "failed to create Vulkan instance";
  case SCANNER_DIAGNOSTIC_GPU_VULKAN_DEVICE_UNAVAILABLE:
    return "Vulkan GPU device is unavailable";
  case SCANNER_DIAGNOSTIC_GPU_VULKAN_DEVICE_UNSUPPORTED:
    return "Vulkan GPU device lacks required compute features or limits";
  case SCANNER_DIAGNOSTIC_GPU_VULKAN_PIPELINE_FAILED:
    return "failed to create Vulkan compute pipeline";
  case SCANNER_DIAGNOSTIC_GPU_VULKAN_COMMAND_FAILED:
    return "Vulkan GPU command submission failed";
  case SCANNER_DIAGNOSTIC_GPU_VULKAN_MEMORY_FAILED:
    return "Vulkan GPU memory operation failed";
#endif
  case SCANNER_DIAGNOSTIC_GPU_SHADING_COORDINATES_TOO_LARGE:
    return "GPU shading coordinates exceed limits";
  case SCANNER_DIAGNOSTIC_GPU_OUTPUT_EMPTY:
    return "output image must be non-empty";
  case SCANNER_DIAGNOSTIC_GPU_PROCESSING_UNAVAILABLE:
    return "GPU image processing is unavailable";
  case SCANNER_DIAGNOSTIC_FIRMWARE_TOO_SHORT:
    return "firmware file is shorter than the 0x10101-byte Epson EDLA payload";
  case SCANNER_DIAGNOSTIC_FIRMWARE_INVALID_CONTAINER:
    return "firmware file does not begin with the EDLA container magic";
  case SCANNER_DIAGNOSTIC_FIRMWARE_HASH_MISMATCH:
    return "firmware SHA-256 does not match the configured expected hash";
  case SCANNER_DIAGNOSTIC_FIRMWARE_REFERENCE_REJECTED:
    return "reference V30/GT-F720 firmware is not accepted as the default V30 SE firmware";
  case SCANNER_DIAGNOSTIC_FIRMWARE_UNRECOGNIZED:
    return "unrecognized firmware hash; set allow_unverified explicitly for laboratory use";
  case SCANNER_DIAGNOSTIC_FIRMWARE_OPEN_FAILED:
    return "unable to open firmware file";
  case SCANNER_DIAGNOSTIC_FIRMWARE_SIZE_QUERY_FAILED:
    return "unable to determine firmware file size";
  case SCANNER_DIAGNOSTIC_FIRMWARE_READ_FAILED:
    return "unable to read firmware file";
  case SCANNER_DIAGNOSTIC_FIRMWARE_REQUIRED:
    return "scanner firmware is not loaded; supply a user-owned Esfw8B.bin path";
  case SCANNER_DIAGNOSTIC_TRANSPORT_NULL:
  case SCANNER_DIAGNOSTIC_USB_DEVICE_NULL:
    return "transport is null";
  case SCANNER_DIAGNOSTIC_DEVICE_ALREADY_OPEN:
  case SCANNER_DIAGNOSTIC_USB_TRANSPORT_ALREADY_OPEN:
    return "device is already open";
  case SCANNER_DIAGNOSTIC_DEVICE_NOT_INITIALIZED:
    return "device object is not initialized";
  case SCANNER_DIAGNOSTIC_DEVICE_NOT_OPEN:
  case SCANNER_DIAGNOSTIC_USB_TRANSPORT_NOT_OPEN:
  case SCANNER_DIAGNOSTIC_MOCK_TRANSPORT_NOT_OPEN:
    return "USB transport is not open";
  case SCANNER_DIAGNOSTIC_USB_PID_MISMATCH:
  case SCANNER_DIAGNOSTIC_MOCK_DEVICE_MISMATCH:
    return "USB device VID/PID does not match the requested device";
  case SCANNER_DIAGNOSTIC_SCAN_CANCELLED:
  case SCANNER_DIAGNOSTIC_MOCK_TRANSPORT_CANCELLED:
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  case SCANNER_DIAGNOSTIC_LIBUSB_BULK_CANCELLED:
#endif
  case SCANNER_DIAGNOSTIC_USB_READ_CANCELLED:
    return "operation cancelled by caller";
  case SCANNER_DIAGNOSTIC_USB_WRITE_NO_PROGRESS:
    return "USB bulk write made no progress";
  case SCANNER_DIAGNOSTIC_USB_READ_NO_PROGRESS:
    return "USB bulk read made no progress";
  case SCANNER_DIAGNOSTIC_COMMAND_NOT_ACKNOWLEDGED:
    return "8B command did not return ACK 0x06";
  case SCANNER_DIAGNOSTIC_COMMAND_UNEXPECTED_RESPONSE:
    return "8B device returned a non-ACK response";
  case SCANNER_DIAGNOSTIC_DEVICE_BUSY_STATUS_POLL:
    return "device remained busy during 1B03 status poll";
  case SCANNER_DIAGNOSTIC_DEVICE_BUSY_READINESS_POLL:
    return "device remained busy during 1E04 readiness poll";
  case SCANNER_DIAGNOSTIC_READINESS_RECOVERY:
    return "1E04 reported status 0x03; issued official 1E45 recovery command";
  case SCANNER_DIAGNOSTIC_IMAGE_CHUNK_SIZE_MISMATCH:
    return "native image chunk size mismatch";
  case SCANNER_DIAGNOSTIC_IMAGE_CHUNK_FATAL_STATUS:
    return "native image chunk reported a fatal/not-ready status";
  case SCANNER_DIAGNOSTIC_NATIVE_SCAN_INCOMPLETE:
    return "native scan ended before all requested rows arrived";
  case SCANNER_DIAGNOSTIC_DEVICE_INFO_BLOCK_SIZE_INVALID:
    return "device information block must be exactly 42 bytes";
  case SCANNER_DIAGNOSTIC_SCAN_AREA_OUT_OF_BOUNDS:
    return "scan area exceeds the V30 SE capability bounds at this DPI";
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  case SCANNER_DIAGNOSTIC_LIBUSB_DESCRIPTOR_FAILED:
    return "libusb_get_device_descriptor failed";
#endif
  case SCANNER_DIAGNOSTIC_USB_NO_BULK_ENDPOINTS:
  case SCANNER_DIAGNOSTIC_USB_NO_INTERFACE_ENDPOINTS:
    return "USB device has no interface with both bulk IN and bulk OUT endpoints";
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  case SCANNER_DIAGNOSTIC_LIBUSB_BULK_TIMEOUT:
    return "libusb bulk transfer timed out";
#endif
  case SCANNER_DIAGNOSTIC_USB_DEVICE_DISCONNECTED:
    return "USB device disconnected during transfer";
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  case SCANNER_DIAGNOSTIC_LIBUSB_BULK_FAILED:
  case SCANNER_DIAGNOSTIC_LIBUSB_BULK_FAILED_WITH_TRANSFER:
    return "libusb_bulk_transfer failed";
  case SCANNER_DIAGNOSTIC_LIBUSB_INIT_FAILED:
  case SCANNER_DIAGNOSTIC_LIBUSB_CONTEXT_UNINITIALIZED:
    return "libusb context initialization failed";
  case SCANNER_DIAGNOSTIC_LIBUSB_DEVICE_LIST_FAILED:
    return "libusb_get_device_list failed";
#endif
  case SCANNER_DIAGNOSTIC_USB_NO_MATCHING_DEVICE:
    return "no matching openable USB device with bulk endpoints was found";
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  case SCANNER_DIAGNOSTIC_LIBUSB_RESET_FAILED:
    return "libusb_reset_device failed";
#endif
  case SCANNER_DIAGNOSTIC_USB_WRITE_TOO_LARGE:
    return "bulk write exceeds transport size limit";
  case SCANNER_DIAGNOSTIC_USB_READ_TOO_LARGE:
    return "bulk read exceeds transport size limit";
  case SCANNER_DIAGNOSTIC_USB_NEGATIVE_TIMEOUT:
    return "bulk transfer timeout is negative";
  case SCANNER_DIAGNOSTIC_USB_HOST_BUFFER_TOO_LARGE:
    return "bulk read exceeds transport host buffer limit";
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
  case SCANNER_DIAGNOSTIC_USBSCAN_ENUMERATION_FAILED:
    return "usbscan still-image device enumeration failed";
  case SCANNER_DIAGNOSTIC_USBSCAN_OPEN_FAILED:
    return "unable to open the usbscan device interface";
  case SCANNER_DIAGNOSTIC_USBSCAN_DESCRIPTOR_FAILED:
    return "usbscan device descriptor query failed";
  case SCANNER_DIAGNOSTIC_USBSCAN_PIPE_CONFIGURATION_FAILED:
    return "usbscan pipe configuration query failed";
  case SCANNER_DIAGNOSTIC_USBSCAN_TIMEOUT_FAILED:
    return "usbscan transfer timeout configuration failed";
  case SCANNER_DIAGNOSTIC_USBSCAN_BULK_READ_FAILED:
    return "usbscan bulk read failed";
  case SCANNER_DIAGNOSTIC_USBSCAN_BULK_WRITE_FAILED:
    return "usbscan bulk write failed";
  case SCANNER_DIAGNOSTIC_USBSCAN_BULK_TIMEOUT:
    return "usbscan bulk transfer timed out";
  case SCANNER_DIAGNOSTIC_USBSCAN_BULK_CANCELLED:
    return "operation cancelled by caller";
  case SCANNER_DIAGNOSTIC_USBSCAN_RESET_UNSUPPORTED:
    return "usbscan does not support device reset";
  case SCANNER_DIAGNOSTIC_USBSCAN_CANCEL_FAILED:
    return "usbscan cancellation request failed";
#endif
  case SCANNER_DIAGNOSTIC_INVALID_OUTPUT_VIEW_POINTER:
    return "output view pointer must not be null";
  case SCANNER_DIAGNOSTIC_INVALID_SCAN_OPTIONS_POINTER:
    return "scan options pointer must not be null";
  case SCANNER_DIAGNOSTIC_INVALID_IMAGE_VIEW_POINTER:
    return "image view pointer must not be null";
  case SCANNER_DIAGNOSTIC_INVALID_REQUIRED_SIZE_POINTER:
    return "required size pointer must not be null";
  case SCANNER_DIAGNOSTIC_INVALID_SHADING_OUTPUT_POINTER:
    return "shading output pointer must not be null";
  case SCANNER_DIAGNOSTIC_INVALID_AVAILABILITY_POINTER:
    return "availability pointer must not be null";
  case SCANNER_DIAGNOSTIC_INVALID_BUFFER_OUTPUT_POINTER:
    return "buffer output pointer must not be null";
  case SCANNER_DIAGNOSTIC_INVALID_DEVICE_INFO_OUTPUT_POINTER:
    return "device info output pointer must not be null";
  case SCANNER_DIAGNOSTIC_CODEC_FORMAT_INVALID:
    return "image codec format is invalid";
#if SCANNER_GPU_SUPPORTS_METAL
  case SCANNER_DIAGNOSTIC_GPU_METAL_DEVICE_UNAVAILABLE:
    return "Metal device is unavailable";
  case SCANNER_DIAGNOSTIC_GPU_METAL_QUEUE_FAILED:
    return "failed to create Metal command queue";
  case SCANNER_DIAGNOSTIC_GPU_METAL_LIBRARY_FAILED:
    return "failed to load Metal shader library";
  case SCANNER_DIAGNOSTIC_GPU_METAL_FUNCTION_MISSING:
    return "Metal shader function is missing";
  case SCANNER_DIAGNOSTIC_GPU_METAL_PIPELINE_CREATION_FAILED:
    return "failed to create Metal compute pipeline";
#endif
  case SCANNER_DIAGNOSTIC_SHADING_MAP_UNAVAILABLE:
    return "no shading map is available; run a scan first";
  }
  return "unknown diagnostic";
}

[[nodiscard]] auto usb_operation_name(const scanner_usb_operation operation) noexcept -> std::string_view {
  switch (operation) {
  case SCANNER_USB_OPERATION_NONE:
    return "none";
  case SCANNER_USB_OPERATION_INIT:
    return "init";
  case SCANNER_USB_OPERATION_DESCRIPTOR:
    return "descriptor";
  case SCANNER_USB_OPERATION_DEVICE_LIST:
    return "device_list";
  case SCANNER_USB_OPERATION_OPEN:
    return "open";
  case SCANNER_USB_OPERATION_RESET:
    return "reset";
  case SCANNER_USB_OPERATION_BULK_WRITE:
    return "bulk_write";
  case SCANNER_USB_OPERATION_BULK_READ:
    return "bulk_read";
  case SCANNER_USB_OPERATION_CANCEL:
    return "cancel";
  case SCANNER_USB_OPERATION_CLOSE:
    return "close";
  }
  return "unknown";
}

[[nodiscard]] auto usb_direction_name(const scanner_usb_direction direction) noexcept -> std::string_view {
  switch (direction) {
  case SCANNER_USB_DIRECTION_NONE:
    return "none";
  case SCANNER_USB_DIRECTION_READ:
    return "read";
  case SCANNER_USB_DIRECTION_WRITE:
    return "write";
  }
  return "unknown";
}

[[nodiscard]] auto format_core_error_text(const core::Error& error) -> std::string {
  std::string detail;
  std::visit(
    [&detail, &error]<typename Payload>(const Payload& payload) -> auto {
      using Value = std::decay_t<Payload>;
      if constexpr (std::is_same_v<Value, core::PathPayload>) {
        detail = std::format(": {}", payload.value);
      } else if constexpr (std::is_same_v<Value, core::SizePayload>) {
        detail = std::format(" (expected {}, actual {})", payload.expected, payload.actual);
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
      } else if constexpr (std::is_same_v<Value, core::LibusbPayload>) {
        detail = std::format(
          " (libusb {}, operation {})", payload.error_code, usb_operation_name(payload.operation));
#endif
      } else if constexpr (std::is_same_v<Value, core::UsbTransferPayload>) {
        detail = std::format(" (direction {}, timeout {} ms, transport error {})",
                             usb_direction_name(payload.direction),
                             payload.timeout_ms,
                             payload.error_code);
      } else if constexpr (std::is_same_v<Value, core::RangePayload>) {
        if (payload.bounded) {
          detail =
            std::format(" (value {}, range [{}, {}])", payload.value, payload.minimum, payload.maximum);
        } else {
          detail = std::format(" (value {})", payload.value);
        }
      } else if constexpr (std::is_same_v<Value, core::ImagePayload>) {
        detail = std::format(" (image {}x{}, channels {}, depth {})",
                             payload.width,
                             payload.height,
                             payload.channels,
                             payload.bit_depth);
      } else if constexpr (std::is_same_v<Value, core::ScanGeometryPayload>) {
        detail = std::format(" (dpi {}x{}, area ({},{}) {}x{})",
                             payload.x_dpi,
                             payload.y_dpi,
                             payload.left,
                             payload.top,
                             payload.width,
                             payload.height);
      } else if constexpr (std::is_same_v<Value, core::ProtocolPayload>) {
        detail = std::format(" (protocol command 0x{:02X}, expected 0x{:02X}, actual 0x{:02X})",
                             payload.command,
                             payload.expected,
                             payload.actual);
      } else if constexpr (std::is_same_v<Value, core::RowsPayload>) {
        detail = std::format(" (rows {}/{})", payload.received, payload.expected);
      } else if constexpr (std::is_same_v<Value, core::UsbDevicePayload>) {
        detail = std::format(
          " (USB expected {:04X}:{:04X}", payload.expected_vendor_id, payload.expected_product_id);
        if (payload.actual_vendor_id != 0 || payload.actual_product_id != 0) {
          detail +=
            std::format(", actual {:04X}:{:04X}", payload.actual_vendor_id, payload.actual_product_id);
        }
        detail += std::format(", last {} (transport error {})",
                              usb_operation_name(payload.last_operation),
                              payload.last_error_code);
        detail += ')';
      } else if constexpr (std::is_same_v<Value, core::PlatformErrorPayload>) {
        bool vulkan_diagnostic = false;
#if SCANNER_GPU_SUPPORTS_VULKAN
        vulkan_diagnostic = error.id >= SCANNER_DIAGNOSTIC_GPU_VULKAN_UNAVAILABLE &&
                            error.id <= SCANNER_DIAGNOSTIC_GPU_VULKAN_MEMORY_FAILED;
#endif
        detail = vulkan_diagnostic ? std::format(" (Vulkan result {})", payload.code)
                                   : std::format(" (platform error {})", payload.code);
      } else if constexpr (std::is_same_v<Value, core::AllowedValuesPayload>) {
        std::string allowed = "{";
        bool first = true;
        for (const auto value : payload.values) {
          if (!first) {
            allowed += ", ";
          }
          first = false;
          allowed += std::to_string(value);
        }
        allowed += '}';
        detail = std::format(" (value {}, allowed values {})", payload.value, allowed);
      }
    },
    error.payload);
  if (detail.empty()) {
    return std::format("{} [diagnostic {}]", diagnostic_message(error.id), std::to_underlying(error.id));
  }
  return std::format(
    "{}{} [diagnostic {}]", diagnostic_message(error.id), detail, std::to_underlying(error.id));
}

[[nodiscard]] auto to_cli_error(const core::Error& error) -> Error {
  return Error{.status = error.status, .message = format_core_error_text(error)};
}

auto print_error(const Error& error) -> int {
  std::println(stderr, "error [{}]: {}", status_name(error.status), error.message);
  return 1;
}

auto print_error(const core::Error& error) -> int {
  std::println(stderr, "error [{}]: {}", status_name(error.status), format_core_error_text(error));
  return 1;
}

auto output_path(const std::vector<std::string>& args) -> std::optional<std::filesystem::path> {
  if (const auto [found, value] = option_value(args, "--output"); found && value && !value->empty()) {
    return std::filesystem::path(*value);
  }
  return std::nullopt;
}

auto custom_papers_path(const std::filesystem::path& app_data_directory) -> std::filesystem::path {
  return app_data_directory / "custom-papers.v30";
}

auto source_name(const PaperSource source) -> std::string_view {
  switch (source) {
  case PaperSource::builtin:
    return "builtin";
  case PaperSource::system:
    return "system";
  case PaperSource::custom:
    return "custom";
  }
  return "unknown";
}

auto source_from_name(const std::string_view text) -> PaperSource {
  const auto normalized = lower_copy(trim_copy(text));
  if (normalized == "system") {
    return PaperSource::system;
  }
  if (normalized == "custom") {
    return PaperSource::custom;
  }
  return PaperSource::builtin;
}

[[nodiscard]] auto format_round_trip(const double value) -> std::string {
  return std::format("{}", value);
}

[[nodiscard]] auto format_display(const double value, const int precision) -> std::string {
  return std::format("{:.{}f}", value, precision);
}

auto validate_paper(const PaperSpec& paper) -> Result<void> {
  if (paper.id.empty() || paper.name.empty()) {
    return std::unexpected(
      Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "paper id and name must not be empty"});
  }
  if (auto valid = validate_paper_dimensions(paper.width_inches, paper.height_inches); !valid) {
    return valid;
  }
  return {};
}

auto parse_paper_dimension_token(const std::string_view token, PaperSpec& paper) -> Result<void> {
  const auto normalized = lower_copy(trim_copy(token));
  const auto separator = normalized.find_first_of("x×");
  if (separator == std::string::npos) {
    return std::unexpected(Error{
      .status = SCANNER_STATUS_INVALID_ARGUMENT,
      .message = "paper size must be WIDTHxHEIGHT with optional mm/in suffix",
    });
  }
  const auto left_text = trim_copy(std::string_view(normalized).substr(0, separator));
  auto right_text = trim_copy(std::string_view(normalized).substr(separator + 1));
  double scale = 1.0;
  auto const strip_suffix = [&](std::string& text, const std::string_view suffix) -> bool {
    if (text.size() >= suffix.size() && text.ends_with(suffix)) {
      text.resize(text.size() - suffix.size());
      return true;
    }
    return false;
  };
  if (strip_suffix(right_text, "mm")) {
    scale = 1.0 / core::defaults::kMillimetersPerInch;
  } else if (strip_suffix(right_text, "cm")) {
    scale = 1.0 / kCentimetersPerInch;
  } else {
    const bool has_inch_suffix = strip_suffix(right_text, "inches") || strip_suffix(right_text, "inch") ||
                                 strip_suffix(right_text, "in");
    if (!has_inch_suffix && !right_text.empty() && right_text.back() == '"') {
      right_text.pop_back();
    }
  }
  right_text = trim_copy(right_text);
  double width = 0.0;
  double height = 0.0;
  if (!parse_number_trimmed(left_text, width) || !parse_number_trimmed(right_text, height)) {
    return std::unexpected(
      Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "could not parse paper width and height"});
  }
  width *= scale;
  height *= scale;
  paper.width_inches = width;
  paper.height_inches = height;
  if (paper.source != PaperSource::builtin) {
    paper.source = PaperSource::custom;
  }
  if (paper.id.empty()) {
    paper.id = std::format("inline.{}x{}", format_round_trip(width), format_round_trip(height));
  }
  if (paper.name.empty()) {
    paper.name = std::format("{}×{} in", format_display(width, 2), format_display(height, 2));
  }
  return validate_paper(paper);
}

auto make_paper_from_map(const std::map<std::string, std::string>& values,
                         const std::string_view prefix,
                         const bool fallback_custom) -> PaperSpec {
  PaperSpec paper;
  paper.source = fallback_custom ? PaperSource::custom : PaperSource::builtin;
  if (const auto it = values.find(std::string(prefix) + "id"); it != values.end()) {
    paper.id = it->second;
  }
  if (const auto it = values.find(std::string(prefix) + "name"); it != values.end()) {
    paper.name = it->second;
  }
  if (const auto it = values.find(std::string(prefix) + "source"); it != values.end()) {
    paper.source = source_from_name(it->second);
  }
  if (const auto it = values.find(std::string(prefix) + "width_inches"); it != values.end()) {
    (void)parse_number_trimmed(it->second, paper.width_inches);
  }
  if (const auto it = values.find(std::string(prefix) + "height_inches"); it != values.end()) {
    (void)parse_number_trimmed(it->second, paper.height_inches);
  }
  return paper;
}

auto available_papers(const PlatformServices& services) -> std::vector<PaperSpec> {
  std::vector<PaperSpec> papers = builtin_papers();
  if (services.system_papers) {
    for (auto paper : services.system_papers()) {
      paper.source = PaperSource::system;
      if (const auto valid = validate_paper(paper); !valid) {
        continue;
      }
      papers.push_back(std::move(paper));
    }
  }
  if (services.app_data_directory) {
    for (auto paper : load_custom_papers(services.app_data_directory())) {
      if (const auto valid = validate_paper(paper); !valid) {
        continue;
      }
      papers.push_back(std::move(paper));
    }
  }
  return papers;
}

auto resolve_paper_token(const std::string_view token, const std::vector<PaperSpec>& catalog)
  -> Result<PaperSpec> {
  const auto normalized = lower_copy(trim_copy(token));
  for (const auto& paper : catalog) {
    if (lower_copy(paper.id) == normalized || lower_copy(paper.name) == normalized) {
      return paper;
    }
  }
  PaperSpec paper;
  paper.source = PaperSource::custom;
  if (auto parsed = parse_paper_dimension_token(token, paper); !parsed) {
    return std::unexpected(Error{
      .status = SCANNER_STATUS_INVALID_ARGUMENT,
      .message = "unknown paper '" + std::string(token) + "': " + parsed.error().message,
    });
  }
  return paper;
}

[[nodiscard]] auto paper_spec_from_defaults(const core::defaults::PaperDefaults& paper) -> PaperSpec {
  return PaperSpec{
    .id = std::string(paper.id),
    .name = std::string(paper.name),
    .width_inches = core::defaults::paper_mm_tenths_to_inches(paper.width_mm_tenths),
    .height_inches = core::defaults::paper_mm_tenths_to_inches(paper.height_mm_tenths),
    .source = PaperSource::builtin,
  };
}

struct ParsedScanOptions {
  ScanOptions scan;
  std::optional<PaperSpec> scan_paper{paper_spec_from_defaults(core::defaults::kDefaultScanPaper)};
  ColorMode output_mode{core::defaults::kPostprocessDefaults.output_color_mode};
  bool calibration_enabled{core::defaults::kPostprocessDefaults.calibration_enabled};
  double calibration_strength{core::defaults::kPostprocessDefaults.calibration_strength};
  GeometryOptions geometry{};
  PipelineOptions pipeline{};
  ProcessingBackend processing_backend{core::defaults::kProcessingBackend};
  bool ordered_dither{core::defaults::kPostprocessDefaults.ordered_dither};
  bool scan_width_explicit{false};
  bool scan_height_explicit{false};
  std::optional<PaperSpec> target_paper;
  std::uint32_t output_width{core::defaults::kPostprocessDefaults.output_width};
  std::uint32_t output_height{core::defaults::kPostprocessDefaults.output_height};
  bool scale_mode_explicit{false};
  std::optional<std::filesystem::path> raw_output;
  std::optional<std::filesystem::path> recipe_save;
  std::optional<std::filesystem::path> recipe_load;
  bool reference{false};
  std::optional<std::filesystem::path> firmware;
};

auto parse_recipe_paper(const std::map<std::string, std::string>& values,
                        const std::string_view prefix,
                        std::optional<PaperSpec>& target,
                        const bool custom) -> Result<void> {
  if (!values.contains(std::string(prefix) + "width_inches") &&
      !values.contains(std::string(prefix) + "height_inches")) {
    return {};
  }
  PaperSpec paper = make_paper_from_map(values, prefix, custom);
  if (auto valid = validate_paper(paper); !valid) {
    return valid;
  }
  target = std::move(paper);
  return {};
}

auto parse_tone_value(const std::string_view text, core::ChannelTone& tone) -> Result<void> {
  const auto parts = split_comma(text);
  if (parts.size() != kToneValueCount) {
    return std::unexpected(Error{
      .status = SCANNER_STATUS_INVALID_ARGUMENT,
      .message = "tone value must contain 5 comma-separated numbers",
    });
  }
  std::array<double, kToneValueCount> values{};
  for (std::size_t i = 0; i < kToneValueCount; ++i) {
    if (!parse_number_trimmed(parts.at(i), values.at(i))) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "invalid tone number"});
    }
  }
  tone = core::ChannelTone{
    .shadow_input = values.at(0),
    .highlight_input = values.at(1),
    .shadow_output = values.at(2),
    .highlight_output = values.at(3),
    .gamma = values.at(4),
  };
  return {};
}

auto parse_recipe_entries(std::istream& input) -> Result<std::map<std::string, std::string>> {
  std::map<std::string, std::string> values;
  std::string line;
  bool saw_magic = false;
  while (std::getline(input, line)) {
    const auto trimmed = trim_copy(line);
    if (trimmed.empty() || trimmed.front() == '#') {
      continue;
    }
    if (!saw_magic) {
      if (trimmed != kRecipeMagic) {
        return std::unexpected(
          Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "unrecognized recipe file header"});
      }
      saw_magic = true;
      continue;
    }
    const auto separator = trimmed.find('=');
    if (separator == std::string::npos) {
      continue;
    }
    values[trim_copy(std::string_view(trimmed).substr(0, separator))] =
      trim_copy(std::string_view(trimmed).substr(separator + 1));
  }
  if (!saw_magic) {
    return std::unexpected(Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "empty recipe file"});
  }
  return values;
}

class RecipeReader {
public:
  explicit RecipeReader(const std::map<std::string, std::string>& values) : values_(&values) {}

  [[nodiscard]] auto read_u32(const std::string_view key, std::uint32_t& target) const -> bool {
    const auto it = values_->find(std::string(key));
    if (it == values_->end()) {
      return true;
    }
    std::uint32_t parsed_value = 0;
    if (!parse_number_trimmed(it->second, parsed_value)) {
      return false;
    }
    target = parsed_value;
    return true;
  }

  [[nodiscard]] auto read_double(const std::string_view key, double& target) const -> bool {
    const auto it = values_->find(std::string(key));
    if (it == values_->end()) {
      return true;
    }
    double parsed_value = 0.0;
    if (!parse_number_trimmed(it->second, parsed_value)) {
      return false;
    }
    target = parsed_value;
    return true;
  }

  [[nodiscard]] auto read_bool(const std::string_view key, bool& target) const -> bool {
    const auto it = values_->find(std::string(key));
    if (it == values_->end()) {
      return true;
    }
    return parse_bool_token(it->second, target);
  }

  auto read_string(const std::string_view key, std::string& target) const -> void {
    if (const auto it = values_->find(std::string(key)); it != values_->end()) {
      target = it->second;
    }
  }

  [[nodiscard]] auto contains(const std::string_view key) const -> bool {
    return values_->contains(std::string(key));
  }

private:
  const std::map<std::string, std::string>* values_;
};

[[nodiscard]] auto load_recipe_scan_fields(const RecipeReader& reader, ParsedScanOptions& parsed)
  -> Result<void> {
  std::uint32_t dpi = parsed.scan.y_dpi;
  std::uint32_t depth =
    parsed.scan.bit_depth == BitDepth::eight ? core::detail::kEightBitDepth : core::detail::kSixteenBitDepth;
  std::uint32_t block_lines = parsed.scan.block_lines;
  parsed.scan_width_explicit = reader.contains("scan.width");
  parsed.scan_height_explicit = reader.contains("scan.height");
  const std::array fields{
    std::pair{std::string_view{"scan.dpi"}, &dpi},
    std::pair{std::string_view{"scan.depth"}, &depth},
    std::pair{std::string_view{"scan.left"}, &parsed.scan.left},
    std::pair{std::string_view{"scan.top"}, &parsed.scan.top},
    std::pair{std::string_view{"scan.width"}, &parsed.scan.width},
    std::pair{std::string_view{"scan.height"}, &parsed.scan.height},
    std::pair{std::string_view{"scan.block_lines"}, &block_lines},
  };
  for (const auto& [key, target] : fields) {
    if (!reader.read_u32(key, *target)) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "invalid numeric scan recipe field"});
    }
  }
  if (dpi == 0 || dpi > core::detail::kMaxScanCoordinate) {
    return std::unexpected(
      Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "recipe scan.dpi is out of range"});
  }
  parsed.scan.x_dpi = static_cast<std::uint16_t>(dpi);
  parsed.scan.y_dpi = static_cast<std::uint16_t>(dpi);
  if (depth != core::detail::kEightBitDepth && depth != core::detail::kSixteenBitDepth) {
    return std::unexpected(
      Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "recipe scan.depth must be 8 or 16"});
  }
  parsed.scan.bit_depth = depth == core::detail::kEightBitDepth ? BitDepth::eight : BitDepth::sixteen;
  if (block_lines == 0 || block_lines > core::detail::kMaxBlockLines) {
    return std::unexpected(Error{
      .status = SCANNER_STATUS_INVALID_ARGUMENT,
      .message = "recipe scan.block_lines must be in 1..255",
    });
  }
  parsed.scan.block_lines = static_cast<std::uint8_t>(block_lines);
  return {};
}

[[nodiscard]] auto load_recipe_output_fields(const RecipeReader& reader,
                                             const std::map<std::string, std::string>& values,
                                             ParsedScanOptions& parsed) -> Result<void> {
  std::string mode{recipe_color_mode_name(core::defaults::kPostprocessDefaults.output_color_mode)};
  reader.read_string("output.mode", mode);
  if (const auto normalized_mode = lower_copy(mode); normalized_mode == "rgb") {
    parsed.output_mode = ColorMode::rgb;
  } else if (normalized_mode == "gray" || normalized_mode == "grayscale") {
    parsed.output_mode = ColorMode::grayscale;
  } else if (normalized_mode == "binary") {
    parsed.output_mode = ColorMode::binary;
  } else {
    return std::unexpected(
      Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "invalid recipe output.mode"});
  }

  std::string processing_backend{core::processing_backend_name(core::defaults::kProcessingBackend)};
  reader.read_string("processing.backend", processing_backend);
  if (const auto normalized_backend = lower_copy(processing_backend); normalized_backend == "auto") {
    parsed.processing_backend = ProcessingBackend::automatic;
  } else if (normalized_backend == "cpu") {
    parsed.processing_backend = ProcessingBackend::cpu;
#if SCANNER_GPU_SUPPORTS_METAL
  } else if (normalized_backend == "metal") {
    parsed.processing_backend = ProcessingBackend::metal;
#endif
#if SCANNER_GPU_SUPPORTS_VULKAN
  } else if (normalized_backend == "vulkan") {
    parsed.processing_backend = ProcessingBackend::vulkan;
#endif
  } else {
    return std::unexpected(
      Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "invalid recipe processing.backend"});
  }

  if (!reader.read_bool("calibration.enabled", parsed.calibration_enabled)) {
    return std::unexpected(
      Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "invalid geometry recipe field"});
  }
  const std::array double_fields{
    std::pair{std::string_view{"calibration.strength"}, &parsed.calibration_strength},
    std::pair{std::string_view{"crop.left"}, &parsed.geometry.crop.left},
    std::pair{std::string_view{"crop.top"}, &parsed.geometry.crop.top},
    std::pair{std::string_view{"crop.width"}, &parsed.geometry.crop.width},
    std::pair{std::string_view{"crop.height"}, &parsed.geometry.crop.height},
  };
  for (const auto& [key, target] : double_fields) {
    if (!reader.read_double(key, *target)) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "invalid geometry recipe field"});
    }
  }
  const std::array uint_fields{
    std::pair{std::string_view{"output.width"}, &parsed.output_width},
    std::pair{std::string_view{"output.height"}, &parsed.output_height},
  };
  for (const auto& [key, target] : uint_fields) {
    if (!reader.read_u32(key, *target)) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "invalid geometry recipe field"});
    }
  }

  std::string scale_mode{recipe_scale_mode_name(core::defaults::kPostprocessDefaults.scale_mode)};
  reader.read_string("output.scale_mode", scale_mode);
  if (const auto normalized_scale = lower_copy(scale_mode); normalized_scale == "none") {
    parsed.geometry.scale_mode = ScaleMode::none;
  } else if (normalized_scale == "fit") {
    parsed.geometry.scale_mode = ScaleMode::fit;
  } else if (normalized_scale == "fill") {
    parsed.geometry.scale_mode = ScaleMode::fill;
  } else if (normalized_scale == "stretch") {
    parsed.geometry.scale_mode = ScaleMode::stretch;
  } else {
    return std::unexpected(
      Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "invalid recipe scale mode"});
  }

  if (auto result = parse_recipe_paper(values, "scan.paper.", parsed.scan_paper, true); !result) {
    return result;
  }
  return parse_recipe_paper(values, "output.paper.", parsed.target_paper, true);
}

[[nodiscard]] auto load_recipe_pipeline_fields(const RecipeReader& reader,
                                               const std::map<std::string, std::string>& values,
                                               ParsedScanOptions& parsed) -> Result<void> {
  const std::array double_fields{
    std::pair{std::string_view{"gamma"}, &parsed.pipeline.gamma},
    std::pair{std::string_view{"unsharp.amount"}, &parsed.pipeline.unsharp_amount},
    std::pair{std::string_view{"unsharp.radius"}, &parsed.pipeline.unsharp_radius},
    std::pair{std::string_view{"background.strength"},
              &parsed.pipeline.enhancement.background_normalization.strength},
    std::pair{std::string_view{"background.scale"},
              &parsed.pipeline.enhancement.background_normalization.scale},
    std::pair{std::string_view{"background.smoothing"},
              &parsed.pipeline.enhancement.background_normalization.smoothing},
    std::pair{std::string_view{"background.ink_protection"},
              &parsed.pipeline.enhancement.background_normalization.ink_protection},
    std::pair{std::string_view{"background.color_tolerance"},
              &parsed.pipeline.enhancement.background_normalization.color_tolerance},
    std::pair{std::string_view{"enhancement.descreen"}, &parsed.pipeline.enhancement.descreen},
    std::pair{std::string_view{"enhancement.dust_removal"}, &parsed.pipeline.enhancement.dust_removal},
    std::pair{std::string_view{"enhancement.backlight_correction"},
              &parsed.pipeline.enhancement.backlight_correction},
    std::pair{std::string_view{"enhancement.grain_reduction"}, &parsed.pipeline.enhancement.grain_reduction},
    std::pair{std::string_view{"enhancement.color_restoration"},
              &parsed.pipeline.enhancement.color_restoration},
    std::pair{std::string_view{"enhancement.auto_exposure"}, &parsed.pipeline.enhancement.auto_exposure},
    std::pair{std::string_view{"enhancement.ade"}, &parsed.pipeline.enhancement.ade},
    std::pair{std::string_view{"color.brightness"}, &parsed.pipeline.color_adjustments.brightness},
    std::pair{std::string_view{"color.contrast"}, &parsed.pipeline.color_adjustments.contrast},
    std::pair{std::string_view{"color.saturation"}, &parsed.pipeline.color_adjustments.saturation},
    std::pair{std::string_view{"color.balance_r"}, &parsed.pipeline.color_adjustments.color_balance.at(0)},
    std::pair{std::string_view{"color.balance_g"}, &parsed.pipeline.color_adjustments.color_balance.at(1)},
    std::pair{std::string_view{"color.balance_b"}, &parsed.pipeline.color_adjustments.color_balance.at(2)},
  };
  for (const auto& [key, target] : double_fields) {
    if (!reader.read_double(key, *target)) {
      return std::unexpected(Error{
        .status = SCANNER_STATUS_INVALID_ARGUMENT,
        .message = "invalid numeric post-process recipe field",
      });
    }
  }

  const std::array<std::string, 3> tone_keys{"tone.r", "tone.g", "tone.b"};
  for (std::size_t i = 0; i < tone_keys.size(); ++i) {
    if (const auto it = values.find(tone_keys.at(i)); it != values.end()) {
      if (auto result = parse_tone_value(it->second, parsed.pipeline.tone.at(i)); !result) {
        return result;
      }
    }
  }
  if (!reader.read_bool("output.ordered_dither", parsed.ordered_dither)) {
    return std::unexpected(
      Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "invalid recipe boolean"});
  }
  if (!reader.read_bool("background.enabled", parsed.pipeline.enhancement.background_normalization.enabled)) {
    return std::unexpected(
      Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "invalid recipe boolean"});
  }
  return {};
}

auto load_recipe_file(const std::filesystem::path& path, ParsedScanOptions& parsed) -> Result<void> {
  std::ifstream input(path);
  if (!input) {
    return std::unexpected(
      Error{.status = SCANNER_STATUS_IO, .message = "unable to open recipe file: " + path.string()});
  }
  auto values = parse_recipe_entries(input);
  if (!values) {
    return std::unexpected(values.error());
  }
  const RecipeReader reader(*values);
  if (auto result = load_recipe_scan_fields(reader, parsed); !result) {
    return result;
  }
  if (auto result = load_recipe_output_fields(reader, *values, parsed); !result) {
    return result;
  }
  return load_recipe_pipeline_fields(reader, *values, parsed);
}

auto save_recipe_file(const std::filesystem::path& path, const ParsedScanOptions& parsed) -> Result<void> {
  std::ofstream output(path, std::ios::trunc);
  if (!output) {
    return std::unexpected(
      Error{.status = SCANNER_STATUS_IO, .message = "unable to create recipe file: " + path.string()});
  }
  output << kRecipeMagic << '\n';
  output << "scan.dpi=" << parsed.scan.x_dpi << '\n';
  output << "scan.depth="
         << (parsed.scan.bit_depth == BitDepth::eight ? core::detail::kEightBitDepth
                                                      : core::detail::kSixteenBitDepth)
         << '\n';
  output << "scan.left=" << parsed.scan.left << '\n';
  output << "scan.top=" << parsed.scan.top << '\n';
  output << "scan.width=" << parsed.scan.width << '\n';
  output << "scan.height=" << parsed.scan.height << '\n';
  output << "scan.block_lines=" << static_cast<unsigned>(parsed.scan.block_lines) << '\n';
  if (parsed.scan_paper) {
    output << "scan.paper.id=" << parsed.scan_paper->id << '\n';
    output << "scan.paper.name=" << sanitize_field(parsed.scan_paper->name) << '\n';
    output << "scan.paper.source=" << source_name(parsed.scan_paper->source) << '\n';
    output << "scan.paper.width_inches=" << format_round_trip(parsed.scan_paper->width_inches) << '\n';
    output << "scan.paper.height_inches=" << format_round_trip(parsed.scan_paper->height_inches) << '\n';
  }
  output << "output.mode=" << recipe_color_mode_name(parsed.output_mode) << '\n';
  output << "processing.backend=" << core::processing_backend_name(parsed.processing_backend) << '\n';
  output << "calibration.enabled=" << (parsed.calibration_enabled ? 1 : 0) << '\n';
  output << "calibration.strength=" << format_round_trip(parsed.calibration_strength) << '\n';
  output << "crop.left=" << format_round_trip(parsed.geometry.crop.left) << '\n';
  output << "crop.top=" << format_round_trip(parsed.geometry.crop.top) << '\n';
  output << "crop.width=" << format_round_trip(parsed.geometry.crop.width) << '\n';
  output << "crop.height=" << format_round_trip(parsed.geometry.crop.height) << '\n';
  output << "output.scale_mode=" << recipe_scale_mode_name(parsed.geometry.scale_mode) << '\n';
  if (parsed.target_paper) {
    output << "output.paper.id=" << parsed.target_paper->id << '\n';
    output << "output.paper.name=" << sanitize_field(parsed.target_paper->name) << '\n';
    output << "output.paper.source=" << source_name(parsed.target_paper->source) << '\n';
    output << "output.paper.width_inches=" << format_round_trip(parsed.target_paper->width_inches) << '\n';
    output << "output.paper.height_inches=" << format_round_trip(parsed.target_paper->height_inches) << '\n';
    output << "output.width=0\noutput.height=0\n";
  } else {
    output << "output.width=" << parsed.output_width << '\n';
    output << "output.height=" << parsed.output_height << '\n';
  }
  output << "gamma=" << format_round_trip(parsed.pipeline.gamma) << '\n';
  output << "unsharp.amount=" << format_round_trip(parsed.pipeline.unsharp_amount) << '\n';
  output << "unsharp.radius=" << format_round_trip(parsed.pipeline.unsharp_radius) << '\n';
  output << "background.enabled=" << (parsed.pipeline.enhancement.background_normalization.enabled ? 1 : 0)
         << '\n';
  output << "background.strength="
         << format_round_trip(parsed.pipeline.enhancement.background_normalization.strength) << '\n';
  output << "background.scale="
         << format_round_trip(parsed.pipeline.enhancement.background_normalization.scale) << '\n';
  output << "background.smoothing="
         << format_round_trip(parsed.pipeline.enhancement.background_normalization.smoothing) << '\n';
  output << "background.ink_protection="
         << format_round_trip(parsed.pipeline.enhancement.background_normalization.ink_protection) << '\n';
  output << "background.color_tolerance="
         << format_round_trip(parsed.pipeline.enhancement.background_normalization.color_tolerance) << '\n';
  output << "enhancement.descreen=" << format_round_trip(parsed.pipeline.enhancement.descreen) << '\n';
  output << "enhancement.dust_removal=" << format_round_trip(parsed.pipeline.enhancement.dust_removal)
         << '\n';
  output << "enhancement.backlight_correction="
         << format_round_trip(parsed.pipeline.enhancement.backlight_correction) << '\n';
  output << "enhancement.grain_reduction=" << format_round_trip(parsed.pipeline.enhancement.grain_reduction)
         << '\n';
  output << "enhancement.color_restoration="
         << format_round_trip(parsed.pipeline.enhancement.color_restoration) << '\n';
  output << "enhancement.auto_exposure=" << format_round_trip(parsed.pipeline.enhancement.auto_exposure)
         << '\n';
  output << "enhancement.ade=" << format_round_trip(parsed.pipeline.enhancement.ade) << '\n';
  output << "color.brightness=" << format_round_trip(parsed.pipeline.color_adjustments.brightness) << '\n';
  output << "color.contrast=" << format_round_trip(parsed.pipeline.color_adjustments.contrast) << '\n';
  output << "color.saturation=" << format_round_trip(parsed.pipeline.color_adjustments.saturation) << '\n';
  output << "color.balance_r=" << format_round_trip(parsed.pipeline.color_adjustments.color_balance.at(0))
         << '\n';
  output << "color.balance_g=" << format_round_trip(parsed.pipeline.color_adjustments.color_balance.at(1))
         << '\n';
  output << "color.balance_b=" << format_round_trip(parsed.pipeline.color_adjustments.color_balance.at(2))
         << '\n';
  const auto write_tone = [&](const char* key, const core::ChannelTone& tone) -> void {
    output << key << '=' << format_round_trip(tone.shadow_input) << ','
           << format_round_trip(tone.highlight_input) << ',' << format_round_trip(tone.shadow_output) << ','
           << format_round_trip(tone.highlight_output) << ',' << format_round_trip(tone.gamma) << '\n';
  };
  write_tone("tone.r", parsed.pipeline.tone.at(0));
  write_tone("tone.g", parsed.pipeline.tone.at(1));
  write_tone("tone.b", parsed.pipeline.tone.at(2));
  output << "output.ordered_dither=" << (parsed.ordered_dither ? 1 : 0) << '\n';
  output.close();
  if (!output) {
    return std::unexpected(Error{.status = SCANNER_STATUS_IO, .message = "failed while writing recipe file"});
  }
  return {};
}

auto parse_positive_u32(const std::optional<std::string>& value) -> std::optional<std::uint32_t> {
  if (!value || value->empty()) {
    return std::nullopt;
  }
  std::uint32_t parsed_value = 0;
  if (!parse_number_trimmed(*value, parsed_value) || parsed_value == 0) {
    return std::nullopt;
  }
  return parsed_value;
}

auto parse_output_size_token(const std::string_view text, std::uint32_t& width, std::uint32_t& height)
  -> bool {
  const auto normalized = lower_copy(trim_copy(text));
  const auto separator = normalized.find_first_of("x×");
  if (separator == std::string::npos) {
    return false;
  }
  const auto left = trim_copy(std::string_view(normalized).substr(0, separator));
  const auto right = trim_copy(std::string_view(normalized).substr(separator + 1));
  return parse_number_trimmed(left, width) && parse_number_trimmed(right, height) && width > 0 && height > 0;
}

auto parse_scale_mode(const std::string_view text, ScaleMode& mode) -> bool {
  if (const auto normalized = lower_copy(trim_copy(text)); normalized == "none") {
    mode = ScaleMode::none;
  } else if (normalized == "fit") {
    mode = ScaleMode::fit;
  } else if (normalized == "fill") {
    mode = ScaleMode::fill;
  } else if (normalized == "stretch") {
    mode = ScaleMode::stretch;
  } else {
    return false;
  }
  return true;
}

auto parse_four_doubles(const std::optional<std::string>& value) -> std::optional<std::array<double, 4>> {
  if (!value) {
    return std::nullopt;
  }
  const auto parts = split_comma(*value);
  if (parts.size() != 4) {
    return std::nullopt;
  }
  std::array<double, 4> result{};
  for (std::size_t i = 0; i < 4; ++i) {
    if (!parse_number_trimmed(parts.at(i), result.at(i))) {
      return std::nullopt;
    }
  }
  return result;
}

auto parse_three_doubles(const std::optional<std::string>& value) -> std::optional<std::array<double, 3>> {
  if (!value) {
    return std::nullopt;
  }
  const auto parts = split_comma(*value);
  if (parts.size() != 3) {
    return std::nullopt;
  }
  std::array<double, 3> result{};
  for (std::size_t i = 0; i < 3; ++i) {
    if (!parse_number_trimmed(parts.at(i), result.at(i))) {
      return std::nullopt;
    }
  }
  return result;
}

// Flat dispatch mirrors the documented CLI options.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
auto parse_scan_arguments(const std::vector<std::string>& args,
                          const PlatformServices& services,
                          ParsedScanOptions& parsed) -> Result<void> {
  const auto catalog = available_papers(services);
  if (const auto [found, value] = option_value(args, "--recipe-load"); found) {
    if (!value || value->empty()) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "--recipe-load requires a path"});
    }
    parsed.recipe_load = std::filesystem::path(*value);
    if (auto load_result = load_recipe_file(*parsed.recipe_load, parsed); !load_result) {
      return load_result;
    }
  }

  const bool cli_width_set = option_value(args, "--width").found;
  const bool cli_height_set = option_value(args, "--height").found;
  if (const auto [found, value] = option_value(args, "--width"); found) {
    const auto parsed_value = parse_positive_u32(value);
    if (!parsed_value) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "--width requires a positive integer"});
    }
    parsed.scan.width = *parsed_value;
  }
  if (const auto [found, value] = option_value(args, "--height"); found) {
    const auto parsed_value = parse_positive_u32(value);
    if (!parsed_value) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "--height requires a positive integer"});
    }
    parsed.scan.height = *parsed_value;
  }
  if (const auto [found, value] = option_value(args, "--left"); found) {
    std::uint32_t parsed_value = 0;
    if (!value || !parse_number_trimmed(*value, parsed_value)) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "--left requires an unsigned integer"});
    }
    parsed.scan.left = parsed_value;
  }
  if (const auto [found, value] = option_value(args, "--top"); found) {
    std::uint32_t parsed_value = 0;
    if (!value || !parse_number_trimmed(*value, parsed_value)) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "--top requires an unsigned integer"});
    }
    parsed.scan.top = parsed_value;
  }
  if (const auto [found, value] = option_value(args, "--dpi"); found) {
    std::uint32_t parsed_value = 0;
    if (!value || !parse_number_trimmed(*value, parsed_value) || parsed_value == 0 ||
        parsed_value > core::detail::kMaxScanCoordinate) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "--dpi requires a value in 1..65535"});
    }
    parsed.scan.x_dpi = static_cast<std::uint16_t>(parsed_value);
    parsed.scan.y_dpi = static_cast<std::uint16_t>(parsed_value);
  }
  if (const auto [found, value] = option_value(args, "--depth"); found) {
    std::uint32_t parsed_value = 0;
    if (!value || !parse_number_trimmed(*value, parsed_value) ||
        (parsed_value != core::detail::kEightBitDepth && parsed_value != core::detail::kSixteenBitDepth)) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "--depth must be 8 or 16"});
    }
    parsed.scan.bit_depth =
      parsed_value == core::detail::kEightBitDepth ? BitDepth::eight : BitDepth::sixteen;
  }
  if (const auto [found, value] = option_value(args, "--block-lines"); found) {
    std::uint32_t parsed_value = 0;
    if (!value || !parse_number_trimmed(*value, parsed_value) || parsed_value == 0 ||
        parsed_value > core::detail::kMaxBlockLines) {
      return std::unexpected(Error{
        .status = SCANNER_STATUS_INVALID_ARGUMENT,
        .message = "--block-lines requires a value in 1..255",
      });
    }
    parsed.scan.block_lines = static_cast<std::uint8_t>(parsed_value);
  }
  if (const auto [found, value] = option_value(args, "--paper"); found) {
    if (!value || value->empty()) {
      return std::unexpected(Error{
        .status = SCANNER_STATUS_INVALID_ARGUMENT,
        .message = "--paper requires an ID or WIDTHxHEIGHT",
      });
    }
    auto resolved = resolve_paper_token(*value, catalog);
    if (!resolved) {
      return std::unexpected(resolved.error());
    }
    parsed.scan_paper = *resolved;
    parsed.scan_width_explicit = false;
    parsed.scan_height_explicit = false;
  }
  if (const auto [found, value] = option_value(args, "--mode"); found) {
    if (!value) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "--mode requires rgb, gray, or binary"});
    }
    if (const auto normalized = lower_copy(*value); normalized == "rgb") {
      parsed.output_mode = ColorMode::rgb;
    } else if (normalized == "gray" || normalized == "grayscale") {
      parsed.output_mode = ColorMode::grayscale;
    } else if (normalized == "binary") {
      parsed.output_mode = ColorMode::binary;
    } else {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "unknown --mode value"});
    }
  }
  if (const auto [found, value] = option_value(args, "--calibration"); found) {
    if (!value || !parse_bool_token(*value, parsed.calibration_enabled)) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "--calibration must be on or off"});
    }
  }
  if (has_flag(args, "--no-calibration")) {
    parsed.calibration_enabled = false;
  }
  if (const auto [found, value] = option_value(args, "--processing"); found) {
    if (!value) {
      return std::unexpected(Error{
        .status = SCANNER_STATUS_INVALID_ARGUMENT,
        .message = std::format("--processing requires {}", processing_backend_choices()),
      });
    }
    if (const auto normalized = lower_copy(trim_copy(*value)); normalized == "auto") {
      parsed.processing_backend = ProcessingBackend::automatic;
    } else if (normalized == "cpu") {
      parsed.processing_backend = ProcessingBackend::cpu;
#if SCANNER_GPU_SUPPORTS_METAL
    } else if (normalized == "metal") {
      parsed.processing_backend = ProcessingBackend::metal;
#endif
#if SCANNER_GPU_SUPPORTS_VULKAN
    } else if (normalized == "vulkan") {
      parsed.processing_backend = ProcessingBackend::vulkan;
#endif
    } else {
      return std::unexpected(Error{
        .status = SCANNER_STATUS_INVALID_ARGUMENT,
        .message = std::format("--processing requires {}", processing_backend_choices()),
      });
    }
  }
  if (const auto [found, value] = option_value(args, "--calibration-strength"); found) {
    double parsed_value = 0.0;
    if (!value || !parse_number_trimmed(*value, parsed_value) || parsed_value < 0.0 || parsed_value > 1.0) {
      return std::unexpected(Error{
        .status = SCANNER_STATUS_INVALID_ARGUMENT,
        .message = "--calibration-strength must be in [0, 1]",
      });
    }
    parsed.calibration_strength = parsed_value;
  }
  if (const auto [found, value] = option_value(args, "--crop"); found) {
    const auto crop = parse_four_doubles(value);
    if (!crop) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "--crop requires LEFT,TOP,WIDTH,HEIGHT"});
    }
    parsed.geometry.crop = core::NormalizedCrop{
      .left = crop->at(0),
      .top = crop->at(1),
      .width = crop->at(2),
      .height = crop->at(3),
    };
  }
  if (const auto [found, value] = option_value(args, "--target-paper"); found) {
    if (!value || value->empty()) {
      return std::unexpected(Error{
        .status = SCANNER_STATUS_INVALID_ARGUMENT,
        .message = "--target-paper requires an ID or WIDTHxHEIGHT",
      });
    }
    auto resolved = resolve_paper_token(*value, catalog);
    if (!resolved) {
      return std::unexpected(resolved.error());
    }
    parsed.target_paper = *resolved;
    parsed.output_width = 0;
    parsed.output_height = 0;
  }
  if (const auto [found, value] = option_value(args, "--output-size"); found) {
    if (!value || !parse_output_size_token(*value, parsed.output_width, parsed.output_height)) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "--output-size requires WIDTHxHEIGHT"});
    }
    parsed.target_paper.reset();
  }
  if (const auto [found, value] = option_value(args, "--scale-mode"); found) {
    if (!value || !parse_scale_mode(*value, parsed.geometry.scale_mode)) {
      return std::unexpected(Error{
        .status = SCANNER_STATUS_INVALID_ARGUMENT,
        .message = "--scale-mode must be fit, fill, or stretch",
      });
    }
    parsed.scale_mode_explicit = true;
  }

  const auto parse_unit_option = [&](const std::string_view name, double& target) -> bool {
    const auto [found, value] = option_value(args, name);
    if (!found) {
      return true;
    }
    double parsed_value = 0.0;
    if (!value || !parse_number_trimmed(*value, parsed_value) || parsed_value < 0.0 || parsed_value > 1.0) {
      return false;
    }
    target = parsed_value;
    return true;
  };
  if (const auto [found, value] = option_value(args, "--background-normalization"); found) {
    if (!value || value->empty()) {
      return std::unexpected(Error{
        .status = SCANNER_STATUS_INVALID_ARGUMENT,
        .message = "--background-normalization requires on, off, or a strength in [0, 1]",
      });
    }
    const auto normalized = lower_copy(trim_copy(*value));
    auto& background = parsed.pipeline.enhancement.background_normalization;
    if (normalized == "on" || normalized == "true") {
      background.enabled = true;
    } else if (normalized == "off" || normalized == "false") {
      background.enabled = false;
    } else {
      double parsed_value = 0.0;
      if (!parse_number_trimmed(*value, parsed_value) || !std::isfinite(parsed_value) || parsed_value < 0.0 ||
          parsed_value > 1.0) {
        return std::unexpected(Error{
          .status = SCANNER_STATUS_INVALID_ARGUMENT,
          .message = "--background-normalization requires on, off, or a strength in [0, 1]",
        });
      }
      background.enabled = parsed_value > 0.0;
      if (parsed_value > 0.0) {
        background.strength = parsed_value;
      }
    }
  }
  if (has_flag(args, "--no-background-normalization")) {
    parsed.pipeline.enhancement.background_normalization.enabled = false;
  }
  if (const auto [found, value] = option_value(args, "--background-scale"); found) {
    double parsed_value = 0.0;
    if (!value || !parse_number_trimmed(*value, parsed_value) || !std::isfinite(parsed_value) ||
        parsed_value < core::detail::kBackgroundTileScaleMin ||
        parsed_value > core::detail::kBackgroundTileScaleMax) {
      return std::unexpected(Error{
        .status = SCANNER_STATUS_INVALID_ARGUMENT,
        .message = "--background-scale must be in [0.5, 2]",
      });
    }
    parsed.pipeline.enhancement.background_normalization.scale = parsed_value;
  }
  if (!parse_unit_option("--background-normalization-strength",
                         parsed.pipeline.enhancement.background_normalization.strength) ||
      !parse_unit_option("--background-smoothing",
                         parsed.pipeline.enhancement.background_normalization.smoothing) ||
      !parse_unit_option("--background-ink-protection",
                         parsed.pipeline.enhancement.background_normalization.ink_protection) ||
      !parse_unit_option("--background-color-tolerance",
                         parsed.pipeline.enhancement.background_normalization.color_tolerance) ||
      !parse_unit_option("--descreen", parsed.pipeline.enhancement.descreen) ||
      !parse_unit_option("--dust-removal", parsed.pipeline.enhancement.dust_removal) ||
      !parse_unit_option("--backlight-correction", parsed.pipeline.enhancement.backlight_correction) ||
      !parse_unit_option("--grain-reduction", parsed.pipeline.enhancement.grain_reduction) ||
      !parse_unit_option("--color-restoration", parsed.pipeline.enhancement.color_restoration) ||
      !parse_unit_option("--auto-exposure", parsed.pipeline.enhancement.auto_exposure) ||
      !parse_unit_option("--ade", parsed.pipeline.enhancement.ade)) {
    return std::unexpected(
      Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "enhancement strengths must be in [0, 1]"});
  }
  if (const auto [found, value] = option_value(args, "--gamma"); found) {
    double parsed_value = 0.0;
    if (!value || !parse_number_trimmed(*value, parsed_value) || !(parsed_value > 0.0) ||
        !std::isfinite(parsed_value)) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "--gamma must be positive"});
    }
    parsed.pipeline.gamma = parsed_value;
  }
  if (const auto [found, value] = option_value(args, "--sharpen"); found) {
    double parsed_value = 0.0;
    if (!value || !parse_number_trimmed(*value, parsed_value) || !(parsed_value >= 0.0) ||
        !std::isfinite(parsed_value)) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "--sharpen must be non-negative"});
    }
    parsed.pipeline.unsharp_amount = parsed_value;
  }
  if (const auto [found, value] = option_value(args, "--sharpen-radius"); found) {
    double parsed_value = 0.0;
    if (!value || !parse_number_trimmed(*value, parsed_value) || !(parsed_value > 0.0) ||
        parsed_value > core::detail::kUnsharpRadiusMax) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "--sharpen-radius must be in (0, 64]"});
    }
    parsed.pipeline.unsharp_radius = parsed_value;
  }
  const auto parse_bipolar_option = [&](const std::string_view name, double& target) -> bool {
    const auto [found, value] = option_value(args, name);
    if (!found) {
      return true;
    }
    double parsed_value = 0.0;
    if (!value || !parse_number_trimmed(*value, parsed_value) || parsed_value < -1.0 || parsed_value > 1.0) {
      return false;
    }
    target = parsed_value;
    return true;
  };
  if (!parse_bipolar_option("--brightness", parsed.pipeline.color_adjustments.brightness) ||
      !parse_bipolar_option("--contrast", parsed.pipeline.color_adjustments.contrast) ||
      !parse_bipolar_option("--saturation", parsed.pipeline.color_adjustments.saturation)) {
    return std::unexpected(Error{
      .status = SCANNER_STATUS_INVALID_ARGUMENT,
      .message = "color adjustment values must be in [-1, 1]",
    });
  }
  if (const auto [found, value] = option_value(args, "--color-balance"); found) {
    const auto balance = parse_three_doubles(value);
    if (!balance ||
        !std::ranges::all_of(*balance, [](const double v) -> bool { return v >= -1.0 && v <= 1.0; })) {
      return std::unexpected(Error{
        .status = SCANNER_STATUS_INVALID_ARGUMENT,
        .message = "--color-balance requires R,G,B in [-1, 1]",
      });
    }
    parsed.pipeline.color_adjustments.color_balance = *balance;
  }
  constexpr std::array<std::pair<std::string_view, std::size_t>, 3> tone_options{
    {{"--tone-r", 0}, {"--tone-g", 1}, {"--tone-b", 2}},
  };
  for (const auto& [name, index] : tone_options) {
    if (const auto [found, value] = option_value(args, name); found) {
      if (!value) {
        return std::unexpected(Error{
          .status = SCANNER_STATUS_INVALID_ARGUMENT,
          .message = "tone option requires five comma-separated numbers",
        });
      }
      if (auto result = parse_tone_value(*value, parsed.pipeline.tone.at(index)); !result) {
        return result;
      }
    }
  }
  parsed.ordered_dither = has_flag(args, "--ordered");
  if (const auto [found, value] = option_value(args, "--raw-output"); found) {
    if (!value || value->empty()) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "--raw-output requires a path"});
    }
    parsed.raw_output = std::filesystem::path(*value);
  }
  if (const auto [found, value] = option_value(args, "--recipe-save"); found) {
    if (!value || value->empty()) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "--recipe-save requires a path"});
    }
    parsed.recipe_save = std::filesystem::path(*value);
  }
  parsed.reference = has_flag(args, "--reference");
  if (const auto [found, value] = option_value(args, "--firmware"); found) {
    if (!value || value->empty()) {
      return std::unexpected(
        Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "--firmware requires a path"});
    }
    parsed.firmware = std::filesystem::path(*value);
  }

  if (parsed.scan_paper) {
    if (!cli_width_set && !parsed.scan_width_explicit) {
      parsed.scan.width = static_cast<std::uint32_t>(
        std::max(1L, std::lround(parsed.scan_paper->width_inches * static_cast<double>(parsed.scan.x_dpi))));
    }
    if (!cli_height_set && !parsed.scan_height_explicit) {
      parsed.scan.height = static_cast<std::uint32_t>(
        std::max(1L, std::lround(parsed.scan_paper->height_inches * static_cast<double>(parsed.scan.x_dpi))));
    }
  }
  if (parsed.target_paper) {
    parsed.output_width = static_cast<std::uint32_t>(
      std::max(1L, std::lround(parsed.target_paper->width_inches * static_cast<double>(parsed.scan.x_dpi))));
    parsed.output_height = static_cast<std::uint32_t>(
      std::max(1L, std::lround(parsed.target_paper->height_inches * static_cast<double>(parsed.scan.x_dpi))));
  }
  if (parsed.output_width == 0 && parsed.output_height == 0 && parsed.scale_mode_explicit) {
    return std::unexpected(Error{
      .status = SCANNER_STATUS_INVALID_ARGUMENT,
      .message = "--scale-mode requires --target-paper or --output-size",
    });
  }
  if ((parsed.output_width == 0 || parsed.output_height == 0) &&
      (parsed.output_width != 0 || parsed.output_height != 0)) {
    return std::unexpected(Error{
      .status = SCANNER_STATUS_INVALID_ARGUMENT,
      .message = "output dimensions must both be positive",
    });
  }

  if (parsed.output_width > 0 || parsed.output_height > 0) {
    if (parsed.geometry.scale_mode == ScaleMode::none) {
      parsed.geometry.scale_mode = ScaleMode::fill;
    }
    parsed.geometry.output_width = parsed.output_width;
    parsed.geometry.output_height = parsed.output_height;
  } else {
    parsed.geometry.output_width = 0;
    parsed.geometry.output_height = 0;
    parsed.geometry.scale_mode = ScaleMode::none;
  }
  if (auto dims = scanner::core::pipeline_output_size(parsed.scan.width, parsed.scan.height, parsed.geometry);
      !dims) {
    return std::unexpected(to_cli_error(dims.error()));
  }
  return {};
}

auto run_list(const std::vector<std::string>& args, const PlatformServices& services) -> int {
  if (!validate_arguments(args, {"--reference"}, {})) {
    return 1;
  }
  const bool reference = has_flag(args, "--reference");
  const auto backend = selected_real_transport_backend(services);
  if (!backend || !services.enumerate_devices) {
    std::println(stderr, "error: native transport backend is not available");
    return 1;
  }
  const auto devices =
    services.enumerate_devices(*backend,
                               core::detail::kV30SeVendorId,
                               reference ? core::detail::kReferenceProductId : core::detail::kV30SeProductId);
  if (!devices) {
    return print_error(devices.error());
  }
  if (devices->empty()) {
    std::println("No matching USB scanner visible (VID {:04X}, PID {:04X}).",
                 core::detail::kV30SeVendorId,
                 reference ? core::detail::kReferenceProductId : core::detail::kV30SeProductId);
    return 0;
  }
  for (const auto& device : *devices) {
    std::println("VID:PID {:04X}:{:04X} bus={} address={} interface={} bulk_in=0x{:02X} bulk_out=0x{:02X} "
                 "product=\"{}\" serial=\"{}\"",
                 device.vendor_id,
                 device.product_id,
                 static_cast<unsigned>(device.bus_number),
                 static_cast<unsigned>(device.address),
                 static_cast<unsigned>(device.interface_number),
                 static_cast<unsigned>(device.bulk_in_endpoint),
                 static_cast<unsigned>(device.bulk_out_endpoint),
                 device.product,
                 device.serial);
  }
  return 0;
}

auto run_info(const std::vector<std::string>& args, const PlatformServices& services) -> int {
  if (!validate_arguments(args, {"--reference"}, {"--firmware"})) {
    return 1;
  }
  const bool reference = has_flag(args, "--reference");
  DriverOptions options;
  options.allow_reference_hardware = reference;
  if (const auto [found, value] = option_value(args, "--firmware"); found) {
    if (!value || value->empty()) {
      std::println(stderr, "--firmware requires a file path");
      return 1;
    }
    options.firmware_path = std::filesystem::path(*value);
  }
  std::println("Configured capability: {}, PID 0x{:04X}",
               reference ? "GT-F720 reference" : "Perfection V30 SE",
               reference ? core::detail::kReferenceProductId : core::detail::kV30SeProductId);
  const auto backend = selected_real_transport_backend(services);
  if (!backend || !services.create_transport) {
    std::println(stderr, "error: native transport backend is not available");
    return 1;
  }
  auto transport = services.create_transport(*backend);
  if (!transport) {
    std::println(stderr, "error: transport backend returned null");
    return 1;
  }
  const V30SeDevice device(std::move(transport), options);
  if (const auto opened = device.open(); !opened) {
    return print_error(opened.error());
  }
  const auto& caps = device.capabilities();
  std::println("{} VID:PID 04B8:{:04X} model=0x{:02X} optical={} dpi",
               caps.name,
               caps.product_id,
               caps.model_id,
               caps.optical_dpi);
  const auto& [firmware_loaded,
               status_byte,
               status_byte2,
               counter_query_mode,
               maintenance_counter,
               info_block] = device.status();
  const char* counter_mode =
    counter_query_mode == core::CounterQueryMode::status_1e86 ? "status_1e86" : "ack_1b25";
  std::println("status_byte=0x{:02X} status_byte2=0x{:02X} counter_query_mode={} firmware_loaded={} "
               "maintenance_counter=0x{:08X}",
               static_cast<unsigned>(status_byte),
               static_cast<unsigned>(status_byte2),
               counter_mode,
               firmware_loaded ? 1 : 0,
               maintenance_counter);
  std::print("info_block=");
  for (const auto value : info_block) {
    std::print("{:02X}", static_cast<unsigned>(std::to_integer<std::uint8_t>(value)));
  }
  std::println();
  std::println(
    "info_block_24_26={:02X} {:02X} {:02X}",
    static_cast<unsigned>(std::to_integer<std::uint8_t>(info_block.at(core::detail::kDeviceInfoColorOffset))),
    static_cast<unsigned>(
      std::to_integer<std::uint8_t>(info_block.at(core::detail::kDeviceInfoDataFormatOffset))),
    static_cast<unsigned>(
      std::to_integer<std::uint8_t>(info_block.at(core::detail::kDeviceInfoCalibrationSelectorOffset))));
  return 0;
}

auto run_scan(const std::vector<std::string>& args,
              const PlatformServices& services,
              const scanner_transport_backend backend) -> int {
  if (!validate_arguments(args,
                          {"--ordered", "--reference", "--no-calibration", "--no-background-normalization"},
                          {
                            "--output",
                            "--width",
                            "--height",
                            "--left",
                            "--top",
                            "--dpi",
                            "--mode",
                            "--processing",
                            "--depth",
                            "--block-lines",
                            "--paper",
                            "--target-paper",
                            "--output-size",
                            "--scale-mode",
                            "--crop",
                            "--calibration",
                            "--calibration-strength",
                            "--gamma",
                            "--sharpen",
                            "--sharpen-radius",
                            "--background-normalization",
                            "--background-normalization-strength",
                            "--background-scale",
                            "--background-smoothing",
                            "--background-ink-protection",
                            "--background-color-tolerance",
                            "--descreen",
                            "--dust-removal",
                            "--backlight-correction",
                            "--grain-reduction",
                            "--color-restoration",
                            "--auto-exposure",
                            "--ade",
                            "--brightness",
                            "--contrast",
                            "--saturation",
                            "--color-balance",
                            "--tone-r",
                            "--tone-g",
                            "--tone-b",
                            "--raw-output",
                            "--recipe-save",
                            "--recipe-load",
                            "--firmware",
                          })) {
    return 1;
  }
  const auto destination = output_path(args);
  if (!destination) {
    std::println(stderr, "--output FILE is required");
    return 1;
  }
  const auto output_format = core::output_format_from_path(*destination);
  if (!output_format) {
    return print_error(output_format.error());
  }
  ParsedScanOptions parsed;
  if (auto parse_result = parse_scan_arguments(args, services, parsed); !parse_result) {
    return print_error(parse_result.error());
  }
  if (parsed.raw_output) {
    if (const auto raw_format = core::output_format_from_path(*parsed.raw_output); !raw_format) {
      return print_error(raw_format.error());
    }
  }

  DriverOptions driver_options;
  driver_options.allow_reference_hardware = parsed.reference;
  if (parsed.firmware) {
    driver_options.firmware_path = *parsed.firmware;
  }

  if (!has_transport_backend(services, backend) || !services.create_transport) {
    std::println(stderr, "error: requested transport backend is not available");
    return 1;
  }
  std::shared_ptr<core::Transport> transport = services.create_transport(backend);
  if (!transport) {
    std::println(stderr, "error: transport backend returned null");
    return 1;
  }

  ScanOptions capture_options = parsed.scan;
  capture_options.mode = ColorMode::rgb;

  V30SeDevice device(std::move(transport), driver_options);
  if (const auto opened = device.open(); !opened) {
    return print_error(opened.error());
  }

  int last_reported_percent = -1;
  auto raw_image = device.scan(capture_options, [&](const ScanProgress& progress) -> void {
    if (const int percent = static_cast<int>(progress.fraction * 100.0);
        percent >= last_reported_percent + kProgressReportStepPercent ||
        progress.rows_received == progress.total_rows) {
      last_reported_percent = percent;
      std::println(stderr, "scan progress {}%", percent);
      // Progress output is best-effort and must not change the scan result.
      static_cast<void>(std::fflush(stderr));
    }
  });
  if (!raw_image) {
    return print_error(raw_image.error());
  }

  if (parsed.raw_output) {
    const auto raw_format = core::output_format_from_path(*parsed.raw_output).value();
    if (const auto written = scanner::core::write_image(*parsed.raw_output, *raw_image, raw_format);
        !written) {
      return print_error(written.error());
    }
    std::println("wrote raw {} ({}x{}, uncalibrated RGB machine output)",
                 parsed.raw_output->string(),
                 raw_image->width,
                 raw_image->height);
  }

  PipelineOptions pipeline = parsed.pipeline;
  pipeline.geometry = parsed.geometry;
  pipeline.calibration_enabled = parsed.calibration_enabled;
  pipeline.calibration_strength = parsed.calibration_strength;
  if (const auto& shading = device.last_shading_map(); shading) {
    pipeline.shading_map = *shading;
  }
  pipeline.output_color_mode = parsed.output_mode;
  pipeline.ordered_dither = parsed.ordered_dither;

  auto processed = scanner::core::apply_image_pipeline_with_backend(
    std::move(*raw_image), pipeline, parsed.processing_backend);
  if (!processed) {
    return print_error(processed.error());
  }
  if (const auto written = scanner::core::write_image(*destination, processed->image, *output_format);
      !written) {
    return print_error(written.error());
  }
  std::println("wrote {} ({}x{}, backend {})",
               destination->string(),
               processed->image.width,
               processed->image.height,
               core::processing_backend_name(processed->backend_used));
  if (parsed.recipe_save) {
    if (const auto saved = save_recipe_file(*parsed.recipe_save, parsed); !saved) {
      return print_error(saved.error());
    }
    std::println("wrote recipe {}", parsed.recipe_save->string());
  }
  return 0;
}

auto run_papers_list(const std::vector<std::string>& rest, const PlatformServices& services) -> int {
  if (!rest.empty()) {
    std::println(stderr, "papers list does not accept extra arguments");
    return 1;
  }
  for (const auto& [id, name, width_inches, height_inches, source] : available_papers(services)) {
    std::println("{}\t{}\t{:.3f}x{:.3f} in\t{}", id, source_name(source), width_inches, height_inches, name);
  }
  return 0;
}

auto run_papers_add(const std::vector<std::string>& rest,
                    const std::filesystem::path& directory,
                    std::vector<PaperSpec>& custom) -> int {
  if (rest.size() != 2) {
    std::println(stderr, "usage: papers add NAME WIDTHxHEIGHT[mm|in]");
    return 1;
  }
  const auto name = trim_copy(rest.at(0));
  if (name.empty()) {
    std::println(stderr, "paper name must not be empty");
    return 1;
  }
  PaperSpec paper;
  paper.name = sanitize_field(name);
  paper.source = PaperSource::custom;
  if (auto parsed = parse_paper_dimension_token(rest.at(1), paper); !parsed) {
    return print_error(parsed.error());
  }
  if (paper.id.empty() || paper.id.starts_with("inline.")) {
    const auto stamp = static_cast<unsigned long long>(std::time(nullptr));
    std::string suffix;
    for (const char character : lower_copy(paper.name)) {
      if (std::isalnum(static_cast<unsigned char>(character)) != 0 || character == '-') {
        suffix.push_back(character);
      } else if (!suffix.empty() && suffix.back() != '-') {
        suffix.push_back('-');
      }
    }
    if (suffix.empty()) {
      suffix = "paper";
    }
    paper.id = "custom." + suffix + "." + std::to_string(stamp);
  }
  if (std::ranges::any_of(custom,
                          [&](const PaperSpec& existing) -> bool { return existing.id == paper.id; })) {
    std::println(stderr, "a custom paper with id '{}' already exists", paper.id);
    return 1;
  }
  custom.push_back(paper);
  if (const auto saved = save_custom_papers(directory, custom); !saved) {
    return print_error(saved.error());
  }
  std::println("added {} ({}x{} in)",
               paper.id,
               format_display(paper.width_inches, 3),
               format_display(paper.height_inches, 3));
  return 0;
}

auto run_papers_delete(const std::vector<std::string>& rest,
                       const std::filesystem::path& directory,
                       std::vector<PaperSpec>& custom) -> int {
  if (rest.size() != 1) {
    std::println(stderr, "usage: papers delete ID");
    return 1;
  }
  const auto before = custom.size();
  std::erase_if(custom, [&](const PaperSpec& paper) -> bool { return paper.id == rest.front(); });
  if (custom.size() == before) {
    std::println(stderr, "custom paper id not found: {}", rest.front());
    return 1;
  }
  if (const auto saved = save_custom_papers(directory, custom); !saved) {
    return print_error(saved.error());
  }
  std::println("deleted {}", rest.front());
  return 0;
}

auto run_papers(const std::vector<std::string>& args, const PlatformServices& services) -> int {
  std::vector<std::string> rest = args;
  std::string action = "list";
  if (!rest.empty() && !rest.front().empty() && rest.front().front() != '-') {
    action = rest.front();
    rest.erase(rest.begin());
  }
  if (action == "list") {
    return run_papers_list(rest, services);
  }
  if (!services.app_data_directory) {
    std::println(stderr, "error: persistent custom paper storage is not available in this CLI build");
    return 1;
  }
  const auto directory = services.app_data_directory();
  auto custom = load_custom_papers(directory);
  if (action == "add") {
    return run_papers_add(rest, directory, custom);
  }
  if (action == "delete") {
    return run_papers_delete(rest, directory, custom);
  }
  std::println(stderr, "unknown papers action: {}", action);
  return 1;
}
} // namespace

namespace detail {

auto format_core_error(const core::Error& error) -> std::string {
  return format_core_error_text(error);
}

} // namespace detail

auto builtin_papers() -> std::vector<PaperSpec> {
  std::vector<PaperSpec> result;
  result.reserve(core::defaults::kBuiltinPapers.size());
  for (const auto& paper : core::defaults::kBuiltinPapers) {
    result.push_back(paper_spec_from_defaults(paper));
  }
  return result;
}

auto validate_paper_dimensions(const double width_inches, const double height_inches) -> Result<void> {
  if (!std::isfinite(width_inches) || !std::isfinite(height_inches) || width_inches < kMinPaperInches ||
      height_inches < kMinPaperInches || width_inches > kMaxPaperWidthInches ||
      height_inches > kMaxPaperHeightInches) {
    return std::unexpected(Error{
      .status = SCANNER_STATUS_INVALID_ARGUMENT,
      .message =
        "paper dimensions must be finite, at least 0.25 in, and within 8.5 x 11.7 in for the V30 SE bed",
    });
  }
  return {};
}

auto load_custom_papers(const std::filesystem::path& app_data_directory) -> std::vector<PaperSpec> {
  std::vector<PaperSpec> papers;
  if (app_data_directory.empty()) {
    return papers;
  }
  std::ifstream input(custom_papers_path(app_data_directory));
  if (!input) {
    return papers;
  }
  std::string line;
  if (!std::getline(input, line) || trim_copy(line) != kCustomPaperMagic) {
    return papers;
  }
  while (std::getline(input, line)) {
    if (trim_copy(line).empty()) {
      continue;
    }
    std::array<std::string, 4> fields;
    std::size_t start = 0;
    for (auto& field : fields) {
      if (const auto end = line.find('\t', start); end == std::string::npos) {
        field = line.substr(start);
        start = line.size();
      } else {
        field = line.substr(start, end - start);
        start = end + 1;
      }
      field = trim_copy(field);
    }
    PaperSpec paper;
    paper.id = fields.at(0);
    paper.name = fields.at(1);
    paper.source = PaperSource::custom;
    if (!parse_number_trimmed(fields.at(2), paper.width_inches) ||
        !parse_number_trimmed(fields.at(3), paper.height_inches)) {
      continue;
    }
    if (auto const valid = validate_paper(paper); !valid) {
      continue;
    }
    papers.push_back(std::move(paper));
  }
  return papers;
}

auto save_custom_papers(const std::filesystem::path& app_data_directory, const std::vector<PaperSpec>& papers)
  -> Result<void> {
  if (app_data_directory.empty()) {
    return std::unexpected(
      Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "custom paper storage directory is empty"});
  }
  std::error_code error;
  std::filesystem::create_directories(app_data_directory, error);
  if (error) {
    return std::unexpected(Error{
      .status = SCANNER_STATUS_IO,
      .message = "unable to create custom paper directory: " + error.message(),
    });
  }
  const auto destination = custom_papers_path(app_data_directory);
  const auto temporary = destination.string() + ".tmp";
  std::ofstream output(temporary, std::ios::trunc);
  if (!output) {
    return std::unexpected(
      Error{.status = SCANNER_STATUS_IO, .message = "unable to create custom paper file"});
  }
  output << kCustomPaperMagic << '\n';
  for (const auto& paper : papers) {
    if (const auto valid = validate_paper(paper); !valid) {
      continue;
    }
    output << sanitize_field(paper.id) << '\t' << sanitize_field(paper.name) << '\t'
           << format_round_trip(paper.width_inches) << '\t' << format_round_trip(paper.height_inches) << '\n';
  }
  output.close();
  if (!output) {
    return std::unexpected(
      Error{.status = SCANNER_STATUS_IO, .message = "failed while writing custom paper file"});
  }
  std::filesystem::rename(temporary, destination, error);
  if (error) {
    std::error_code remove_error;
    std::filesystem::remove(temporary, remove_error);
    return std::unexpected(Error{
      .status = SCANNER_STATUS_IO,
      .message = "unable to replace custom paper file: " + error.message(),
    });
  }
  return {};
}

auto run_cli(const std::vector<std::string>& args, const PlatformServices& services) -> int {
  if (args.empty() || args.front() == "--help" || args.front() == "-h") {
    print_usage(services);
    return 0;
  }
  const std::string_view command = args.front();
  const std::vector rest(args.begin() + 1, args.end());
  const auto native_backend = selected_real_transport_backend(services);
  try {
    if (command == "list" && native_backend) {
      return run_list(rest, services);
    }
    if (command == "info" && native_backend) {
      return run_info(rest, services);
    }
    if (command == "mock-scan" && has_transport_backend(services, SCANNER_TRANSPORT_BACKEND_MOCK)) {
      return run_scan(rest, services, SCANNER_TRANSPORT_BACKEND_MOCK);
    }
    if (command == "scan" && native_backend) {
      return run_scan(rest, services, *native_backend);
    }
    if (command == "papers") {
      return run_papers(rest, services);
    }
    std::println(stderr, "unknown command: {}", command);
    print_usage(services);
    return 1;
  } catch (const std::exception& error) {
    std::println(stderr, "fatal: {}", error.what());
    return 1;
  } catch (...) {
    std::println(stderr, "fatal: unknown exception");
    return 1;
  }
}

void print_usage(const PlatformServices& services) {
  std::print("Epson Perfection V30 SE scanner core CLI\n\n"
             "Commands:\n");
  const bool has_native_backend = selected_real_transport_backend(services).has_value();
  if (has_native_backend) {
    std::print("  list [--reference]                  Enumerate USB scanners\n"
               "  info [--reference] [--firmware F]   Open a device and print capabilities/status\n");
  }
  if (has_transport_backend(services, SCANNER_TRANSPORT_BACKEND_MOCK)) {
    std::print("  mock-scan --output FILE [options]   End-to-end capture using the in-memory mock\n");
  }
  if (has_native_backend) {
    std::print("  scan --output FILE [options]        Capture a real USB device\n");
  }
  std::print("  papers [list]                       List built-in/system/custom paper sizes\n"
             "  papers add NAME WIDTHxHEIGHT[mm]    Save a custom paper size to app persistence\n"
             "  papers delete ID                    Delete a saved custom paper size\n\n"
             "Scan and capture options:\n"
             "  --output FILE                       Processed .png/.ppm/.pgm output (required for scan)\n"
             "  --raw-output FILE                   Save uncalibrated RGB machine output before processing\n"
             "  --paper ID|WIDTHxHEIGHT[mm|in]      Scan area; pixel size follows paper and DPI\n");
  std::print(
    "  --width N --height N                Explicit capture pixel dimensions "
    "(default A4 at captured DPI: {} x {} at {} DPI)\n"
    "  --left N --top N                    Scan origin in pixels (default {} x {})\n"
    "  --dpi N                             Square DPI (default {}): 100, 200, 300, 600, 1200, 2400, 4800\n"
    "  --depth N                           Raw capture bit depth: 8 or 16 (default {})\n"
    "  --block-lines N                     Native scan line-block hint in 1..255 (default {})\n"
    "  --mode MODE                         Output color: rgb, gray, or binary (default {})\n"
    "  --processing BACKEND                Post-process backend: {} (default {})\n"
    "  --calibration on|off                Apply captured shading lookup (default {})\n"
    "  --no-calibration                    Shortcut for --calibration off\n"
    "  --calibration-strength F            Calibration blend in [0, 1] (default {:g})\n\n",
    core::defaults::kScanDefaults.width,
    core::defaults::kScanDefaults.height,
    core::defaults::kScanDefaults.dpi,
    core::defaults::kScanDefaults.left,
    core::defaults::kScanDefaults.top,
    core::defaults::kScanDefaults.dpi,
    std::to_underlying(core::defaults::kScanDefaults.bit_depth),
    static_cast<unsigned>(core::defaults::kScanDefaults.block_lines),
    recipe_color_mode_name(core::defaults::kPostprocessDefaults.output_color_mode),
    processing_backend_choices(),
    core::processing_backend_name(core::defaults::kProcessingBackend),
    core::defaults::kPostprocessDefaults.calibration_enabled ? "on" : "off",
    core::defaults::kPostprocessDefaults.calibration_strength);
  std::print("Geometry and scaling:\n"
             "  --crop X,Y,W,H                      Normalized source crop in [0, 1]\n"
             "  --target-paper ID|WIDTHxHEIGHT      Output paper target at capture DPI\n"
             "  --output-size WxH                   Explicit output canvas in pixels\n"
             "  --scale-mode fill|fit|stretch       Proportional crop, proportional pad, or non-uniform\n"
             "  --recipe-save FILE                  Persist scan and post-process options\n"
             "  --recipe-load FILE                  Load recipe defaults before CLI overrides\n\n"
             "Enhancement strengths (0..1):\n"
             "  --background-normalization on|off|F Paper/background normalization\n"
             "  --no-background-normalization       Disable paper/background normalization\n"
             "  --background-normalization-strength F Blend strength in [0, 1]\n"
             "  --background-scale F                 Tile scale in [0.5, 2]\n"
             "  --background-smoothing F             Edge-preserving smoothing in [0, 1]\n"
             "  --background-ink-protection F        Light ink protection in [0, 1]\n"
             "  --background-color-tolerance F       Colored background acceptance in [0, 1]\n"
             "  --auto-exposure F --backlight-correction F --color-restoration F --ade F\n\n"
             "Manual color, tone, and filter controls:\n"
             "  --gamma F --brightness F --contrast F --saturation F\n"
             "  --color-balance R,G,B               Per-channel balance in [-1, 1]\n"
             "  --tone-r SI,HI,SO,HO,GAMMA          Per-channel shadows/highlights/gamma\n"
             "  --tone-g ... --tone-b ...\n"
             "  --descreen F --dust-removal F --grain-reduction F\n"
             "  --sharpen F --sharpen-radius F      Unsharp amount and radius\n"
             "  --ordered                           Ordered dither for binary output\n"
             "  --firmware FILE                     User-owned Esfw8B.bin for hardware scan\n"
             "  --reference                         Allow experimental 04B8:0131 hardware profile\n");
}

} // namespace scanner::cli
