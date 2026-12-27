#ifndef SCANNER_SCANNER_CORE_IMAGE_GPU_GPU_BACKEND_HPP
#define SCANNER_SCANNER_CORE_IMAGE_GPU_GPU_BACKEND_HPP

#include "scanner/core/error.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace scanner::core::gpu {

inline constexpr std::uint32_t kDefaultThreadgroupSize = 64U;
inline constexpr std::size_t kMaxKernelBuffers = 5U;

enum class Kernel : std::uint8_t {
// NOLINTNEXTLINE(cppcoreguidelines-macro-usage) -- Generates enumerators from the shared kernel manifest.
#define SCANNER_GPU_KERNEL(name, entry) name,
#include "kernel_manifest.def"

#undef SCANNER_GPU_KERNEL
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

#if SCANNER_HAVE_METAL
[[nodiscard]] auto create_metal_backend() -> Result<std::unique_ptr<Backend>>;
[[nodiscard]] auto metal_backend_available() noexcept -> bool;
#endif

#if SCANNER_HAVE_VULKAN
[[nodiscard]] auto create_vulkan_backend() -> Result<std::unique_ptr<Backend>>;
[[nodiscard]] auto vulkan_backend_available() noexcept -> bool;
#endif

} // namespace scanner::core::gpu

#endif // SCANNER_SCANNER_CORE_IMAGE_GPU_GPU_BACKEND_HPP
