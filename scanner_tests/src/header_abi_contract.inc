/* Shared C23 and C++23 public C ABI contract assertions. */
#ifndef SCANNER_TEST_HEADER_ABI_CONTRACT_INC
#define SCANNER_TEST_HEADER_ABI_CONTRACT_INC

#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "scanner/scanner_gpu_support.h"
#include "scanner/scanner_transport_support.h"
#include "scanner/transport/libusb_c_api.h"
#include "scanner/transport/mock_c_api.h"
#include "scanner/transport/registry_c_api.h"
#include "scanner/transport/usbscan_c_api.h"

#ifdef __cplusplus
#include <cstddef>
#include <cstdint>
#include <type_traits>
#else
#include <stddef.h>
#include <stdint.h>
#endif

static_assert(SCANNER_GPU_SUPPORTS_METAL == 0 || SCANNER_GPU_SUPPORTS_METAL == 1,
              "invalid Metal support policy");
static_assert(SCANNER_GPU_SUPPORTS_VULKAN == 0 || SCANNER_GPU_SUPPORTS_VULKAN == 1,
              "invalid Vulkan support policy");
static_assert(SCANNER_TRANSPORT_SUPPORTS_LIBUSB == 0 || SCANNER_TRANSPORT_SUPPORTS_LIBUSB == 1,
              "invalid libusb support policy");
static_assert(SCANNER_TRANSPORT_SUPPORTS_USBSCAN == 0 || SCANNER_TRANSPORT_SUPPORTS_USBSCAN == 1,
              "invalid usbscan support policy");

#ifdef __cplusplus
#define SCANNER_TEST_ASSERT_CAPACITY(name, expected)                                                         \
  static_assert((name) == (expected), #name " value changed");                                               \
  static_assert(std::is_same_v<std::remove_cv_t<decltype(name)>, std::uint32_t>, #name " type changed");     \
  static_assert(std::is_const_v<std::remove_reference_t<decltype(name)>>, #name " constness changed")

#define SCANNER_TEST_ASSERT_UINT32_ENUM(type)                                                                \
  static_assert(sizeof(type) == sizeof(std::uint32_t), #type " ABI width changed");                          \
  static_assert(alignof(type) == alignof(std::uint32_t), #type " ABI alignment changed");                    \
  static_assert(std::is_same_v<std::underlying_type_t<type>, std::uint32_t>, #type " underlying type changed")
#else
#define SCANNER_TEST_ASSERT_CAPACITY(name, expected)                                                         \
  static_assert((name) == (expected), #name " value changed");                                               \
  static_assert(_Generic((name), uint32_t: 1, default: 0), #name " type changed");                           \
  static_assert(_Generic(&(name), const uint32_t*: 1, default: 0), #name " constness changed")

#define SCANNER_TEST_ASSERT_UINT32_ENUM(type)                                                                \
  static_assert(sizeof(type) == sizeof(uint32_t), #type " ABI width changed");                               \
  static_assert(alignof(type) == alignof(uint32_t), #type " ABI alignment changed");                         \
  static_assert(_Generic((type)0, uint32_t: 1, default: 0), #type " underlying type changed")
#endif

SCANNER_TEST_ASSERT_CAPACITY(SCANNER_DEVICE_NAME_CAPACITY, 64U);
SCANNER_TEST_ASSERT_CAPACITY(SCANNER_FIRMWARE_SHA256_CAPACITY, 65U);
SCANNER_TEST_ASSERT_CAPACITY(SCANNER_PAPER_ID_CAPACITY, 32U);
SCANNER_TEST_ASSERT_CAPACITY(SCANNER_PAPER_NAME_CAPACITY, 32U);
SCANNER_TEST_ASSERT_CAPACITY(SCANNER_LIBUSB_STRING_CAPACITY, 64U);
SCANNER_TEST_ASSERT_CAPACITY(SCANNER_USBSCAN_STRING_CAPACITY, 64U);

SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_status);
SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_diagnostic_id);
SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_diagnostic_payload_kind);
SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_usb_operation);
SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_usb_direction);
SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_color_mode);
SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_pixel_format);
SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_processing_backend);
SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_transport_backend);
SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_scan_flag);
SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_output_color_mode);
SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_scale_mode);
SCANNER_TEST_ASSERT_UINT32_ENUM(scanner_output_target);

