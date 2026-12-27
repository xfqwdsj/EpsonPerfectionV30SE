#ifndef SCANNER_TRANSPORT_LIBUSB_C_API_H
#define SCANNER_TRANSPORT_LIBUSB_C_API_H

/*
 * Public C ABI header. C consumers require C23 or later; C++ consumers require C++23 or later.
 */

#ifdef __cplusplus
#include <cstdint>
#else
#include <stdint.h>
#endif

#include "scanner/scanner_diagnostics.h"

// Fixed C ABI buffer capacity.
static constexpr uint32_t SCANNER_LIBUSB_STRING_CAPACITY = 64U;

#ifdef __cplusplus
extern "C" {
// NOLINTBEGIN(modernize-use-trailing-return-type) -- exported C ABI declarations must stay valid C.
#endif

typedef struct scanner_libusb_device_info {
  uint16_t vendor_id;
  uint16_t product_id;
  uint8_t bus_number;
  uint8_t address;
  uint8_t configuration_value;
  uint8_t interface_number;
  uint8_t bulk_in_endpoint;
  uint8_t bulk_out_endpoint;
  char product[SCANNER_LIBUSB_STRING_CAPACITY]; /* NUL-terminated UTF-8, truncated if necessary. */
  char serial[SCANNER_LIBUSB_STRING_CAPACITY];  /* NUL-terminated UTF-8, truncated if necessary. */
} scanner_libusb_device_info;

/**
 * @brief Installs the libusb transport factory used by C ABI backend kind 1.
 * @details Call once from the platform bootstrap before scanner_handle_create(1, ...). The
 * installed factory has process lifetime and does not need to be removed. Repeated calls replace
 * the process-wide factory and are thread-safe. C++ exceptions never escape this C ABI: factory
 * registration allocation failures return SCANNER_STATUS_OUT_OF_MEMORY, and other exceptions
 * return SCANNER_STATUS_INTERNAL. The registry converts a nonzero return to the matching
 * structured scanner_result diagnostic when called through scanner_transport_backend_try_install().
 * @return SCANNER_STATUS_OK (0) on success; the integer value of SCANNER_STATUS_OUT_OF_MEMORY
 * on std::bad_alloc; the integer value of SCANNER_STATUS_INTERNAL on any other C++ exception.
 */
int scanner_libusb_install_transport_backend();

/**
 * @brief Enumerates visible USB devices matching the requested VID/PID without claiming interfaces.
 * @details Reads descriptors and attempts to open each matching device only long enough to read
 * its product and serial string descriptors; it does not claim an interface or start a transfer.
 * `out_count` is required: a NULL value returns SCANNER_STATUS_INVALID_ARGUMENT with
 * SCANNER_DIAGNOSTIC_INVALID_REQUIRED_SIZE_POINTER. When `out_count` is non-NULL it is zeroed
 * before any validation or enumeration work. If `out_devices` is NULL, `capacity` must be zero
 * and the function performs a count query, writing the total number of matching devices to
 * `*out_count`; a NULL array with nonzero capacity returns SCANNER_STATUS_INVALID_ARGUMENT with
 * SCANNER_DIAGNOSTIC_NULL_POINTER. If `capacity` is smaller than the total count, the function
 * writes nothing to `out_devices`, stores the total count in `*out_count`, and returns
 * SCANNER_STATUS_BUFFER_TOO_SMALL. Otherwise, the first `*out_count` records are filled; each
 * `product` and `serial` field is NUL-terminated UTF-8 truncated to its fixed array size. Other
 * failures, including C++ exceptions, leave `*out_count` at zero and do not write partial device
 * records. A count of zero is not an error. C++ exceptions never escape this C ABI:
 * std::bad_alloc returns SCANNER_STATUS_OUT_OF_MEMORY with SCANNER_DIAGNOSTIC_OUT_OF_MEMORY,
 * and other exceptions return SCANNER_STATUS_INTERNAL with
 * SCANNER_DIAGNOSTIC_UNEXPECTED_EXCEPTION. Structured libusb failures are preserved in the
 * returned diagnostic payload. The caller owns the output buffer and must not share it while
 * this function runs. Release the result with scanner_result_free().
 * @param vendor_id USB vendor ID to match.
 * @param product_id USB product ID to match.
 * @param out_devices Destination array, or NULL for a count query with `capacity == 0`.
 * @param capacity Number of records available in `out_devices`; must be zero when NULL.
 * @param out_count Required non-NULL pointer receiving the total matching-device count.
 * @return Value-returned result; release with scanner_result_free(). On success the result
 * has SCANNER_STATUS_OK; on failure the structured diagnostic is preserved.
 */
scanner_result scanner_libusb_enumerate_devices(uint16_t vendor_id,
                                                uint16_t product_id,
                                                scanner_libusb_device_info* out_devices,
                                                size_t capacity,
                                                size_t* out_count);

#ifdef __cplusplus
// NOLINTEND(modernize-use-trailing-return-type)
}
#endif

#endif
