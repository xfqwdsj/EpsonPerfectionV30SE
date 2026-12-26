#ifndef SCANNER_TRANSPORT_LIBUSB_C_API_H
#define SCANNER_TRANSPORT_LIBUSB_C_API_H

// Fixed C ABI buffer capacity; C headers cannot use constexpr declarations.
// NOLINTNEXTLINE(cppcoreguidelines-macro-to-enum,modernize-macro-to-enum,cppcoreguidelines-macro-usage)
#define SCANNER_LIBUSB_STRING_CAPACITY 64U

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
 * installed factory has process lifetime and does not need to be removed.
 * @return 0 on success.
 */
int scanner_libusb_install_transport_backend();

/**
 * @brief Enumerates visible USB devices matching the requested VID/PID without claiming interfaces.
 * @details Reads descriptors only and does not open the device for I/O. `out_count` is required.
 * If `out_devices` is NULL, `capacity` must be zero and the function performs a count query,
 * writing the total number of matching devices to `*out_count`. If `capacity` is smaller than
 * the total count, the function writes nothing to `out_devices`, stores the total count in
 * `*out_count`, and returns SCANNER_STATUS_BUFFER_TOO_SMALL. Otherwise, the first `*out_count`
 * records are filled; each `product` and `serial` field is NUL-terminated UTF-8 truncated to
 * its fixed array size. Except for the size-query and buffer-too-small cases, any failure sets
 * `*out_count` to zero. A count of zero is not an error. The caller owns the output buffer and
 * must not share it while this function runs. Structured libusb failures are preserved in the
 * returned diagnostic payload; release the result with scanner_result_free().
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
