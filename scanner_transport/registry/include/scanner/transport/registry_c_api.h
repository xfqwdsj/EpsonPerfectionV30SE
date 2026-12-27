#ifndef SCANNER_TRANSPORT_REGISTRY_C_API_H
#define SCANNER_TRANSPORT_REGISTRY_C_API_H

/*
 * Public C ABI header. C consumers require C23 or later; C++ consumers require C++23 or later.
 */

#ifdef __cplusplus
#include <cstdint>
#else
#include <stdint.h>
#endif

#include "scanner/scanner_c_api.h"

#ifdef __cplusplus
extern "C" {
// NOLINTBEGIN(modernize-use-trailing-return-type) -- exported C ABI declarations must stay valid C.
#endif

/**
 * @brief Compile-time and runtime availability of one scanner transport backend.
 * @details compiled reports whether the implementation or a registered factory is present in
 * this process; installed reports whether a factory is registered in scanner_core; available
 * reports whether a scanner handle can be created with this backend. A platform-supported
 * backend that is not included in this build reports compiled/installed/available as zero.
 */
typedef struct scanner_transport_backend_info {
  uint8_t compiled;
  uint8_t installed;
  uint8_t available;
  uint8_t reserved;
} scanner_transport_backend_info;

/**
 * @brief Attempts to install one platform-supported transport backend and returns its state.
 * @details `backend` must be one of the scanner_transport_backend values supported on the target
 * platform. The call is idempotent and thread-safe. A platform-supported backend not included
 * in this build returns SCANNER_STATUS_NOT_SUPPORTED with compiled/installed/available zero
 * unless an external factory has already been registered. An unsupported or unknown numeric
 * value returns SCANNER_STATUS_INVALID_ARGUMENT with SCANNER_DIAGNOSTIC_INVALID_BACKEND_KIND and
 * SCANNER_DIAGNOSTIC_PAYLOAD_ALLOWED_VALUES carrying the exact target-platform legal ID set.
 * `out_info` must not be NULL; a NULL output returns SCANNER_STATUS_INVALID_ARGUMENT with
 * SCANNER_DIAGNOSTIC_NULL_POINTER. On other failures, `*out_info` is zeroed or contains the
 * observed partial state. Allocation failures return SCANNER_STATUS_OUT_OF_MEMORY; other C++ exceptions
 * return SCANNER_STATUS_INTERNAL.
 * @param backend Backend ID to install.
 * @param out_info Required caller-owned output receiving the resulting backend state.
 * @return Value-returned result; release with scanner_result_free().
 */
scanner_result scanner_transport_backend_try_install(scanner_transport_backend backend,
                                                     scanner_transport_backend_info* out_info);

/**
 * @brief Queries one platform-supported transport backend without attempting installation.
 * @details Returns SCANNER_STATUS_OK for every backend supported on the target platform,
 * including backends not compiled into this registry. Unsupported or unknown numeric values
 * return SCANNER_STATUS_INVALID_ARGUMENT with SCANNER_DIAGNOSTIC_INVALID_BACKEND_KIND and an
 * allowed-values payload listing the exact target-platform legal ID set. `out_info` must not be
 * NULL; a NULL output returns SCANNER_STATUS_INVALID_ARGUMENT with
 * SCANNER_DIAGNOSTIC_NULL_POINTER. The call is thread-safe and zeroes `*out_info` before querying. Allocation
 * failures return SCANNER_STATUS_OUT_OF_MEMORY; other C++ exceptions return SCANNER_STATUS_INTERNAL.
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
