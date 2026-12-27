#if SCANNER_HAVE_USBSCAN
#include "scanner/transport/usbscan_c_api.h"
#endif

#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "scanner/scanner_gpu_support.h"
#include "scanner/scanner_transport_support.h"
#include "scanner/transport/registry_c_api.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define SCANNER_TEST_ASSERT_UINT32_ENUM(type)                                                                \
  static_assert(sizeof(type) == sizeof(uint32_t), #type " ABI width changed");                               \
  static_assert(alignof(type) == alignof(uint32_t), #type " ABI alignment changed");                         \
  static_assert(_Generic((type)0, uint32_t: 1, default: 0), #type " underlying type changed")

[[maybe_unused]] static int scanner_test_c23_header_compiles() {
  static_assert(SCANNER_DEVICE_NAME_CAPACITY == 64U, "device name capacity changed");
  static_assert(SCANNER_FIRMWARE_SHA256_CAPACITY == 65U, "firmware SHA-256 capacity changed");
  static_assert(SCANNER_PAPER_ID_CAPACITY == 32U, "paper ID capacity changed");
  static_assert(SCANNER_PAPER_NAME_CAPACITY == 32U, "paper name capacity changed");
  static_assert(sizeof(((scanner_device_info*)nullptr)->name) == SCANNER_DEVICE_NAME_CAPACITY,
                "device name array ABI changed");
  static_assert(sizeof(((scanner_device_info*)nullptr)->firmware_sha256) == SCANNER_FIRMWARE_SHA256_CAPACITY,
                "firmware SHA-256 array ABI changed");
  static_assert(sizeof(((scanner_paper_defaults*)nullptr)->id) == SCANNER_PAPER_ID_CAPACITY,
                "paper ID array ABI changed");
  static_assert(sizeof(((scanner_paper_defaults*)nullptr)->name) == SCANNER_PAPER_NAME_CAPACITY,
                "paper name array ABI changed");
  SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_status);
  SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_diagnostic_id);
  SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_diagnostic_payload_kind);
  SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_usb_operation);
  SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_usb_direction);
  SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_color_mode);
  SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_pixel_format);
  SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_scan_flag);
  SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_output_color_mode);
  SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_scale_mode);
  SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_output_target);
  SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_processing_backend);
  SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_transport_backend);
  static_assert((SCANNER_COLOR_RGB == 0 && SCANNER_COLOR_GRAYSCALE == 1 && SCANNER_COLOR_BINARY == 2) != 0,
                "scanner_color_mode values changed");
  static_assert((SCANNER_PIXEL_FORMAT_GRAY8 == 0 && SCANNER_PIXEL_FORMAT_GRAY16 == 1 &&
                 SCANNER_PIXEL_FORMAT_RGB8 == 2 && SCANNER_PIXEL_FORMAT_RGB16 == 3 &&
                 SCANNER_PIXEL_FORMAT_BINARY1 == 4) != 0,
                "scanner_pixel_format values changed");
  static_assert(SCANNER_SCAN_FLAG_NONE == 0, "scanner_scan_flag values changed");
  static_assert((SCANNER_OUTPUT_COLOR_PRESERVE == 0 && SCANNER_OUTPUT_COLOR_RGB == 1 &&
                 SCANNER_OUTPUT_COLOR_GRAYSCALE == 2 && SCANNER_OUTPUT_COLOR_BINARY == 3) != 0,
                "scanner_output_color_mode values changed");
  static_assert((SCANNER_SCALE_NONE == 0 && SCANNER_SCALE_FIT == 1 && SCANNER_SCALE_FILL == 2 &&
                 SCANNER_SCALE_STRETCH == 3) != 0,
                "scanner_scale_mode values changed");
  static_assert((SCANNER_OUTPUT_TARGET_SOURCE == 0 && SCANNER_OUTPUT_TARGET_PAPER == 1 &&
                 SCANNER_OUTPUT_TARGET_CUSTOM_PIXELS == 2) != 0,
                "scanner_output_target values changed");
  static_assert(sizeof(scanner_scan_options) == 40U, "scanner_scan_options ABI size changed");
  static_assert(offsetof(scanner_scan_options, color_mode) == 0U, "scan color_mode offset changed");
  static_assert(offsetof(scanner_scan_options, bit_depth) == 4U, "scan bit_depth offset changed");
  static_assert(offsetof(scanner_scan_options, x_dpi) == 8U, "scan x_dpi offset changed");
  static_assert(offsetof(scanner_scan_options, y_dpi) == 12U, "scan y_dpi offset changed");
  static_assert(offsetof(scanner_scan_options, left) == 16U, "scan left offset changed");
  static_assert(offsetof(scanner_scan_options, top) == 20U, "scan top offset changed");
  static_assert(offsetof(scanner_scan_options, width) == 24U, "scan width offset changed");
  static_assert(offsetof(scanner_scan_options, height) == 28U, "scan height offset changed");
  static_assert(offsetof(scanner_scan_options, block_lines) == 32U, "scan block_lines offset changed");
  static_assert(offsetof(scanner_scan_options, flags) == 36U, "scan flags offset changed");
  static_assert(offsetof(scanner_image_view, width) == 0U, "image width offset changed");
  static_assert(offsetof(scanner_image_view, height) == 4U, "image height offset changed");
  static_assert(offsetof(scanner_image_view, bit_depth) == 8U, "image bit_depth offset changed");
  static_assert(offsetof(scanner_image_view, channels) == 12U, "image channels offset changed");
  static_assert(offsetof(scanner_image_view, row_stride) == 16U, "image row_stride offset changed");
  static_assert(offsetof(scanner_image_view, pixel_format) == 20U, "image pixel_format offset changed");
  static_assert(sizeof(scanner_device_info) == 136U, "scanner_device_info ABI size changed");
  static_assert(offsetof(scanner_device_info, vendor_id) == 0U, "device vendor_id offset changed");
  static_assert(offsetof(scanner_device_info, product_id) == 2U, "device product_id offset changed");
  static_assert(offsetof(scanner_device_info, model_id) == 4U, "device model_id offset changed");
  static_assert(offsetof(scanner_device_info, name) == 6U, "device name offset changed");
  static_assert(offsetof(scanner_device_info, firmware_sha256) == 70U, "device firmware offset changed");
  static_assert(sizeof(scanner_scan_progress) == 24U, "scanner_scan_progress ABI size changed");
  static_assert(offsetof(scanner_scan_progress, bytes_received) == 0U, "progress bytes offset changed");
  static_assert(offsetof(scanner_scan_progress, rows_received) == 8U, "progress rows offset changed");
  static_assert(offsetof(scanner_scan_progress, total_rows) == 12U, "progress total_rows offset changed");
  static_assert(offsetof(scanner_scan_progress, fraction) == 16U, "progress fraction offset changed");
  static_assert(sizeof(scanner_paper_defaults) == 80U, "scanner_paper_defaults ABI size changed");
  static_assert(offsetof(scanner_paper_defaults, id) == 0U, "paper id offset changed");
  static_assert(offsetof(scanner_paper_defaults, name) == 32U, "paper name offset changed");
  static_assert(offsetof(scanner_paper_defaults, width_inches) == 64U, "paper width offset changed");
  static_assert(offsetof(scanner_paper_defaults, height_inches) == 72U, "paper height offset changed");
  static_assert(SCANNER_PROCESSING_BACKEND_AUTO == 0, "automatic processing backend ID changed");
  static_assert(SCANNER_PROCESSING_BACKEND_CPU == 1, "CPU processing backend ID changed");
  static_assert(SCANNER_GPU_SUPPORTS_METAL == 0 || SCANNER_GPU_SUPPORTS_METAL == 1,
                "invalid Metal support policy");
  static_assert(SCANNER_GPU_SUPPORTS_VULKAN == 0 || SCANNER_GPU_SUPPORTS_VULKAN == 1,
                "invalid Vulkan support policy");
