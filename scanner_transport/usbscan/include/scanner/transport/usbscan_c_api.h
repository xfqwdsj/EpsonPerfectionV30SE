#ifndef SCANNER_TRANSPORT_USBSCAN_C_API_H
#define SCANNER_TRANSPORT_USBSCAN_C_API_H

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
static constexpr uint32_t SCANNER_USBSCAN_STRING_CAPACITY = 64U;

#ifdef __cplusplus
extern "C" {
// NOLINTBEGIN(modernize-use-trailing-return-type) -- exported C ABI declarations must stay valid C.
#endif

/**
 * @brief Matching still-image class device description exposed by the usbscan backend.
 * @details `configuration_value` and `interface_number` are zero because usbscan.sys does not
 * expose those USB configuration fields. `serial` is empty because this transport does not
 * extract a serial string from the usbscan interface. Fields unavailable from the usbscan
 * interface are zeroed. All char arrays are NUL-terminated and truncated to capacity.
 */
typedef struct scanner_usbscan_device_info {
  uint16_t vendor_id;
  uint16_t product_id;
  uint8_t bus_number;
  uint8_t address;
  uint8_t configuration_value;
  uint8_t interface_number;
  uint8_t bulk_in_endpoint;
  uint8_t bulk_out_endpoint;
  char product[SCANNER_USBSCAN_STRING_CAPACITY];
  char serial[SCANNER_USBSCAN_STRING_CAPACITY];
} scanner_usbscan_device_info;

/**
 * @brief Installs the usbscan transport factory used by C ABI backend kind 2.
 * @details Call once from a Windows bootstrap before scanner_handle_create(2, ...). The installed
 * factory has process lifetime and does not need to be removed. Repeated or concurrent calls are safe.
 * @return SCANNER_STATUS_OK (0) on success, SCANNER_STATUS_OUT_OF_MEMORY on allocation failure,
 * SCANNER_STATUS_INTERNAL on other C++ exceptions.
 */
int scanner_usbscan_install_transport_backend();

/**
 * @brief Enumerates visible usbscan still-image devices matching the requested VID/PID.
 * @details The call opens each matching candidate interface only long enough to query the driver
 * identity and pipe configuration; it does not start a transfer or claim a USB interface.
 * `out_count` must not be NULL; a NULL value returns SCANNER_STATUS_INVALID_ARGUMENT with
 * SCANNER_DIAGNOSTIC_INVALID_REQUIRED_SIZE_POINTER. If `out_devices` is NULL, `capacity` must be
 * zero and the function performs a count query; a NULL array with non-zero capacity returns
 * SCANNER_STATUS_INVALID_ARGUMENT with SCANNER_DIAGNOSTIC_NULL_POINTER. If `capacity` is smaller
 * than the total count, the function writes nothing to `out_devices`, stores the total in
 * `*out_count`, and returns SCANNER_STATUS_BUFFER_TOO_SMALL. Otherwise the first `*out_count`
 * records are filled. A count of zero is not an error. The caller owns the output buffer and must
 * not share it while this function runs; concurrent calls are permitted when they use distinct
 * output storage. Release the result with scanner_result_free().
 * @param vendor_id USB vendor ID to match.
 * @param product_id USB product ID to match.
 * @param out_devices Destination array, or NULL for a count query.
 * @param capacity Number of records available in `out_devices`; must be zero when NULL.
 * @param out_count Required non-NULL pointer receiving the total matching-device count.
 * @return Value-returned result; release with scanner_result_free(). On success the result has
 * SCANNER_STATUS_OK; on failure structured diagnostics are preserved.
 */
scanner_result scanner_usbscan_enumerate_devices(uint16_t vendor_id,
                                                 uint16_t product_id,
                                                 scanner_usbscan_device_info* out_devices,
                                                 size_t capacity,
                                                 size_t* out_count);

#ifdef __cplusplus
// NOLINTEND(modernize-use-trailing-return-type)
}
#endif

#endif
