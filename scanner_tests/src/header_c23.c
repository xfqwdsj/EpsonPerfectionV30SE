#if SCANNER_HAVE_USBSCAN
#include "scanner/transport/usbscan_c_api.h"
#endif

#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "scanner/scanner_transport_support.h"
#include "scanner/transport/registry_c_api.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

[[maybe_unused]] static int scanner_test_c23_header_compiles() {
  static_assert(sizeof(scanner_status) == sizeof(uint32_t), "scanner_status ABI width changed");
  static_assert(sizeof(scanner_diagnostic_id) == sizeof(uint32_t), "scanner_diagnostic_id ABI width changed");
  static_assert(sizeof(scanner_diagnostic_payload_kind) == sizeof(uint32_t),
                "scanner_diagnostic_payload_kind ABI width changed");
  static_assert(sizeof(scanner_transport_backend) == sizeof(uint32_t),
                "scanner_transport_backend ABI width changed");
#if UINTPTR_MAX == UINT64_MAX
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

static scanner_processing_backend invalid_processing_backend() {
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) -- Intentional invalid ABI value.
  return (scanner_processing_backend)99;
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
  if (scanner_test_c23_expect_error(
        scanner_image_processing_backend_available(invalid_processing_backend(), &available),
        SCANNER_STATUS_INVALID_ARGUMENT,
        SCANNER_DIAGNOSTIC_UNKNOWN_PROCESSING_BACKEND) != 0) {
    return 1;
  }

  scanner_postprocess_options options = {0};
  if (scanner_postprocess_options_default(&options).status != SCANNER_STATUS_OK) {
    return 2;
  }
  if (options.crop_enabled != 1U || options.scale_mode != SCANNER_SCALE_FILL ||
      options.output_color_mode != SCANNER_OUTPUT_COLOR_PRESERVE) {
    return 7;
  }
  const scanner_defaults* defaults = scanner_defaults_get();
  if (defaults == NULL || defaults->scan.color_mode != SCANNER_COLOR_RGB || defaults->scan.bit_depth != 8U ||
      defaults->scan.x_dpi != 300U || defaults->scan.width != 2480U || defaults->scan.height != 3508U ||
      defaults->postprocess.output_color_mode != SCANNER_OUTPUT_COLOR_RGB ||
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
  if (builtin_papers == NULL || builtin_paper_count != 3U) {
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
  if (scanner_test_c23_expect_error(scanner_image_process_with_backend(&input,
                                                                       &options,
                                                                       &output,
                                                                       output_pixels,
                                                                       sizeof(output_pixels),
                                                                       &required,
                                                                       invalid_processing_backend(),
                                                                       &used_backend),
                                    SCANNER_STATUS_INVALID_ARGUMENT,
                                    SCANNER_DIAGNOSTIC_UNKNOWN_PROCESSING_BACKEND) != 0) {
    return 3;
  }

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
