#include "scanner/core/backend_registry.hpp"
#include "scanner/core/transport.hpp"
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

struct TransportRegistry {
  std::mutex mutex;
  std::array<std::function<std::shared_ptr<Transport>()>, 2U> factories;
};

[[nodiscard]] auto backend_index(const scanner_transport_backend backend) noexcept
  -> std::optional<std::size_t> {
  switch (backend) {
  case SCANNER_TRANSPORT_BACKEND_MOCK:
    return 0U;
  case SCANNER_TRANSPORT_BACKEND_LIBUSB:
    return 1U;
  }
  return std::nullopt;
}

auto registry() noexcept -> TransportRegistry& {
  static TransportRegistry state;
  return state;
}

} // namespace

void register_transport_factory(const scanner_transport_backend backend,
                                std::function<std::shared_ptr<Transport>()> factory) {
  const auto index = backend_index(backend);
  if (!index) {
    return;
  }
  auto& [mutex, factories] = registry();
  std::scoped_lock const lock(mutex);
  factories.at(*index) = std::move(factory);
}

auto registered_transport_factory(const scanner_transport_backend backend)
  -> std::function<std::shared_ptr<Transport>()> {
  const auto index = backend_index(backend);
  if (!index) {
    return {};
  }
  auto& [mutex, factories] = registry();
  std::scoped_lock const lock(mutex);
  return factories.at(*index);
}

} // namespace scanner::core
