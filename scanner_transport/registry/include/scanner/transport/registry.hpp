#ifndef SCANNER_TRANSPORT_REGISTRY_HPP
#define SCANNER_TRANSPORT_REGISTRY_HPP

#include "scanner/core/transport.hpp"
#include "scanner/scanner_c_api.h"

#include <memory>

namespace scanner::transport {

/**
 * @brief Creates a transport from a backend factory registered in scanner_core.
 * @details The caller must first install the backend through the C ABI registry contract. The
 * returned transport is owned by the caller and must not be shared concurrently while its
 * methods run, following scanner::core::Transport's single-threaded contract.
 * @param backend Stable transport backend ID.
 * @return New transport instance, or nullptr when the backend is unknown or not installed.
 */
[[nodiscard]] auto create_transport(scanner_transport_backend backend) -> std::shared_ptr<core::Transport>;

} // namespace scanner::transport

#endif
