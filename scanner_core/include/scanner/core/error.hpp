#ifndef SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_ERROR_HPP
#define SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_ERROR_HPP

#include "scanner/scanner_diagnostics.h"
#include "scanner/scanner_transport_support.h"

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace scanner::core {

/** @brief Typed path payload used by diagnostics that refer to a filesystem path. */
struct PathPayload {
  std::string value;
};

/** @brief Expected and actual byte or element counts. */
struct SizePayload {
  std::uint64_t expected{0};
  std::uint64_t actual{0};
};

#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
/** @brief Numeric libusb error code and the operation that returned it. */
struct LibusbPayload {
  scanner_usb_operation operation{SCANNER_USB_OPERATION_NONE};
  std::int32_t error_code{0};
};
#endif

/** @brief Bulk-transfer context, optionally producing no transport call. */
struct UsbTransferPayload {
  scanner_usb_direction direction{SCANNER_USB_DIRECTION_NONE};
  std::int64_t timeout_ms{0};
  std::int32_t error_code{0};
  bool bounded{false};
};

/** @brief Numeric value with optional inclusive validation bounds. */
struct RangePayload {
  double value{0.0};
  double minimum{0.0};
  double maximum{0.0};
  bool bounded{false};
};

/** @brief Image geometry and channel depth. */
struct ImagePayload {
  std::uint32_t width{0};
  std::uint32_t height{0};
  std::uint32_t channels{0};
  std::uint32_t bit_depth{0};
};

/** @brief Scan or capability geometry. */
struct ScanGeometryPayload {
  std::uint32_t x_dpi{0};
  std::uint32_t y_dpi{0};
  std::uint32_t left{0};
  std::uint32_t top{0};
  std::uint32_t width{0};
  std::uint32_t height{0};
};

/** @brief Protocol command and expected/actual response bytes. */
struct ProtocolPayload {
  std::uint8_t command{0};
  std::uint8_t expected{0};
  std::uint8_t actual{0};
};

/** @brief Row transfer progress. */
struct RowsPayload {
  std::uint32_t received{0};
  std::uint32_t expected{0};
};

/** @brief USB identity comparison and optional last transport fault. */
struct UsbDevicePayload {
  std::uint16_t expected_vendor_id{0};
  std::uint16_t expected_product_id{0};
  std::uint16_t actual_vendor_id{0};
  std::uint16_t actual_product_id{0};
  scanner_usb_operation last_operation{SCANNER_USB_OPERATION_NONE};
  std::int32_t last_error_code{0};
};

/** @brief Native platform error code (for example NSError or VkResult). */
struct PlatformErrorPayload {
  std::int64_t code{0};
};

/**
 * @brief Invalid discrete integer value and a borrowed immutable legal-value set.
 * @details values must reference static-lifetime storage; the payload does not own or copy it.
 */
struct AllowedValuesPayload {
  std::int64_t value{0};
  std::span<const std::int64_t> values;
};

/** @brief Type-safe diagnostic payload with only target-platform backend alternatives. */
using DiagnosticPayload = std::variant<std::monostate,
                                       PathPayload,
                                       SizePayload,
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
                                       LibusbPayload,
#endif
                                       UsbTransferPayload,
                                       RangePayload,
                                       ImagePayload,
                                       ScanGeometryPayload,
                                       ProtocolPayload,
                                       RowsPayload,
                                       UsbDevicePayload,
                                       PlatformErrorPayload,
                                       AllowedValuesPayload>;

/** @brief Operation failure carrying a stable status, diagnostic ID, and typed payload. */
struct Error {
  scanner_status status{SCANNER_STATUS_INTERNAL};
  scanner_diagnostic_id id{SCANNER_DIAGNOSTIC_INTERNAL_INVARIANT};
  DiagnosticPayload payload;
};

/** @brief Unified expected result type used by all core operations. */
template <typename T> using Result = std::expected<T, Error>;

/**
 * @brief Returns the payload kind corresponding to a diagnostic payload variant.
 * @param payload Diagnostic payload.
 * @return Matching C ABI payload kind.
 */
[[nodiscard]] inline auto diagnostic_payload_kind(const DiagnosticPayload& payload) noexcept
  -> scanner_diagnostic_payload_kind {
  return std::visit(
    []<typename Payload>(const Payload&) noexcept -> scanner_diagnostic_payload_kind {
      using Value = std::decay_t<Payload>;
      if constexpr (std::is_same_v<Value, std::monostate>) {
        return SCANNER_DIAGNOSTIC_PAYLOAD_NONE;
      } else if constexpr (std::is_same_v<Value, PathPayload>) {
        return SCANNER_DIAGNOSTIC_PAYLOAD_PATH;
      } else if constexpr (std::is_same_v<Value, SizePayload>) {
        return SCANNER_DIAGNOSTIC_PAYLOAD_SIZE;
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
      } else if constexpr (std::is_same_v<Value, LibusbPayload>) {
        return SCANNER_DIAGNOSTIC_PAYLOAD_LIBUSB;
#endif
      } else if constexpr (std::is_same_v<Value, UsbTransferPayload>) {
        return SCANNER_DIAGNOSTIC_PAYLOAD_USB_TRANSFER;
      } else if constexpr (std::is_same_v<Value, RangePayload>) {
        return SCANNER_DIAGNOSTIC_PAYLOAD_RANGE;
      } else if constexpr (std::is_same_v<Value, ImagePayload>) {
        return SCANNER_DIAGNOSTIC_PAYLOAD_IMAGE;
      } else if constexpr (std::is_same_v<Value, ScanGeometryPayload>) {
        return SCANNER_DIAGNOSTIC_PAYLOAD_SCAN_GEOMETRY;
      } else if constexpr (std::is_same_v<Value, ProtocolPayload>) {
        return SCANNER_DIAGNOSTIC_PAYLOAD_PROTOCOL;
      } else if constexpr (std::is_same_v<Value, RowsPayload>) {
        return SCANNER_DIAGNOSTIC_PAYLOAD_ROWS;
      } else if constexpr (std::is_same_v<Value, UsbDevicePayload>) {
        return SCANNER_DIAGNOSTIC_PAYLOAD_USB_DEVICE;
      } else if constexpr (std::is_same_v<Value, PlatformErrorPayload>) {
        return SCANNER_DIAGNOSTIC_PAYLOAD_PLATFORM;
      } else if constexpr (std::is_same_v<Value, AllowedValuesPayload>) {
        return SCANNER_DIAGNOSTIC_PAYLOAD_ALLOWED_VALUES;
      } else {
        static_assert(!std::is_same_v<Value, Value>, "unhandled DiagnosticPayload alternative");
        return SCANNER_DIAGNOSTIC_PAYLOAD_NONE;
      }
    },
    payload);
}

/**
 * @brief Constructs an error without a typed payload.
 * @param status Stable operation status.
 * @param id Stable diagnostic identifier.
 * @return Error value.
 */
[[nodiscard]] inline auto make_error(const scanner_status status, const scanner_diagnostic_id id) noexcept
  -> Error {
  return Error{.status = status, .id = id, .payload = std::monostate{}};
}

/**
 * @brief Constructs an error with a typed payload.
 * @param status Stable operation status.
 * @param id Stable diagnostic identifier.
 * @param payload Typed diagnostic payload.
 * @return Error value.
 */
[[nodiscard]] inline auto
make_error(const scanner_status status, const scanner_diagnostic_id id, DiagnosticPayload payload) -> Error {
  return Error{.status = status, .id = id, .payload = std::move(payload)};
}

/** @brief Constructs an error whose payload is a copied path. */
[[nodiscard]] inline auto make_path_error(const scanner_status status,
                                          const scanner_diagnostic_id id,
                                          const std::string_view path) -> Error {
  return make_error(status, id, PathPayload{.value = std::string(path)});
}

/** @brief Constructs an error whose payload holds expected and actual counts. */
[[nodiscard]] inline auto make_size_error(const scanner_status status,
                                          const scanner_diagnostic_id id,
                                          const std::uint64_t expected,
                                          const std::uint64_t actual) noexcept -> Error {
  return make_error(status, id, SizePayload{.expected = expected, .actual = actual});
}

#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
/** @brief Constructs an error with a libusb operation and numeric result code. */
[[nodiscard]] inline auto make_libusb_error(const scanner_status status,
                                            const scanner_diagnostic_id id,
                                            const scanner_usb_operation operation,
                                            const std::int32_t error_code) noexcept -> Error {
  return make_error(status, id, LibusbPayload{.operation = operation, .error_code = error_code});
}
#endif

/** @brief Constructs an error with a directional USB transfer context. */
[[nodiscard]] inline auto make_transfer_error(const scanner_status status,
                                              const scanner_diagnostic_id id,
                                              const scanner_usb_direction direction,
                                              const std::int64_t timeout_ms,
                                              const std::int32_t error_code = 0,
                                              const bool bounded = true) noexcept -> Error {
  return make_error(status,
                    id,
                    UsbTransferPayload{
                      .direction = direction,
                      .timeout_ms = timeout_ms,
                      .error_code = error_code,
                      .bounded = bounded,
                    });
}

/** @brief Constructs an error with a numeric value and optional bounds. */
[[nodiscard]] inline auto make_range_error(const scanner_status status,
                                           const scanner_diagnostic_id id,
                                           const double value,
                                           const double minimum = 0.0,
                                           const double maximum = 0.0,
                                           const bool bounded = false) noexcept -> Error {
  return make_error(
    status, id, RangePayload{.value = value, .minimum = minimum, .maximum = maximum, .bounded = bounded});
}

/** @brief Constructs an error with a discrete invalid value and borrowed static allowed values. */
[[nodiscard]] inline auto make_allowed_values_error(const scanner_status status,
                                                    const scanner_diagnostic_id id,
                                                    const std::int64_t value,
                                                    const std::span<const std::int64_t> values) noexcept
  -> Error {
  return make_error(status, id, AllowedValuesPayload{.value = value, .values = values});
}

/** @brief Constructs an error with image geometry. */
[[nodiscard]] inline auto make_image_error(const scanner_status status,
                                           const scanner_diagnostic_id id,
                                           const std::uint32_t width,
                                           const std::uint32_t height,
                                           const std::uint32_t channels,
                                           const std::uint32_t bit_depth) noexcept -> Error {
  return make_error(
    status, id, ImagePayload{.width = width, .height = height, .channels = channels, .bit_depth = bit_depth});
}

/** @brief Constructs an error with scan or capability geometry. */
[[nodiscard]] inline auto make_scan_geometry_error(const scanner_status status,
                                                   const scanner_diagnostic_id id,
                                                   const std::uint32_t x_dpi,
                                                   const std::uint32_t y_dpi,
                                                   const std::uint32_t left,
                                                   const std::uint32_t top,
                                                   const std::uint32_t width,
                                                   const std::uint32_t height) noexcept -> Error {
  return make_error(status,
                    id,
                    ScanGeometryPayload{
                      .x_dpi = x_dpi,
                      .y_dpi = y_dpi,
                      .left = left,
                      .top = top,
                      .width = width,
                      .height = height,
                    });
}

/** @brief Constructs an error with protocol response bytes. */
[[nodiscard]] inline auto make_protocol_error(const scanner_status status,
                                              const scanner_diagnostic_id id,
                                              const std::uint8_t command,
                                              const std::uint8_t expected,
                                              const std::uint8_t actual) noexcept -> Error {
  return make_error(status, id, ProtocolPayload{.command = command, .expected = expected, .actual = actual});
}

/** @brief Constructs an error with row progress counts. */
[[nodiscard]] inline auto make_rows_error(const scanner_status status,
                                          const scanner_diagnostic_id id,
                                          const std::uint32_t received,
                                          const std::uint32_t expected) noexcept -> Error {
  return make_error(status, id, RowsPayload{.received = received, .expected = expected});
}

/** @brief Constructs an error with USB identity comparison data. */
[[nodiscard]] inline auto
make_usb_device_error(const scanner_status status,
                      const scanner_diagnostic_id id,
                      const std::uint16_t expected_vendor_id,
                      const std::uint16_t expected_product_id,
                      const std::uint16_t actual_vendor_id,
                      const std::uint16_t actual_product_id,
                      const scanner_usb_operation last_operation = SCANNER_USB_OPERATION_NONE,
                      const std::int32_t last_error_code = 0) noexcept -> Error {
  return make_error(status,
                    id,
                    UsbDevicePayload{
                      .expected_vendor_id = expected_vendor_id,
                      .expected_product_id = expected_product_id,
                      .actual_vendor_id = actual_vendor_id,
                      .actual_product_id = actual_product_id,
                      .last_operation = last_operation,
                      .last_error_code = last_error_code,
                    });
}

/** @brief Constructs an error with a native platform error code. */
[[nodiscard]] inline auto make_platform_error(const scanner_status status,
                                              const scanner_diagnostic_id id,
                                              const std::int64_t code) noexcept -> Error {
  return make_error(status, id, PlatformErrorPayload{.code = code});
}

/**
 * @brief Converts a core error into the C ABI value-returned result.
 * @details The conversion is noexcept. It may allocate the optional owned text payload for
 * PathPayload; if that allocation fails, status and diagnostic ID remain intact and
 * payload_kind becomes SCANNER_DIAGNOSTIC_PAYLOAD_NONE.
 * @param error Core error to convert.
 * @return C ABI result; release with scanner_result_free().
 */
[[nodiscard]] auto make_c_result(const Error& error) noexcept -> scanner_result;

/**
 * @brief Creates a successful C ABI result.
 * @return Zero-initialized result with status SCANNER_STATUS_OK.
 */
[[nodiscard]] auto make_c_success() noexcept -> scanner_result;

/**
 * @brief Creates a payload-less C ABI error result.
 * @param status Stable status.
 * @param id Stable diagnostic ID.
 * @return C ABI result; release with scanner_result_free().
 */
[[nodiscard]] auto make_c_error(scanner_status status, scanner_diagnostic_id id) noexcept -> scanner_result;

} // namespace scanner::core

#endif // SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_ERROR_HPP
