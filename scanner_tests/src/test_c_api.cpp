#include "test_c_api_support.hpp"
#include "test_cases.hpp"

#include "scanner/core/backend_registry.hpp"
#include "scanner/core/firmware.hpp"
#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "scanner/scanner_transport_support.h"
#include "test_support.hpp"
#include <algorithm>
#include <span>

#if SCANNER_HAVE_LIBUSB
#include "scanner/transport/libusb_c_api.h"
#endif
#if SCANNER_HAVE_USBSCAN
#include "scanner/transport/usbscan_c_api.h"
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

extern "C" auto scanner_test_c23_invalid_enum_paths() -> int;

using namespace scanner_test;

namespace {

auto make_c_scan_options() -> scanner_scan_options {
  return scanner_scan_options{
    .color_mode = SCANNER_COLOR_RGB,
    .bit_depth = 16,
    .x_dpi = 300,
    .y_dpi = 300,
    .left = 0,
    .top = 0,
    .width = 16,
    .height = 8,
    .block_lines = 2,
    .flags = SCANNER_SCAN_FLAG_NONE,
  };
}

struct CProgressContext {
  int calls{0};
  std::uint32_t rows{0};
  std::uint32_t total_rows{0};
  double fraction{0.0};
};

void c_progress_callback(const scanner_scan_progress* progress, void* user_data) {
  if (auto* const context = static_cast<CProgressContext*>(user_data);
      context != nullptr && progress != nullptr) {
    ++context->calls;
    context->rows = progress->rows_received;
    context->total_rows = progress->total_rows;
    context->fraction = progress->fraction;
  }
}

// NOLINTNEXTLINE(misc-const-correctness) -- C callback signature fixes the pointee type.
auto c_cancel_callback([[maybe_unused]] void* user_data) -> int {
  return 1;
}

// NOLINTNEXTLINE(misc-const-correctness) -- C callback signature fixes the pointee type.
auto c_no_cancel_callback([[maybe_unused]] void* user_data) -> int {
  return 0;
}

} // namespace

