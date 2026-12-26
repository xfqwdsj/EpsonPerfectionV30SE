#include "scanner/core/backend_registry.hpp"
#include "scanner/core/transport.hpp"
#include "scanner/core/transport_backend_support.hpp"
#include "scanner/scanner_c_api.h"

#include <array>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

namespace scanner::core {
namespace {

using TransportFactory = std::function<std::shared_ptr<Transport>()>;

struct TransportRegistry {
  std::mutex mutex;
  std::array<TransportFactory, kSupportedTransportBackends.size()> factories;
};

[[nodiscard]] auto backend_index(const scanner_transport_backend backend) noexcept
  -> std::optional<std::size_t> {
  return supported_transport_backend_index(backend);
}

auto registry() noexcept -> TransportRegistry& {
  static TransportRegistry state;
  return state;
}

} // namespace

void register_transport_factory(const scanner_transport_backend backend, TransportFactory factory) {
  const auto index = backend_index(backend);
  if (!index) {
    return;
  }
  auto& [mutex, factories] = registry();
  std::scoped_lock const lock(mutex);
  factories.at(*index) = std::move(factory);
}

auto registered_transport_factory(const scanner_transport_backend backend) -> TransportFactory {
  const auto index = backend_index(backend);
  if (!index) {
    return {};
  }
  auto& [mutex, factories] = registry();
  std::scoped_lock const lock(mutex);
  return factories.at(*index);
}

} // namespace scanner::core