#if SCANNER_GPU_SUPPORTS_METAL
  static_assert(SCANNER_PROCESSING_BACKEND_METAL == 2, "Metal processing backend ID changed");
  static_assert(SCANNER_DIAGNOSTIC_GPU_METAL_UNAVAILABLE == 106, "Metal diagnostic ID changed");
  static_assert(SCANNER_DIAGNOSTIC_GPU_METAL_PIPELINE_CREATION_FAILED == 177, "Metal diagnostic ID changed");
#endif
#if SCANNER_GPU_SUPPORTS_VULKAN
  static_assert(SCANNER_PROCESSING_BACKEND_VULKAN == 3, "Vulkan processing backend ID changed");
  static_assert(SCANNER_DIAGNOSTIC_GPU_VULKAN_UNAVAILABLE == 194, "Vulkan diagnostic ID changed");
  static_assert(SCANNER_DIAGNOSTIC_GPU_VULKAN_MEMORY_FAILED == 201, "Vulkan diagnostic ID changed");
#endif
#if UINTPTR_MAX == UINT64_MAX
  static_assert(sizeof(scanner_image_view) == 48U, "scanner_image_view ABI size changed");
  static_assert(offsetof(scanner_image_view, pixels) == 32U, "image pixels offset changed");
  static_assert(offsetof(scanner_image_view, pixels_size) == 40U, "image pixels_size offset changed");
  static_assert(sizeof(scanner_postprocess_options) == 424U, "scanner_postprocess_options ABI size changed");
  static_assert(offsetof(scanner_postprocess_options, scale_mode) == 88U,
                "postprocess scale_mode offset changed");
  static_assert(offsetof(scanner_postprocess_options, output_color_mode) == 92U,
                "postprocess output_color_mode offset changed");
  static_assert(sizeof(scanner_defaults) == 648U, "scanner_defaults ABI size changed");
  static_assert(offsetof(scanner_defaults, output_target) == 624U, "defaults output_target offset changed");
  static_assert(offsetof(scanner_defaults, processing_backend) == 636U,
                "defaults processing_backend offset changed");
  static_assert(offsetof(scanner_defaults, transport_backend) == 640U,
                "defaults transport_backend offset changed");
  static_assert(offsetof(scanner_defaults, remember_history) == 644U,
                "defaults remember_history offset changed");
  static_assert(sizeof(scanner_allowed_values_payload) == 24U, "allowed-values payload ABI size changed");
