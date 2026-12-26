#ifndef SCANNER_TRANSPORT_MOCK_C_API_H
#define SCANNER_TRANSPORT_MOCK_C_API_H

#ifdef __cplusplus
extern "C" {
// NOLINTBEGIN(modernize-use-trailing-return-type) -- exported C ABI declarations must stay valid C.
#endif

/**
 * @brief Installs the mock transport factory used by scanner_handle_create(0, ...).
 * @details Call from the application or test bootstrap when the mock transport target is linked.
 * Repeated calls replace the process-wide mock factory with an equivalent zero-initialized one.
 * @return 0 on success.
 */
int scanner_mock_install_transport_backend();

#ifdef __cplusplus
// NOLINTEND(modernize-use-trailing-return-type)
}
#endif

#endif
