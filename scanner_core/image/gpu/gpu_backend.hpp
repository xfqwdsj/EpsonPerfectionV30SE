#ifndef SCANNER_SCANNER_CORE_IMAGE_GPU_GPU_BACKEND_HPP
#define SCANNER_SCANNER_CORE_IMAGE_GPU_GPU_BACKEND_HPP

#include "scanner/core/error.hpp"

#include <array>
#include <cstddef>
#include <memory>
#include <span>

namespace scanner::core::gpu {

inline constexpr std::uint32_t kDefaultThreadgroupSize = 64U;
inline constexpr std::size_t kMaxKernelBuffers = 5U;

enum class Kernel : std::uint8_t {
  lut8,
  lut16,
  shading8,
  shading16,
  crop8,
  crop16,
  resize8,
  resize16,
  color_matrix8,
  color_matrix16,
  color_adjustments8,
  color_adjustments16,
  background_tiles8,
  background_tiles16,
  background_reference,
  background_smooth,
  background_refine,
  background_seed8,
  background_seed16,
  background_apply8,
  background_apply16,
  sample8,
  sample16,
  descreen8,
  descreen16,
  grain8,
  grain16,
  dust8,
  dust16,
  unsharp_h8,
  unsharp_h16,
  unsharp_v8,
  unsharp_v16,
  unsharp_h_k7_8,
  unsharp_h_k7_16,
  unsharp_h_k9_8,
  unsharp_h_k9_16,
  unsharp_v_k7_8,
  unsharp_v_k7_16,
  unsharp_v_k9_8,
  unsharp_v_k9_16,
  grayscale8,
  grayscale16,
  binary8,
  binary16,
  count,
};

class Buffer {
public:
  Buffer() = default;
  virtual ~Buffer() = default;
  Buffer(const Buffer&) = delete;
  auto operator=(const Buffer&) -> Buffer& = delete;
  Buffer(Buffer&&) = delete;
  auto operator=(Buffer&&) -> Buffer& = delete;

  [[nodiscard]] virtual auto byte_size() const noexcept -> std::size_t = 0;
};

struct Dispatch {
  Kernel kernel{Kernel::count};
  std::uint32_t invocations{0};
  std::uint32_t threadgroup_size{kDefaultThreadgroupSize};
  std::array<Buffer*, kMaxKernelBuffers> buffers{};
  std::span<const std::byte> params;
};

class Backend {
public:
  Backend() = default;
  virtual ~Backend() = default;
  Backend(const Backend&) = delete;
  auto operator=(const Backend&) -> Backend& = delete;
  Backend(Backend&&) = delete;
  auto operator=(Backend&&) -> Backend& = delete;

  [[nodiscard]] virtual auto allocate(std::size_t byte_size) -> Result<std::unique_ptr<Buffer>> = 0;
  [[nodiscard]] virtual auto write(Buffer& buffer, std::span<const std::byte> bytes) -> Result<void> = 0;
  [[nodiscard]] virtual auto read(const Buffer& buffer, std::span<std::byte> bytes) -> Result<void> = 0;
  [[nodiscard]] virtual auto dispatch(const Dispatch& dispatch) -> Result<void> = 0;
  [[nodiscard]] virtual auto flush() -> Result<void> = 0;
};

[[nodiscard]] auto kernel_entry_name(Kernel kernel) noexcept -> const char*;

#ifdef SCANNER_GPU_METAL
[[nodiscard]] auto create_metal_backend() -> Result<std::unique_ptr<Backend>>;
[[nodiscard]] auto metal_backend_available() noexcept -> bool;
#endif

} // namespace scanner::core::gpu

#endif // SCANNER_SCANNER_CORE_IMAGE_GPU_GPU_BACKEND_HPP
