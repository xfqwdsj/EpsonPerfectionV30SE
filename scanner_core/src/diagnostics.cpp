#include "scanner/core/error.hpp"
#include "scanner/scanner_diagnostics.h"
#include "scanner/scanner_transport_support.h"

#include <cstdlib>
#include <cstring>
#include <limits>
#include <span>
#include <variant>

namespace scanner::core {
namespace {

void fill_payload(const PathPayload& payload, scanner_result& result) noexcept {
  if (payload.value.size() == std::numeric_limits<std::size_t>::max()) {
    return;
  }
  // Allocated for the C ABI and released by scanner_result_free.
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory)
  auto* const text = static_cast<char*>(std::malloc(payload.value.size() + 1U));
  if (text == nullptr) {
    return;
  }
  if (!payload.value.empty()) {
    std::memcpy(text, payload.value.data(), payload.value.size());
  }
  std::span(text, payload.value.size() + 1U).back() = '\0';
  result.owned_text = text;
  result.owned_text_length = payload.value.size();
  result.diagnostic.payload_kind = SCANNER_DIAGNOSTIC_PAYLOAD_PATH;
  result.diagnostic.path.data = text;
  result.diagnostic.path.length = payload.value.size();
}

void fill_payload(const SizePayload& payload, scanner_result& result) noexcept {
  result.diagnostic.payload_kind = SCANNER_DIAGNOSTIC_PAYLOAD_SIZE;
  result.diagnostic.size = scanner_size_payload{.expected = payload.expected, .actual = payload.actual};
}

#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
void fill_payload(const LibusbPayload& payload, scanner_result& result) noexcept {
  result.diagnostic.payload_kind = SCANNER_DIAGNOSTIC_PAYLOAD_LIBUSB;
  result.diagnostic.libusb =
    scanner_libusb_payload{.operation = payload.operation, .error_code = payload.error_code};
}
#endif

void fill_payload(const UsbTransferPayload& payload, scanner_result& result) noexcept {
  result.diagnostic.payload_kind = SCANNER_DIAGNOSTIC_PAYLOAD_USB_TRANSFER;
  result.diagnostic.transfer = scanner_usb_transfer_payload{
    .direction = payload.direction,
    .timeout_ms = payload.timeout_ms,
    .error_code = payload.error_code,
    .bounded = payload.bounded ? 1U : 0U,
  };
}

void fill_payload(const RangePayload& payload, scanner_result& result) noexcept {
  result.diagnostic.payload_kind = SCANNER_DIAGNOSTIC_PAYLOAD_RANGE;
  result.diagnostic.range = scanner_range_payload{
    .value = payload.value,
    .minimum = payload.minimum,
    .maximum = payload.maximum,
    .bounded = payload.bounded ? 1U : 0U,
  };
}

void fill_payload(const ImagePayload& payload, scanner_result& result) noexcept {
  result.diagnostic.payload_kind = SCANNER_DIAGNOSTIC_PAYLOAD_IMAGE;
  result.diagnostic.image = scanner_image_payload{
    .width = payload.width,
    .height = payload.height,
    .channels = payload.channels,
    .bit_depth = payload.bit_depth,
  };
}

void fill_payload(const ScanGeometryPayload& payload, scanner_result& result) noexcept {
  result.diagnostic.payload_kind = SCANNER_DIAGNOSTIC_PAYLOAD_SCAN_GEOMETRY;
  result.diagnostic.scan_geometry = scanner_scan_geometry_payload{
    .x_dpi = payload.x_dpi,
    .y_dpi = payload.y_dpi,
    .left = payload.left,
    .top = payload.top,
    .width = payload.width,
    .height = payload.height,
  };
}

void fill_payload(const ProtocolPayload& payload, scanner_result& result) noexcept {
  result.diagnostic.payload_kind = SCANNER_DIAGNOSTIC_PAYLOAD_PROTOCOL;
  result.diagnostic.protocol = scanner_protocol_payload{
    .command = payload.command,
    .expected = payload.expected,
    .actual = payload.actual,
    .reserved = 0,
  };
}

void fill_payload(const RowsPayload& payload, scanner_result& result) noexcept {
  result.diagnostic.payload_kind = SCANNER_DIAGNOSTIC_PAYLOAD_ROWS;
  result.diagnostic.rows = scanner_rows_payload{.received = payload.received, .expected = payload.expected};
}

void fill_payload(const UsbDevicePayload& payload, scanner_result& result) noexcept {
  result.diagnostic.payload_kind = SCANNER_DIAGNOSTIC_PAYLOAD_USB_DEVICE;
  result.diagnostic.usb_device = scanner_usb_device_payload{
    .expected_vendor_id = payload.expected_vendor_id,
    .expected_product_id = payload.expected_product_id,
    .actual_vendor_id = payload.actual_vendor_id,
    .actual_product_id = payload.actual_product_id,
    .last_operation = payload.last_operation,
    .last_error_code = payload.last_error_code,
  };
}

void fill_payload(const PlatformErrorPayload& payload, scanner_result& result) noexcept {
  result.diagnostic.payload_kind = SCANNER_DIAGNOSTIC_PAYLOAD_PLATFORM;
  result.diagnostic.platform = scanner_platform_error_payload{.code = payload.code};
}

void fill_payload(const AllowedValuesPayload& payload, scanner_result& result) noexcept {
  result.diagnostic.payload_kind = SCANNER_DIAGNOSTIC_PAYLOAD_ALLOWED_VALUES;
  result.diagnostic.allowed_values = scanner_allowed_values_payload{
    .value = payload.value,
    .values = payload.values.data(),
    .count = payload.values.size(),
  };
}

} // namespace

