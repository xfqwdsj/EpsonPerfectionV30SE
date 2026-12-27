#ifndef SCANNER_TRANSPORT_MOCK_C_API_H
#define SCANNER_TRANSPORT_MOCK_C_API_H

/*
 * Public C ABI header. C consumers require C23 or later; C++ consumers require C++23 or later.
 */

#ifdef __cplusplus
extern "C" {
// NOLINTBEGIN(modernize-use-trailing-return-type) -- exported C ABI declarations must stay valid C.
#endif

/**
 * @brief Installs the mock transport factory used by scanner_handle_create(0, ...).
 * @details Call from the application or test bootstrap when the mock transport target is linked.
 * The installed factory has process lifetime and does not need to be removed. Repeated calls
 * replace the process-wide mock factory with a fresh default-configured one and are thread-safe.
 * C++ exceptions never escape this C ABI: factory registration allocation failures return
 * SCANNER_STATUS_OUT_OF_MEMORY, and other exceptions return SCANNER_STATUS_INTERNAL. The registry
 * converts a nonzero return to the matching structured scanner_result diagnostic when called
 * through scanner_transport_backend_try_install().
 * @return SCANNER_STATUS_OK (0) on success; the integer value of SCANNER_STATUS_OUT_OF_MEMORY
 * on std::bad_alloc; the integer value of SCANNER_STATUS_INTERNAL on any other C++ exception.
 */
int scanner_mock_install_transport_backend();

#ifdef __cplusplus
// NOLINTEND(modernize-use-trailing-return-type)
}
#endif

#endif
