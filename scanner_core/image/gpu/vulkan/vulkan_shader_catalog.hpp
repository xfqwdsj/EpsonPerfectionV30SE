#ifndef SCANNER_SCANNER_CORE_IMAGE_GPU_VULKAN_SHADER_CATALOG_HPP
#define SCANNER_SCANNER_CORE_IMAGE_GPU_VULKAN_SHADER_CATALOG_HPP

#include "gpu_backend.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace scanner::core::gpu::vulkan_library {

inline constexpr std::size_t kKernelShaderCount = std::to_underlying(Kernel::count);

struct KernelShader {
  const std::uint32_t* spirv_data;
  std::size_t spirv_size;
  std::uint32_t uniform_buffer_size;
  std::uint32_t storage_buffer_count;
  const char* entry_name;
  std::uint32_t threads_x;
  std::uint32_t threads_y;
  std::uint32_t threads_z;
};

extern const std::array<KernelShader, kKernelShaderCount> kKernelShaders;

} // namespace scanner::core::gpu::vulkan_library

#endif // SCANNER_SCANNER_CORE_IMAGE_GPU_VULKAN_SHADER_CATALOG_HPP