auto make_c_result(const Error& error) noexcept -> scanner_result {
  scanner_result result{};
  result.status = error.status;
  result.diagnostic.id = error.id;
  result.diagnostic.payload_kind = SCANNER_DIAGNOSTIC_PAYLOAD_NONE;
  if (const auto* const path_payload = std::get_if<PathPayload>(&error.payload)) {
    fill_payload(*path_payload, result);
  } else if (const auto* const size_payload = std::get_if<SizePayload>(&error.payload)) {
    fill_payload(*size_payload, result);
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  } else if (const auto* const libusb_payload = std::get_if<LibusbPayload>(&error.payload)) {
    fill_payload(*libusb_payload, result);
#endif
  } else if (const auto* const transfer_payload = std::get_if<UsbTransferPayload>(&error.payload)) {
    fill_payload(*transfer_payload, result);
  } else if (const auto* const range_payload = std::get_if<RangePayload>(&error.payload)) {
    fill_payload(*range_payload, result);
  } else if (const auto* const image_payload = std::get_if<ImagePayload>(&error.payload)) {
    fill_payload(*image_payload, result);
  } else if (const auto* const geometry_payload = std::get_if<ScanGeometryPayload>(&error.payload)) {
    fill_payload(*geometry_payload, result);
  } else if (const auto* const protocol_payload = std::get_if<ProtocolPayload>(&error.payload)) {
    fill_payload(*protocol_payload, result);
  } else if (const auto* const rows_payload = std::get_if<RowsPayload>(&error.payload)) {
    fill_payload(*rows_payload, result);
  } else if (const auto* const device_payload = std::get_if<UsbDevicePayload>(&error.payload)) {
    fill_payload(*device_payload, result);
  } else if (const auto* const platform_payload = std::get_if<PlatformErrorPayload>(&error.payload)) {
    fill_payload(*platform_payload, result);
  } else if (const auto* const allowed_values_payload = std::get_if<AllowedValuesPayload>(&error.payload)) {
    fill_payload(*allowed_values_payload, result);
  }
  return result;
}

auto make_c_success() noexcept -> scanner_result {
  scanner_result result{};
  result.status = SCANNER_STATUS_OK;
  result.diagnostic.id = SCANNER_DIAGNOSTIC_NONE;
  result.diagnostic.payload_kind = SCANNER_DIAGNOSTIC_PAYLOAD_NONE;
  return result;
}

auto make_c_error(const scanner_status status, const scanner_diagnostic_id id) noexcept -> scanner_result {
  scanner_result result{};
  result.status = status;
  result.diagnostic.id = id;
  result.diagnostic.payload_kind = SCANNER_DIAGNOSTIC_PAYLOAD_NONE;
  return result;
}

} // namespace scanner::core

extern "C" void scanner_result_free(scanner_result* const result) {
  if (result == nullptr) {
    return;
  }
  std::free(result->owned_text); // NOLINT(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory) --
                                 // pairs with diagnostics.cpp malloc.
  *result = scanner_result{};
}