#ifdef _WIN32
  static_assert(sizeof(scanner_diagnostic) == 200U, "Windows scanner_diagnostic ABI size changed");
  static_assert(sizeof(scanner_result) == 224U, "Windows scanner_result ABI size changed");
#else
  static_assert(sizeof(scanner_diagnostic) == 208U, "Unix scanner_diagnostic ABI size changed");
  static_assert(sizeof(scanner_result) == 232U, "Unix scanner_result ABI size changed");
#endif
#endif
  static_assert(SCANNER_TRANSPORT_BACKEND_MOCK == 0, "mock backend ID changed");
  static_assert(SCANNER_DIAGNOSTIC_PAYLOAD_ALLOWED_VALUES == 12, "allowed-values payload ID changed");
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  static_assert(SCANNER_TRANSPORT_BACKEND_LIBUSB == 1, "libusb backend ID changed");
  constexpr scanner_transport_backend libusb_backend = SCANNER_TRANSPORT_BACKEND_LIBUSB;
  (void)libusb_backend;
#endif
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
  static_assert(SCANNER_TRANSPORT_BACKEND_USBSCAN == 2, "usbscan backend ID changed");
  constexpr scanner_transport_backend usbscan_backend = SCANNER_TRANSPORT_BACKEND_USBSCAN;
  (void)usbscan_backend;
#endif
  scanner_result result = {0};
  constexpr scanner_status status = SCANNER_STATUS_OK;
  constexpr scanner_diagnostic_id diagnostic = SCANNER_DIAGNOSTIC_NONE;
  scanner_result_free(&result);
#if SCANNER_HAVE_USBSCAN
  constexpr scanner_usbscan_device_info usbscan_info = {0};
  (void)usbscan_info;
#endif
  return status == SCANNER_STATUS_OK && diagnostic == SCANNER_DIAGNOSTIC_NONE;
}

