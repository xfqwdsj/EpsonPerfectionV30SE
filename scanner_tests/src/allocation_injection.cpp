#include "allocation_injection.hpp"

#include <atomic>
#include <cstdlib>
#include <new>

namespace {

struct InjectionState {
  std::atomic<int> allocations_before_failure{-1};
  std::atomic<std::size_t> allocation_count{0};
};

auto injection_state() noexcept -> InjectionState& {
  static InjectionState value;
  return value;
}

} // namespace

namespace scanner_test {

void arm_allocation_failure(const int successful_allocations_before_failure) noexcept {
  injection_state().allocations_before_failure.store(successful_allocations_before_failure,
                                                     std::memory_order_relaxed);
}

void disarm_allocation_failure() noexcept {
  injection_state().allocations_before_failure.store(-1, std::memory_order_relaxed);
}

auto allocation_count() noexcept -> std::size_t {
  return injection_state().allocation_count.load(std::memory_order_relaxed);
}

} // namespace scanner_test

// Test-only global allocation injection for deterministic std::bad_alloc paths.
// NOLINTBEGIN(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory,readability-inconsistent-declaration-parameter-name)
auto operator new(const std::size_t size) -> void* {
  auto& [allocations_before_failure, allocation_count] = injection_state();
  int remaining = allocations_before_failure.load(std::memory_order_relaxed);
  while (remaining >= 0) {
    if (remaining == 0) {
      allocations_before_failure.store(-1, std::memory_order_relaxed);
      throw std::bad_alloc{};
    }
    if (allocations_before_failure.compare_exchange_weak(
          remaining, remaining - 1, std::memory_order_relaxed)) {
      break;
    }
  }
  void* const memory = std::malloc(size == 0 ? 1 : size);
  if (memory == nullptr) {
    throw std::bad_alloc{};
  }
  allocation_count.fetch_add(1, std::memory_order_relaxed);
  return memory;
}

auto operator new[](const std::size_t size) -> void* {
  return operator new(size);
}

auto operator new(const std::size_t size, [[maybe_unused]] const std::nothrow_t& nothrow) noexcept -> void* {
  try {
    return operator new(size);
  } catch (...) {
    return nullptr;
  }
}

auto operator new[](const std::size_t size, [[maybe_unused]] const std::nothrow_t& nothrow) noexcept
  -> void* {
  return operator new(size, std::nothrow);
}

void operator delete(void* const memory) noexcept {
  std::free(memory);
}

void operator delete[](void* const memory) noexcept {
  std::free(memory);
}

void operator delete(void* const memory, [[maybe_unused]] const std::size_t size) noexcept {
  std::free(memory);
}

void operator delete[](void* const memory, [[maybe_unused]] const std::size_t size) noexcept {
  std::free(memory);
}

void operator delete(void* const memory, [[maybe_unused]] const std::nothrow_t& nothrow) noexcept {
  std::free(memory);
}

void operator delete[](void* const memory, [[maybe_unused]] const std::nothrow_t& nothrow) noexcept {
  std::free(memory);
}

// NOLINTEND(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory,readability-inconsistent-declaration-parameter-name)
