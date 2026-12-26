#ifndef SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_BACKEND_REGISTRY_HPP
#define SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_BACKEND_REGISTRY_HPP

#include "scanner/core/transport.hpp"
#include "scanner/scanner_c_api.h"

#include <functional>
#include <memory>

namespace scanner::core {

/**
 * @brief Registers a transport factory for a known scanner transport backend ID.
 * @details Passing an empty factory clears the registration. Unsupported enum values are
 * ignored by this internal registry entry point; public C ABI callers validate the enum first.
 */
void register_transport_factory(scanner_transport_backend backend,
                                std::function<std::shared_ptr<Transport>()> factory);

/**
 * @brief Returns the factory registered for a known backend, or an empty function when none is
 * installed.
 */
[[nodiscard]] auto registered_transport_factory(scanner_transport_backend backend)
  -> std::function<std::shared_ptr<Transport>()>;

} // namespace scanner::core

#endif // SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_BACKEND_REGISTRY_HPP