#undef SCANNER_TEST_ASSERT_UINT32_ENUM

static int scanner_test_c23_expect_error(scanner_result result,
                                         const scanner_status expected_status,
                                         const scanner_diagnostic_id expected_diagnostic) {
  const int matches_expected =
    result.status == expected_status && result.diagnostic.id == expected_diagnostic;
  scanner_result_free(&result);
  return matches_expected ? 0 : 1;
}

#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
static constexpr int64_t scanner_test_allowed_backend_ids[] = {0, 2};
#else
static constexpr int64_t scanner_test_allowed_backend_ids[] = {0, 1};
#endif

static constexpr int64_t scanner_test_allowed_processing_backend_ids[] = {
  0,
  1,
#if SCANNER_GPU_SUPPORTS_METAL
  2,
#endif
#if SCANNER_GPU_SUPPORTS_VULKAN
  3,
#endif
};

static int scanner_test_c23_expect_allowed_backend_values(scanner_result result,
                                                          const int64_t expected_value) {
  constexpr size_t expected_count =
    sizeof(scanner_test_allowed_backend_ids) / sizeof(scanner_test_allowed_backend_ids[0]);
  int matches = result.status == SCANNER_STATUS_INVALID_ARGUMENT &&
                result.diagnostic.id == SCANNER_DIAGNOSTIC_INVALID_BACKEND_KIND &&
                result.diagnostic.payload_kind == SCANNER_DIAGNOSTIC_PAYLOAD_ALLOWED_VALUES &&
                result.diagnostic.allowed_values.value == expected_value &&
                result.diagnostic.allowed_values.count == expected_count &&
                result.diagnostic.allowed_values.values != nullptr;
  if (matches && memcmp(result.diagnostic.allowed_values.values,
                        scanner_test_allowed_backend_ids,
                        expected_count * sizeof(int64_t)) != 0) {
    matches = 0;
  }
  scanner_result_free(&result);
  if (result.status != SCANNER_STATUS_OK ||
      result.diagnostic.payload_kind != SCANNER_DIAGNOSTIC_PAYLOAD_NONE ||
      result.diagnostic.allowed_values.values != nullptr || result.diagnostic.allowed_values.count != 0U) {
    matches = 0;
  }
  scanner_result_free(&result);
  return matches ? 0 : 1;
}

static int scanner_test_c23_expect_allowed_processing_backend_values(scanner_result result,
                                                                     const int64_t expected_value) {
  constexpr size_t expected_count = sizeof(scanner_test_allowed_processing_backend_ids) /
                                    sizeof(scanner_test_allowed_processing_backend_ids[0]);
  int matches = result.status == SCANNER_STATUS_INVALID_ARGUMENT &&
                result.diagnostic.id == SCANNER_DIAGNOSTIC_UNKNOWN_PROCESSING_BACKEND &&
                result.diagnostic.payload_kind == SCANNER_DIAGNOSTIC_PAYLOAD_ALLOWED_VALUES &&
                result.diagnostic.allowed_values.value == expected_value &&
                result.diagnostic.allowed_values.count == expected_count &&
                result.diagnostic.allowed_values.values != nullptr;
  if (matches && memcmp(result.diagnostic.allowed_values.values,
                        scanner_test_allowed_processing_backend_ids,
                        expected_count * sizeof(int64_t)) != 0) {
    matches = 0;
  }
  scanner_result_free(&result);
  if (result.status != SCANNER_STATUS_OK ||
      result.diagnostic.payload_kind != SCANNER_DIAGNOSTIC_PAYLOAD_NONE ||
      result.diagnostic.allowed_values.values != nullptr || result.diagnostic.allowed_values.count != 0U) {
    matches = 0;
  }
  scanner_result_free(&result);
  return matches ? 0 : 1;
}

static scanner_processing_backend invalid_processing_backend() {
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) -- Intentional invalid ABI value.
  return (scanner_processing_backend)99;
}

static scanner_processing_backend unsupported_platform_processing_backend() {
#if SCANNER_GPU_SUPPORTS_METAL && !SCANNER_GPU_SUPPORTS_VULKAN
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) -- Vulkan ID is unsupported here.
  return (scanner_processing_backend)3;
