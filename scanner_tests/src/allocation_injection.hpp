#ifndef SCANNER_TESTS_SRC_ALLOCATION_INJECTION_HPP
#define SCANNER_TESTS_SRC_ALLOCATION_INJECTION_HPP

#include <cstddef>

namespace scanner_test {

void arm_allocation_failure(int successful_allocations_before_failure) noexcept;
void disarm_allocation_failure() noexcept;
[[nodiscard]] auto allocation_count() noexcept -> std::size_t;

class ScopedAllocationFailure {
public:
  explicit ScopedAllocationFailure(const int successful_allocations_before_failure) noexcept {
    arm_allocation_failure(successful_allocations_before_failure);
  }

  ScopedAllocationFailure(const ScopedAllocationFailure&) = delete;
  auto operator=(const ScopedAllocationFailure&) -> ScopedAllocationFailure& = delete;
  ScopedAllocationFailure(ScopedAllocationFailure&&) = delete;
  auto operator=(ScopedAllocationFailure&&) -> ScopedAllocationFailure& = delete;

  ~ScopedAllocationFailure() { disarm_allocation_failure(); }
};

} // namespace scanner_test

#endif
