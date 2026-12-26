#ifndef SCANNER_TRANSPORT_REGISTRY_C_API_H
#define SCANNER_TRANSPORT_REGISTRY_C_API_H

#include "scanner/scanner_c_api.h"

#ifdef __cplusplus
extern "C" {
// NOLINTBEGIN(modernize-use-trailing-return-type) -- exported C ABI declarations must stay valid C.
#endif

/** @brief Compile-time and runtime availability of one scanner transport backend. */
typedef struct scanner_transport_backend_info {
  uint8_t compiled;  /* Non-zero when the implementation is present in this process. */
  uint8_t installed; /* Non-zero when a transport factory is registered in scanner_core. */
  uint8_t available; /* Non-zero when a scanner handle can be created with this backend. */
  uint8_t reserved;
} scanner_transport_backend_info;

/**
 * @brief Attempts to install one known transport backend and returns its resulting state.
 * @details `backend` is one of the stable scanner_transport_backend values. The call is
 * idempotent and thread-safe. A known backend not included in the linked registry returns
 * SCANNER_STATUS_NOT_SUPPORTED with compiled/installed/available all zero. An unknown numeric
 * value returns SCANNER_STATUS_INVALID_ARGUMENT with SCANNER_DIAGNOSTIC_INVALID_BACKEND_KIND.
 * On failure, *out_info is still zeroed or contains the observed partial state when non-NULL.
 * @param backend Backend ID to install.
 * @param out_info Required caller-owned output receiving the resulting backend state.
 * @return Value-returned result; release with scanner_result_free().
 */
scanner_result scanner_transport_backend_try_install(scanner_transport_backend backend,
                                                     scanner_transport_backend_info* out_info);

/**
 * @brief Queries one known transport backend without attempting installation.
 * @details Returns SCANNER_STATUS_OK for every known enum value, including backends not linked
 * into this registry. Unknown numeric backend values return SCANNER_STATUS_INVALID_ARGUMENT with
 * SCANNER_DIAGNOSTIC_INVALID_BACKEND_KIND. `out_info` is required and is zeroed before querying.
 * @param backend Backend ID to query.
 * @param out_info Required caller-owned output receiving compiled/installed/available flags.
 * @return Value-returned result; release with scanner_result_free().
 */
scanner_result scanner_transport_backend_get_info(scanner_transport_backend backend,
                                                  scanner_transport_backend_info* out_info);

#ifdef __cplusplus
// NOLINTEND(modernize-use-trailing-return-type)
}
#endif

#endif