#elif SCANNER_GPU_SUPPORTS_VULKAN && !SCANNER_GPU_SUPPORTS_METAL
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) -- Metal ID is unsupported here.
  return (scanner_processing_backend)2;
#else
  return invalid_processing_backend();
#endif
}

static scanner_color_mode invalid_color_mode() {
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) -- Intentional invalid ABI value.
  return (scanner_color_mode)99;
}

static scanner_transport_backend invalid_transport_backend() {
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) -- Intentional invalid ABI value.
  return (scanner_transport_backend)99;
}

static scanner_transport_backend unsupported_platform_transport_backend() {
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) -- libusb ID is unsupported here.
  return (scanner_transport_backend)1;
#else
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) -- usbscan ID is unsupported here.
  return (scanner_transport_backend)2;
#endif
}

// NOLINTNEXTLINE(misc-use-internal-linkage) -- Called by test_main.cpp through an extern "C" declaration.
int scanner_test_c23_invalid_enum_paths() {
  scanner_transport_backend_info backend_info = {0};
  if (scanner_test_c23_expect_allowed_backend_values(
        scanner_transport_backend_get_info(invalid_transport_backend(), &backend_info), 99) != 0) {
    return 10;
  }
  if (scanner_test_c23_expect_allowed_backend_values(
        scanner_transport_backend_try_install(invalid_transport_backend(), &backend_info), 99) != 0) {
    return 11;
  }
  if (scanner_test_c23_expect_error(
        scanner_transport_backend_get_info(SCANNER_TRANSPORT_BACKEND_MOCK, nullptr),
        SCANNER_STATUS_INVALID_ARGUMENT,
        SCANNER_DIAGNOSTIC_NULL_POINTER) != 0) {
    return 12;
  }
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
  constexpr int64_t unsupported_platform_backend_id = 1;
#else
  constexpr int64_t unsupported_platform_backend_id = 2;
#endif
  if (scanner_test_c23_expect_allowed_backend_values(
        scanner_transport_backend_get_info(unsupported_platform_transport_backend(), &backend_info),
        unsupported_platform_backend_id) != 0) {
    return 14;
  }
  if (scanner_test_c23_expect_allowed_backend_values(
        scanner_transport_backend_try_install(unsupported_platform_transport_backend(), &backend_info),
        unsupported_platform_backend_id) != 0) {
    return 15;
  }
  scanner_handle* invalid_handle = nullptr;
  if (scanner_test_c23_expect_allowed_backend_values(scanner_handle_create(-1, nullptr, 0, &invalid_handle),
                                                     -1) != 0 ||
      invalid_handle != nullptr) {
    return 16;
  }

  int available = -1;
  if (scanner_test_c23_expect_allowed_processing_backend_values(
        scanner_image_processing_backend_available(invalid_processing_backend(), &available), 99) != 0) {
    return 1;
  }
#if SCANNER_GPU_SUPPORTS_METAL && !SCANNER_GPU_SUPPORTS_VULKAN
  constexpr int64_t unsupported_processing_id = 3;
#elif SCANNER_GPU_SUPPORTS_VULKAN && !SCANNER_GPU_SUPPORTS_METAL
  constexpr int64_t unsupported_processing_id = 2;
#endif
#if SCANNER_GPU_SUPPORTS_METAL != SCANNER_GPU_SUPPORTS_VULKAN
  if (scanner_test_c23_expect_allowed_processing_backend_values(
        scanner_image_processing_backend_available(unsupported_platform_processing_backend(), &available),
        unsupported_processing_id) != 0) {
    return 17;
  }
#endif

  scanner_postprocess_options options = {0};
  if (scanner_postprocess_options_default(&options).status != SCANNER_STATUS_OK) {
    return 2;
  }
  if (options.crop_enabled != 1U || options.scale_mode != SCANNER_SCALE_FILL ||
      options.output_color_mode != SCANNER_OUTPUT_COLOR_PRESERVE) {
    return 7;
  }
  const scanner_defaults* defaults = scanner_defaults_get();
  if (defaults == nullptr || defaults->scan.color_mode != SCANNER_COLOR_RGB ||
      defaults->scan.bit_depth != 8U || defaults->scan.x_dpi != 300U || defaults->scan.width != 2480U ||
      defaults->scan.height != 3508U || defaults->postprocess.output_color_mode != SCANNER_OUTPUT_COLOR_RGB ||
      defaults->output_target != SCANNER_OUTPUT_TARGET_SOURCE) {
    return 8;
  }
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
  if (defaults->transport_backend != SCANNER_TRANSPORT_BACKEND_USBSCAN) {
    return 13;
  }
#elif SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  if (defaults->transport_backend != SCANNER_TRANSPORT_BACKEND_LIBUSB) {
    return 13;
  }