/*
 * Backend numeric IDs and backend-specific diagnostic range anchors are
 * persistent C ABI values even when target-specific enumerators are omitted.
 */
static_assert(SCANNER_PROCESSING_BACKEND_AUTO == 0, "automatic processing backend ID changed");
static_assert(SCANNER_PROCESSING_BACKEND_CPU == 1, "CPU processing backend ID changed");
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
static_assert(SCANNER_TRANSPORT_BACKEND_MOCK == 0, "mock backend ID changed");
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
static_assert(SCANNER_TRANSPORT_BACKEND_LIBUSB == 1, "libusb backend ID changed");
#endif
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
static_assert(SCANNER_TRANSPORT_BACKEND_USBSCAN == 2, "usbscan backend ID changed");
#endif

/* Core public ABI layout. */

#ifdef __cplusplus
static_assert(sizeof(decltype(scanner_device_info::name)) == SCANNER_DEVICE_NAME_CAPACITY,
              "device name array ABI changed");
static_assert(sizeof(decltype(scanner_device_info::firmware_sha256)) == SCANNER_FIRMWARE_SHA256_CAPACITY,
              "firmware SHA-256 array ABI changed");
static_assert(sizeof(decltype(scanner_paper_defaults::id)) == SCANNER_PAPER_ID_CAPACITY,
              "paper ID array ABI changed");
static_assert(sizeof(decltype(scanner_paper_defaults::name)) == SCANNER_PAPER_NAME_CAPACITY,
              "paper name array ABI changed");
#else
static_assert(sizeof(((scanner_device_info*)nullptr)->name) == SCANNER_DEVICE_NAME_CAPACITY,
              "device name array ABI changed");
static_assert(sizeof(((scanner_device_info*)nullptr)->firmware_sha256) == SCANNER_FIRMWARE_SHA256_CAPACITY,
              "firmware SHA-256 array ABI changed");
static_assert(sizeof(((scanner_paper_defaults*)nullptr)->id) == SCANNER_PAPER_ID_CAPACITY,
              "paper ID array ABI changed");
static_assert(sizeof(((scanner_paper_defaults*)nullptr)->name) == SCANNER_PAPER_NAME_CAPACITY,
              "paper name array ABI changed");
#endif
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

/* Transport public ABI layout. */

static_assert(sizeof(scanner_libusb_device_info) == 138U, "scanner_libusb_device_info size changed");
static_assert(alignof(scanner_libusb_device_info) == 2U, "scanner_libusb_device_info alignment changed");
static_assert(offsetof(scanner_libusb_device_info, vendor_id) == 0U, "libusb vendor_id offset changed");
static_assert(offsetof(scanner_libusb_device_info, product_id) == 2U, "libusb product_id offset changed");
static_assert(offsetof(scanner_libusb_device_info, bus_number) == 4U, "libusb bus_number offset changed");
static_assert(offsetof(scanner_libusb_device_info, address) == 5U, "libusb address offset changed");
static_assert(offsetof(scanner_libusb_device_info, configuration_value) == 6U,
              "libusb configuration_value offset changed");
static_assert(offsetof(scanner_libusb_device_info, interface_number) == 7U,
              "libusb interface_number offset changed");
static_assert(offsetof(scanner_libusb_device_info, bulk_in_endpoint) == 8U,
              "libusb bulk_in_endpoint offset changed");
static_assert(offsetof(scanner_libusb_device_info, bulk_out_endpoint) == 9U,
              "libusb bulk_out_endpoint offset changed");
static_assert(offsetof(scanner_libusb_device_info, product) == 10U, "libusb product offset changed");
static_assert(offsetof(scanner_libusb_device_info, serial) == 74U, "libusb serial offset changed");
#ifdef __cplusplus
static_assert(sizeof(decltype(scanner_libusb_device_info::product)) == SCANNER_LIBUSB_STRING_CAPACITY,
              "libusb product array size changed");