void test_c_api() {
  EXPECT_EQ(scanner_test_c23_invalid_enum_paths(), 0);
  scanner_handle* handle = nullptr;
  EXPECT_EQ(result_status(scanner_handle_create(0, nullptr, 0, nullptr)), SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(result_status(scanner_handle_create(99, nullptr, 0, &handle)), SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(handle, nullptr);
  constexpr int unsupported_platform_backend = SCANNER_TRANSPORT_SUPPORTS_USBSCAN ? 1 : 2;
  EXPECT_EQ(result_status(scanner_handle_create(unsupported_platform_backend, nullptr, 0, &handle)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(handle, nullptr);
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
  scanner_handle* real_handle = nullptr;
  const auto real_result = scanner_handle_create(SCANNER_TRANSPORT_BACKEND_USBSCAN, nullptr, 0, &real_handle);
#elif SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  scanner_handle* real_handle = nullptr;
  const auto real_result = scanner_handle_create(SCANNER_TRANSPORT_BACKEND_LIBUSB, nullptr, 0, &real_handle);
#endif
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN || SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  if constexpr (SCANNER_HAVE_USBSCAN != 0 || SCANNER_HAVE_LIBUSB != 0) {
    EXPECT_EQ(result_status(real_result), SCANNER_STATUS_OK);
    EXPECT_TRUE(real_handle != nullptr);
  } else {
    EXPECT_EQ(result_status(real_result), SCANNER_STATUS_NOT_SUPPORTED);
    EXPECT_EQ(real_handle, nullptr);
  }
  scanner_handle_destroy(real_handle);
#endif
  EXPECT_EQ(result_status(scanner_handle_create(0, nullptr, 0, &handle)), SCANNER_STATUS_OK);
  EXPECT_TRUE(handle != nullptr);
  if (handle == nullptr) {
    return;
  }

  scanner_device_info info{};
  EXPECT_EQ(result_status(scanner_handle_get_info(handle, &info)), SCANNER_STATUS_OK);
  EXPECT_EQ(info.vendor_id, std::uint16_t{0x04B8});
  EXPECT_EQ(info.product_id, std::uint16_t{0x0139});
  EXPECT_EQ(info.model_id, std::uint16_t{0x8B});
  EXPECT_EQ(fixed_string(std::span(info.name)), std::string("Epson Perfection V30 SE"));
  EXPECT_EQ(fixed_string(std::span(info.firmware_sha256)),
            std::string(scanner::core::kV30SeWindowsFirmwareSha256));
  EXPECT_EQ(result_status(scanner_handle_get_info(handle, nullptr)), SCANNER_STATUS_INVALID_ARGUMENT);

  auto const options = make_c_scan_options();
  scanner_image_view view{};
  view.width = 999;
  std::size_t required = 0;
  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &options, &view, nullptr, 0, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(required, std::size_t{16U} * 8U * 6U);
  EXPECT_EQ(view.width, 0U);
  EXPECT_EQ(view.pixels, nullptr);

  EXPECT_EQ(result_status(scanner_handle_open(handle)), SCANNER_STATUS_OK);
  EXPECT_EQ(result_status(scanner_handle_open(handle)), SCANNER_STATUS_INVALID_ARGUMENT);

  std::array<std::uint8_t, 8> tiny{};
  EXPECT_EQ(
    result_status(scanner_handle_scan(
      handle, &options, &view, tiny.data(), tiny.size(), &required, nullptr, nullptr, nullptr, nullptr)),
    SCANNER_STATUS_BUFFER_TOO_SMALL);
  EXPECT_EQ(required, std::size_t{16U} * 8U * 6U);
  EXPECT_EQ(view.width, 0U);
  EXPECT_EQ(view.pixels, nullptr);
  EXPECT_TRUE(std::ranges::all_of(tiny, [](const std::uint8_t value) -> bool { return value == 0; }));

  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &options, &view, nullptr, required, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_BUFFER_TOO_SMALL);

  std::uint8_t* pixels = nullptr;
  EXPECT_EQ(result_status(scanner_buffer_alloc(required, &pixels)), SCANNER_STATUS_OK);
  EXPECT_TRUE(pixels != nullptr);
  if (pixels == nullptr) {
    scanner_handle_destroy(handle);
    return;
  }

  CProgressContext progress_context;
  EXPECT_EQ(result_status(scanner_handle_scan(handle,
                                              &options,
                                              &view,
                                              pixels,
                                              required,
                                              &required,
                                              c_progress_callback,
                                              &progress_context,
                                              c_no_cancel_callback,
                                              nullptr)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(progress_context.calls, 8);
  EXPECT_EQ(progress_context.rows, 8U);
  EXPECT_EQ(progress_context.total_rows, 8U);
  EXPECT_EQ(progress_context.fraction, 1.0);
  EXPECT_EQ(view.width, 16U);
  EXPECT_EQ(view.height, 8U);
  EXPECT_EQ(view.bit_depth, 16U);
  EXPECT_EQ(view.channels, 3U);
  EXPECT_EQ(view.row_stride, 96U);
  EXPECT_EQ(view.pixel_format[0], std::uint32_t{SCANNER_PIXEL_FORMAT_RGB16});
  EXPECT_EQ(view.pixel_format[1], 0U);
  EXPECT_EQ(view.pixels, pixels);
  EXPECT_EQ(view.pixels_size, required);
  const auto pixel_bytes = std::as_bytes(std::span(pixels, required));
  EXPECT_EQ(read_le16(pixel_bytes.subspan(0, 2)), std::uint16_t{64});
  EXPECT_EQ(read_le16(pixel_bytes.subspan(2, 2)), std::uint16_t{4160});
  EXPECT_EQ(read_le16(pixel_bytes.subspan(4, 2)), std::uint16_t{8256});

  auto raw_options = options;
  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &raw_options, &view, pixels, required, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(view.width, 16U);
  EXPECT_EQ(view.height, 8U);
  auto bad_flags = options;
  bad_flags.flags = 0x80000000U;
  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &bad_flags, &view, pixels, required, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  scanner_shading_map_info shading_info{};
  std::size_t shading_samples = 0;
  EXPECT_EQ(result_status(
              scanner_handle_get_shading_map(handle, &shading_info, nullptr, nullptr, 0, &shading_samples)),
            SCANNER_STATUS_NOT_SUPPORTED);
  EXPECT_EQ(result_status(
              scanner_handle_get_shading_map(nullptr, &shading_info, nullptr, nullptr, 0, &shading_samples)),
            SCANNER_STATUS_INVALID_ARGUMENT);

  auto cancelled_scan = scanner_handle_scan(
    handle, &options, &view, pixels, required, &required, nullptr, nullptr, c_cancel_callback, nullptr);
  EXPECT_EQ(cancelled_scan.status, SCANNER_STATUS_CANCELLED);
  EXPECT_EQ(cancelled_scan.diagnostic.id, SCANNER_DIAGNOSTIC_SCAN_CANCELLED);
  scanner_result_free(&cancelled_scan);
  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &options, &view, pixels, required, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_OK);

  auto binary_options = options;
  binary_options.color_mode = SCANNER_COLOR_BINARY;
  binary_options.bit_depth = 8;
  binary_options.height = 4;
  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &binary_options, &view, nullptr, 0, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(required, std::size_t{64});
  EXPECT_EQ(
    result_status(scanner_handle_scan(
      handle, &binary_options, &view, pixels, required, &required, nullptr, nullptr, nullptr, nullptr)),
    SCANNER_STATUS_OK);
  EXPECT_EQ(required, std::size_t{64});
  EXPECT_EQ(view.bit_depth, 8U);
  EXPECT_EQ(view.channels, 1U);
  EXPECT_EQ(view.row_stride, 16U);
  EXPECT_EQ(view.pixel_format[0], std::uint32_t{SCANNER_PIXEL_FORMAT_GRAY8});
  EXPECT_EQ(view.pixels_size, std::size_t{64});

  auto bad_options = options;
  bad_options.bit_depth = 7;
  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &bad_options, &view, pixels, required, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  bad_options = options;
  bad_options.block_lines = 256;
  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &bad_options, &view, pixels, required, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  bad_options = options;
  bad_options.x_dpi = 70000;
  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &bad_options, &view, pixels, required, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  bad_options = options;
  bad_options.x_dpi = 600;
  bad_options.y_dpi = 300;
  EXPECT_EQ(result_status(scanner_handle_scan(
              handle, &bad_options, &view, pixels, required, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_NOT_SUPPORTED);

  EXPECT_EQ(result_status(scanner_handle_scan(
              nullptr, &options, &view, pixels, required, &required, nullptr, nullptr, nullptr, nullptr)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(result_status(scanner_handle_cancel(nullptr)), SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(result_status(scanner_handle_cancel(handle)), SCANNER_STATUS_OK);
  EXPECT_EQ(result_status(scanner_handle_scan(handle,
                                              &options,
                                              &view,
                                              pixels,
                                              std::size_t{16U} * 8U * 6U,
                                              &required,
                                              nullptr,
                                              nullptr,
                                              nullptr,
                                              nullptr)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(result_status(scanner_handle_close(handle)), SCANNER_STATUS_OK);
  EXPECT_EQ(result_status(scanner_handle_close(handle)), SCANNER_STATUS_OK);
  EXPECT_EQ(result_status(scanner_handle_scan(handle,
                                              &options,
                                              &view,
                                              pixels,
                                              std::size_t{16U} * 8U * 6U,
                                              &required,
                                              nullptr,
                                              nullptr,
                                              nullptr,
                                              nullptr)),
            SCANNER_STATUS_INVALID_ARGUMENT);

  scanner_buffer_free(pixels);
  scanner_buffer_free(nullptr);
  std::uint8_t sentinel = 0;
  std::uint8_t* zero_buffer = &sentinel;
  EXPECT_EQ(result_status(scanner_buffer_alloc(0, &zero_buffer)), SCANNER_STATUS_OK);
  EXPECT_EQ(zero_buffer, nullptr);
  EXPECT_EQ(result_status(scanner_buffer_alloc(16, nullptr)), SCANNER_STATUS_INVALID_ARGUMENT);
  scanner_handle_destroy(handle);
  scanner_handle_destroy(nullptr);

#if SCANNER_HAVE_LIBUSB
  EXPECT_EQ(scanner_libusb_install_transport_backend(), 0);
  EXPECT_TRUE(
    static_cast<bool>(scanner::core::registered_transport_factory(SCANNER_TRANSPORT_BACKEND_LIBUSB)));
  scanner_handle* libusb_handle = nullptr;
  EXPECT_EQ(result_status(scanner_handle_create(1, nullptr, 0, &libusb_handle)), SCANNER_STATUS_OK);
  EXPECT_TRUE(libusb_handle != nullptr);
  scanner_handle_destroy(libusb_handle);

  std::size_t device_count = 1;
  EXPECT_EQ(result_status(scanner_libusb_enumerate_devices(0xFFFF, 0xFFFF, nullptr, 0, nullptr)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(result_status(scanner_libusb_enumerate_devices(0xFFFF, 0xFFFF, nullptr, 1, &device_count)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(device_count, std::size_t{0});
  EXPECT_EQ(result_status(scanner_libusb_enumerate_devices(0xFFFF, 0xFFFF, nullptr, 0, &device_count)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(device_count, std::size_t{0});
  scanner_libusb_device_info probe{};
  EXPECT_EQ(result_status(scanner_libusb_enumerate_devices(0xFFFF, 0xFFFF, &probe, 1, &device_count)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(device_count, std::size_t{0});
#endif
#if SCANNER_HAVE_USBSCAN
  EXPECT_EQ(scanner_usbscan_install_transport_backend(), 0);
  EXPECT_TRUE(
    static_cast<bool>(scanner::core::registered_transport_factory(SCANNER_TRANSPORT_BACKEND_USBSCAN)));
  scanner_handle* usbscan_handle = nullptr;
  EXPECT_EQ(result_status(scanner_handle_create(2, nullptr, 0, &usbscan_handle)), SCANNER_STATUS_OK);
  EXPECT_TRUE(usbscan_handle != nullptr);
  scanner_handle_destroy(usbscan_handle);

  std::size_t usbscan_count = 1;
  EXPECT_EQ(result_status(scanner_usbscan_enumerate_devices(0xFFFF, 0xFFFF, nullptr, 0, nullptr)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(result_status(scanner_usbscan_enumerate_devices(0xFFFF, 0xFFFF, nullptr, 1, &usbscan_count)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(usbscan_count, std::size_t{0});
  EXPECT_EQ(result_status(scanner_usbscan_enumerate_devices(0xFFFF, 0xFFFF, nullptr, 0, &usbscan_count)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(usbscan_count, std::size_t{0});
  scanner_usbscan_device_info usbscan_probe{};
  EXPECT_EQ(
    result_status(scanner_usbscan_enumerate_devices(0xFFFF, 0xFFFF, &usbscan_probe, 1, &usbscan_count)),
    SCANNER_STATUS_OK);
  EXPECT_EQ(usbscan_count, std::size_t{0});
#endif
}