#else
  if (defaults->transport_backend != SCANNER_TRANSPORT_BACKEND_MOCK) {
    return 13;
  }
#endif
  size_t builtin_paper_count = 0;
  const scanner_paper_defaults* builtin_papers = scanner_builtin_papers_get(&builtin_paper_count);
  if (builtin_papers == nullptr || builtin_paper_count != 3U) {
    return 9;
  }
  if (options.background_normalization.enabled != 0U || options.background_normalization.strength != 1.0 ||
      options.background_normalization.scale != 1.0 || options.background_normalization.smoothing != 0.55 ||
      options.background_normalization.ink_protection != 0.5 ||
      options.background_normalization.color_tolerance != 0.5) {
    return 6;
  }
  uint8_t input_pixels[3] = {10, 20, 30};
  uint8_t output_pixels[3] = {};
  scanner_image_view input = {0};
  input.width = 1;
  input.height = 1;
  input.bit_depth = 8;
  input.channels = 3;
  input.row_stride = 3;
  input.pixel_format[0] = SCANNER_PIXEL_FORMAT_RGB8;
  input.pixels = input_pixels;
  input.pixels_size = sizeof(input_pixels);
  scanner_image_view output = {0};
  size_t required = 0;
  scanner_processing_backend used_backend = SCANNER_PROCESSING_BACKEND_AUTO;
  if (scanner_test_c23_expect_allowed_processing_backend_values(
        scanner_image_process_with_backend(&input,
                                           &options,
                                           &output,
                                           output_pixels,
                                           sizeof(output_pixels),
                                           &required,
                                           invalid_processing_backend(),
                                           &used_backend),
        99) != 0) {
    return 3;
  }
#if SCANNER_GPU_SUPPORTS_METAL != SCANNER_GPU_SUPPORTS_VULKAN
  if (scanner_test_c23_expect_allowed_processing_backend_values(
        scanner_image_process_with_backend(&input,
                                           &options,
                                           &output,
                                           output_pixels,
                                           sizeof(output_pixels),
                                           &required,
                                           unsupported_platform_processing_backend(),
                                           &used_backend),
        unsupported_processing_id) != 0) {
    return 18;
  }
#endif

  scanner_handle* handle = nullptr;
  if (scanner_handle_create(0, nullptr, 0, &handle).status != SCANNER_STATUS_OK || handle == nullptr) {
    return 4;
  }
  scanner_scan_options scan_options = {0};
  scan_options.color_mode = invalid_color_mode();
  scan_options.bit_depth = 8;
  scan_options.x_dpi = 300;
  scan_options.y_dpi = 300;
  scan_options.width = 1;
  scan_options.height = 1;
  scan_options.block_lines = 1;
  scan_options.flags = SCANNER_SCAN_FLAG_NONE;
  scanner_image_view scan_output = {0};
  size_t scan_required = 0;
  const int scan_ok = scanner_test_c23_expect_error(
    scanner_handle_scan(
      handle, &scan_options, &scan_output, nullptr, 0, &scan_required, nullptr, nullptr, nullptr, nullptr),
    SCANNER_STATUS_INVALID_ARGUMENT,
    SCANNER_DIAGNOSTIC_UNKNOWN_COLOR_MODE);
  scanner_handle_destroy(handle);
  return scan_ok == 0 ? 0 : 5;
}