static_assert(sizeof(decltype(scanner_libusb_device_info::serial)) == SCANNER_LIBUSB_STRING_CAPACITY,
              "libusb serial array size changed");
#else
static_assert(sizeof(((scanner_libusb_device_info*)nullptr)->product) == SCANNER_LIBUSB_STRING_CAPACITY,
              "libusb product array size changed");
static_assert(sizeof(((scanner_libusb_device_info*)nullptr)->serial) == SCANNER_LIBUSB_STRING_CAPACITY,
              "libusb serial array size changed");
#endif

static_assert(sizeof(scanner_usbscan_device_info) == 138U, "scanner_usbscan_device_info size changed");
static_assert(alignof(scanner_usbscan_device_info) == 2U, "scanner_usbscan_device_info alignment changed");
static_assert(offsetof(scanner_usbscan_device_info, vendor_id) == 0U, "usbscan vendor_id offset changed");
static_assert(offsetof(scanner_usbscan_device_info, product_id) == 2U, "usbscan product_id offset changed");
static_assert(offsetof(scanner_usbscan_device_info, bus_number) == 4U, "usbscan bus_number offset changed");
static_assert(offsetof(scanner_usbscan_device_info, address) == 5U, "usbscan address offset changed");
static_assert(offsetof(scanner_usbscan_device_info, configuration_value) == 6U,
              "usbscan configuration_value offset changed");
static_assert(offsetof(scanner_usbscan_device_info, interface_number) == 7U,
              "usbscan interface_number offset changed");
static_assert(offsetof(scanner_usbscan_device_info, bulk_in_endpoint) == 8U,
              "usbscan bulk_in_endpoint offset changed");
static_assert(offsetof(scanner_usbscan_device_info, bulk_out_endpoint) == 9U,
              "usbscan bulk_out_endpoint offset changed");
static_assert(offsetof(scanner_usbscan_device_info, product) == 10U, "usbscan product offset changed");
static_assert(offsetof(scanner_usbscan_device_info, serial) == 74U, "usbscan serial offset changed");
#ifdef __cplusplus
static_assert(sizeof(decltype(scanner_usbscan_device_info::product)) == SCANNER_USBSCAN_STRING_CAPACITY,
              "usbscan product array size changed");
static_assert(sizeof(decltype(scanner_usbscan_device_info::serial)) == SCANNER_USBSCAN_STRING_CAPACITY,
              "usbscan serial array size changed");
#else
static_assert(sizeof(((scanner_usbscan_device_info*)nullptr)->product) == SCANNER_USBSCAN_STRING_CAPACITY,
              "usbscan product array size changed");
static_assert(sizeof(((scanner_usbscan_device_info*)nullptr)->serial) == SCANNER_USBSCAN_STRING_CAPACITY,
              "usbscan serial array size changed");
#endif

static_assert(sizeof(scanner_transport_backend_info) == 4U, "scanner_transport_backend_info size changed");
static_assert(alignof(scanner_transport_backend_info) == 1U,
              "scanner_transport_backend_info alignment changed");
static_assert(offsetof(scanner_transport_backend_info, compiled) == 0U,
              "transport backend compiled offset changed");
static_assert(offsetof(scanner_transport_backend_info, installed) == 1U,
              "transport backend installed offset changed");
static_assert(offsetof(scanner_transport_backend_info, available) == 2U,
              "transport backend available offset changed");
static_assert(offsetof(scanner_transport_backend_info, reserved) == 3U,
              "transport backend reserved offset changed");
static_assert(sizeof(&scanner_mock_install_transport_backend) == sizeof(void (*)()),
              "mock install declaration changed");

#undef SCANNER_TEST_ASSERT_UINT32_ENUM
#undef SCANNER_TEST_ASSERT_CAPACITY

static constexpr uint32_t SCANNER_TEST_HEADER_ABI_CONTRACT_COMPLETE = 1U;

#endif
