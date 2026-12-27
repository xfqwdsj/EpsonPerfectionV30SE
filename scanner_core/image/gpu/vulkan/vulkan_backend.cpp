#include "gpu_backend.hpp"
#include "scanner/core/error.hpp"
#include "scanner/scanner_diagnostics.h"
#include "vulkan_shader_catalog.hpp"

#include <vulkan/vk_platform.h>
#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace scanner::core::gpu {

namespace {

constexpr std::uint32_t kDispatchWorkgroupsX = 256U;
constexpr std::uint32_t kDispatchWorkgroupsY = 256U;
constexpr std::uint32_t kDispatchThreadsX = kDispatchWorkgroupsX * kDefaultThreadgroupSize;
constexpr std::uint32_t kDispatchThreadsPerLayer = kDispatchThreadsX * kDispatchWorkgroupsY;
constexpr VkDeviceSize kParameterArenaBytes = static_cast<VkDeviceSize>(1024U * 1024U);
constexpr std::uint64_t kDecimalBase = 10U;
constexpr std::uint32_t kDescriptorPoolMaxSets = 256U;
constexpr std::uint32_t kMaxStorageBindings = 4U;

constexpr VkAccessFlags kShaderReadWriteAccess = static_cast<VkAccessFlags>(VK_ACCESS_SHADER_READ_BIT) |
                                                 static_cast<VkAccessFlags>(VK_ACCESS_SHADER_WRITE_BIT);
constexpr VkDebugUtilsMessageSeverityFlagsEXT kValidationSeverity =
  static_cast<VkDebugUtilsMessageSeverityFlagsEXT>(VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) |
  static_cast<VkDebugUtilsMessageSeverityFlagsEXT>(VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT);
constexpr VkDebugUtilsMessageTypeFlagsEXT kValidationMessageType =
  static_cast<VkDebugUtilsMessageTypeFlagsEXT>(VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT) |
  static_cast<VkDebugUtilsMessageTypeFlagsEXT>(VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT) |
  static_cast<VkDebugUtilsMessageTypeFlagsEXT>(VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT);
constexpr VkBufferUsageFlags kStorageBufferUsage =
  static_cast<VkBufferUsageFlags>(VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) |
  static_cast<VkBufferUsageFlags>(VK_BUFFER_USAGE_TRANSFER_SRC_BIT) |
  static_cast<VkBufferUsageFlags>(VK_BUFFER_USAGE_TRANSFER_DST_BIT);

[[nodiscard]] auto vulkan_succeeded(const VkResult result) noexcept -> bool {
  return result == VK_SUCCESS;
}

// Resource, command, and execution failures are IMAGE except for explicit Vulkan OOM results.
[[nodiscard]] auto map_operation_status(const VkResult result) noexcept -> scanner_status {
  if (result == VK_ERROR_OUT_OF_HOST_MEMORY || result == VK_ERROR_OUT_OF_DEVICE_MEMORY) {
    return SCANNER_STATUS_OUT_OF_MEMORY;
  }
  return SCANNER_STATUS_IMAGE;
}

// Unavailable drivers, layers, extensions, and required features are NOT_SUPPORTED during init.
[[nodiscard]] auto map_initialization_status(const VkResult result) noexcept -> scanner_status {
  switch (result) {
  case VK_ERROR_INCOMPATIBLE_DRIVER:
  case VK_ERROR_LAYER_NOT_PRESENT:
  case VK_ERROR_EXTENSION_NOT_PRESENT:
  case VK_ERROR_FEATURE_NOT_PRESENT:
    return SCANNER_STATUS_NOT_SUPPORTED;
  default:
    return map_operation_status(result);
  }
}

[[nodiscard]] auto make_vulkan_error(const scanner_status status,
                                     const scanner_diagnostic_id id,
                                     const VkResult result) noexcept -> Error {
  return make_platform_error(status, id, static_cast<std::int64_t>(result));
}

template <typename Text>
  requires std::is_array_v<Text>
auto bounded_vk_string(Text& text) noexcept -> std::string_view {
  const auto view = std::span{text};
  return std::string_view{view.begin(), std::ranges::find(view, '\0')};
}

[[nodiscard]] auto environment_variable(const char* const name) -> std::optional<std::string> {
#ifdef _MSC_VER
  char* raw_value = nullptr;
  std::size_t length = 0;
  // NOLINTNEXTLINE(misc-include-cleaner) -- _dupenv_s is a non-standard MSVC CRT function from <cstdlib>.
  if (_dupenv_s(&raw_value, &length, name) != 0 || raw_value == nullptr) {
    return std::nullopt;
  }
  const std::unique_ptr<char, decltype(&std::free)> owned(raw_value, &std::free);
  return std::string(owned.get());
#else
  const char* const raw_value = std::getenv(name);
  if (raw_value == nullptr) {
    return std::nullopt;
  }
  return std::string(raw_value);
#endif
}

[[nodiscard]] auto env_enabled(const char* const name) -> bool {
  const auto value = environment_variable(name);
  if (!value.has_value()) {
    return false;
  }
  return *value == "1" || *value == "true" || *value == "TRUE" || *value == "on" || *value == "ON";
}

[[nodiscard]] auto env_string(const char* const name) -> std::optional<std::string> {
  return environment_variable(name);
}

[[nodiscard]] auto ascii_lower(const std::string_view value) -> std::string {
  std::string lowered;
  lowered.reserve(value.size());
  for (const char character : value) {
    lowered.push_back(character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a')
                                                           : character);
  }
  return lowered;
}

[[nodiscard]] auto parse_unsigned_index(const std::string_view text, std::uint32_t& output) noexcept -> bool {
  if (text.empty()) {
    return false;
  }
  std::uint64_t value = 0;
  for (const char character : text) {
    if (character < '0' || character > '9') {
      return false;
    }
    value = (value * kDecimalBase) + static_cast<unsigned>(character - '0');
    if (value > std::numeric_limits<std::uint32_t>::max()) {
      return false;
    }
  }
  output = static_cast<std::uint32_t>(value);
  return true;
}

VKAPI_ATTR VkBool32 VKAPI_CALL
// NOLINTNEXTLINE(modernize-use-trailing-return-type) -- Vulkan requires the VKAPI_ATTR/VKAPI_CALL ordering.
validation_callback(const VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                    const VkDebugUtilsMessageTypeFlagsEXT /*types*/,
                    const VkDebugUtilsMessengerCallbackDataEXT* const callback_data,
                    void* const /*user_data*/) noexcept {
  if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT && callback_data != nullptr &&
      callback_data->pMessage != nullptr) {
    try {
      std::println(std::cerr, "Vulkan validation: {}", callback_data->pMessage);
    } catch (...) {
      return VK_FALSE;
    }
  }
  return VK_FALSE;
}

[[nodiscard]] auto required_features_supported(std::add_const_t<VkPhysicalDevice> physical_device,
                                               VkPhysicalDeviceFeatures2& features,
                                               VkPhysicalDevice8BitStorageFeatures& features8,
                                               VkPhysicalDevice16BitStorageFeatures& features16) noexcept
  -> bool {
  features = VkPhysicalDeviceFeatures2{};
  features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  VkPhysicalDeviceShaderFloat16Int8Features int_features{};
  int_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES;
  features8 = VkPhysicalDevice8BitStorageFeatures{};
  features8.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES;
  features16 = VkPhysicalDevice16BitStorageFeatures{};
  features16.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES;
  features.pNext = &int_features;
  int_features.pNext = &features8;
  features8.pNext = &features16;
  vkGetPhysicalDeviceFeatures2(physical_device, &features);
  return int_features.shaderInt8 == VK_TRUE && features.features.shaderInt16 == VK_TRUE &&
         features8.storageBuffer8BitAccess == VK_TRUE &&
         features8.uniformAndStorageBuffer8BitAccess == VK_TRUE &&
         features16.storageBuffer16BitAccess == VK_TRUE &&
         features16.uniformAndStorageBuffer16BitAccess == VK_TRUE;
}

[[nodiscard]] auto find_compute_queue_family(std::add_const_t<VkPhysicalDevice> physical_device)
  -> std::optional<std::uint32_t> {
  std::uint32_t count = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(physical_device, &count, nullptr);
  if (count == 0) {
    return std::nullopt;
  }
  std::vector<VkQueueFamilyProperties> families(count);
  vkGetPhysicalDeviceQueueFamilyProperties(physical_device, &count, families.data());
  for (std::uint32_t index = 0; index < count; ++index) {
    if ((static_cast<std::uint32_t>(families.at(index).queueFlags) &
         static_cast<std::uint32_t>(VK_QUEUE_COMPUTE_BIT)) != 0U) {
      return index;
    }
  }
  return std::nullopt;
}

struct VulkanContext;

struct BufferAllocation {
  std::shared_ptr<VulkanContext> context;
  VkBuffer buffer{VK_NULL_HANDLE};
  VkDeviceMemory memory{VK_NULL_HANDLE};
  void* mapped{nullptr};
  std::size_t logical_size{0};
  VkDeviceSize allocation_size{0};
  bool coherent{false};

  explicit BufferAllocation(std::shared_ptr<VulkanContext> owner) : context(std::move(owner)) {}

  BufferAllocation(const BufferAllocation&) = delete;
  auto operator=(const BufferAllocation&) -> BufferAllocation& = delete;
  BufferAllocation(BufferAllocation&&) = delete;
  auto operator=(BufferAllocation&&) -> BufferAllocation& = delete;

  ~BufferAllocation() noexcept;
};

struct VulkanContext {
  VkInstance instance{VK_NULL_HANDLE};
  VkDebugUtilsMessengerEXT debug_messenger{VK_NULL_HANDLE};
  PFN_vkDestroyDebugUtilsMessengerEXT destroy_debug_messenger{nullptr};
  VkPhysicalDevice physical_device{VK_NULL_HANDLE};
  VkDevice device{VK_NULL_HANDLE};
  VkQueue queue{VK_NULL_HANDLE};
  std::uint32_t queue_family_index{0};
  VkPhysicalDeviceProperties properties{};
  VkPhysicalDeviceMemoryProperties memory_properties{};
  VkDeviceSize max_memory_allocation_size{0};
  std::array<VkDescriptorSetLayout, kMaxKernelBuffers> descriptor_set_layouts{};
  std::array<VkPipelineLayout, kMaxKernelBuffers> pipeline_layouts{};
  std::array<VkPipeline, vulkan_library::kKernelShaderCount> pipelines{};
  std::mutex queue_mutex;
  scanner_diagnostic_id failure_id{SCANNER_DIAGNOSTIC_GPU_VULKAN_UNAVAILABLE};
  scanner_status failure_status{SCANNER_STATUS_NOT_SUPPORTED};
  std::int64_t failure_code{0};
  bool valid{false};
  bool destroyed{false};

  VulkanContext() {
    try {
      valid = initialize();
      if (!valid) {
        destroy();
      }
    } catch (const std::bad_alloc&) {
      failure_id = SCANNER_DIAGNOSTIC_GPU_VULKAN_MEMORY_FAILED;
      failure_status = SCANNER_STATUS_OUT_OF_MEMORY;
      failure_code = static_cast<std::int64_t>(VK_ERROR_OUT_OF_HOST_MEMORY);
      destroy();
    } catch (...) {
      failure_id = SCANNER_DIAGNOSTIC_GPU_VULKAN_UNAVAILABLE;
      failure_status = SCANNER_STATUS_INTERNAL;
      destroy();
    }
  }

  VulkanContext(const VulkanContext&) = delete;
  auto operator=(const VulkanContext&) -> VulkanContext& = delete;
  VulkanContext(VulkanContext&&) = delete;
  auto operator=(VulkanContext&&) -> VulkanContext& = delete;

  ~VulkanContext() { destroy(); }

  void fail(const scanner_status status, const scanner_diagnostic_id id, const VkResult result) noexcept {
    failure_status = status;
    failure_id = id;
    failure_code = static_cast<std::int64_t>(result);
  }

  [[nodiscard]] auto initialize() -> bool;
  void destroy() noexcept;
};

BufferAllocation::~BufferAllocation() noexcept {
  if (context == nullptr || context->device == VK_NULL_HANDLE) {
    return;
  }
  if (mapped != nullptr) {
    vkUnmapMemory(context->device, memory);
  }
  if (buffer != VK_NULL_HANDLE) {
    vkDestroyBuffer(context->device, buffer, nullptr);
  }
  if (memory != VK_NULL_HANDLE) {
    vkFreeMemory(context->device, memory, nullptr);
  }
}

[[nodiscard]] auto memory_type_property_flags(const VulkanContext& context,
                                              const std::uint32_t index) noexcept -> VkMemoryPropertyFlags {
  const auto memory_types =
    std::span(context.memory_properties.memoryTypes).first(context.memory_properties.memoryTypeCount);
  return memory_types.subspan(static_cast<std::size_t>(index), 1U).front().propertyFlags;
}

[[nodiscard]] auto find_host_visible_memory_type(const std::uint32_t type_bits,
                                                 const VulkanContext& context) noexcept
  -> std::optional<std::uint32_t> {
  std::optional<std::uint32_t> fallback;
  for (std::uint32_t index = 0; index < context.memory_properties.memoryTypeCount; ++index) {
    if ((type_bits & (1U << index)) == 0U) {
      continue;
    }
    const auto flags = memory_type_property_flags(context, index);
    if ((static_cast<std::uint32_t>(flags) &
         static_cast<std::uint32_t>(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) == 0U) {
      continue;
    }
    if ((static_cast<std::uint32_t>(flags) &
         static_cast<std::uint32_t>(VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) != 0U) {
      return index;
    }
    if (!fallback.has_value()) {
      fallback = index;
    }
  }
  return fallback;
}

// Device initialization follows one ordered discovery sequence with staged failure cleanup.
// Ordered loader, instance, physical-device, and pipeline construction shares one cleanup path.
// NOLINTNEXTLINE(readability-function-cognitive-complexity) -- Vulkan object graph construction.
[[nodiscard]] auto VulkanContext::initialize() -> bool {
  std::uint32_t loader_version = VK_API_VERSION_1_0;
  if (const VkResult version_result = vkEnumerateInstanceVersion(&loader_version);
      !vulkan_succeeded(version_result)) {
    fail(map_initialization_status(version_result),
         SCANNER_DIAGNOSTIC_GPU_VULKAN_INSTANCE_FAILED,
         version_result);
    return false;
  }
  if (loader_version < VK_API_VERSION_1_2) {
    fail(SCANNER_STATUS_NOT_SUPPORTED,
         SCANNER_DIAGNOSTIC_GPU_VULKAN_DEVICE_UNSUPPORTED,
         VK_ERROR_INCOMPATIBLE_DRIVER);
    return false;
  }

  const bool validation_requested = env_enabled("SCANNER_VULKAN_VALIDATION");
  bool validation_available = false;
  bool debug_utils_available = false;
  if (validation_requested) {
    std::uint32_t layer_count = 0;
    if (vkEnumerateInstanceLayerProperties(&layer_count, nullptr) == VK_SUCCESS && layer_count > 0) {
      std::vector<VkLayerProperties> layers(layer_count);
      if (vkEnumerateInstanceLayerProperties(&layer_count, layers.data()) == VK_SUCCESS) {
        validation_available = std::ranges::any_of(layers, [](const VkLayerProperties& layer) -> bool {
          return bounded_vk_string(layer.layerName) == "VK_LAYER_KHRONOS_validation";
        });
      }
    }
    std::uint32_t extension_count = 0;
    if (vkEnumerateInstanceExtensionProperties(nullptr, &extension_count, nullptr) == VK_SUCCESS &&
        extension_count > 0) {
      std::vector<VkExtensionProperties> extensions(extension_count);
      if (vkEnumerateInstanceExtensionProperties(nullptr, &extension_count, extensions.data()) ==
          VK_SUCCESS) {
        debug_utils_available =
          std::ranges::any_of(extensions, [](const VkExtensionProperties& extension) -> bool {
            return bounded_vk_string(extension.extensionName) == VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
          });
      }
    }
    if (!validation_available || !debug_utils_available) {
      std::println(std::cerr,
                   "Vulkan validation requested but layer or debug-utils extension is unavailable");
      validation_available = false;
    }
  }
  const bool enable_validation = validation_requested && validation_available && debug_utils_available;

  constexpr auto kValidationLayer = "VK_LAYER_KHRONOS_validation";
  VkApplicationInfo application{};
  application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  application.pApplicationName = "EpsonPerfectionV30SE";
  application.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
  application.pEngineName = "scanner_core";
  application.engineVersion = VK_MAKE_VERSION(0, 1, 0);
  application.apiVersion = VK_API_VERSION_1_2;

  VkInstanceCreateInfo instance_info{};
  instance_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  instance_info.pApplicationInfo = &application;
  constexpr std::array layers{kValidationLayer};
  constexpr std::array<const char*, 1> extensions{VK_EXT_DEBUG_UTILS_EXTENSION_NAME};
  if (enable_validation) {
    instance_info.enabledLayerCount = static_cast<std::uint32_t>(layers.size());
    instance_info.ppEnabledLayerNames = layers.data();
    instance_info.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
    instance_info.ppEnabledExtensionNames = extensions.data();
  }

  if (const VkResult instance_result = vkCreateInstance(&instance_info, nullptr, &instance);
      !vulkan_succeeded(instance_result)) {
    fail(map_initialization_status(instance_result),
         SCANNER_DIAGNOSTIC_GPU_VULKAN_INSTANCE_FAILED,
         instance_result);
    return false;
  }

  if (enable_validation) {
    // Vulkan returns extension entry points as generic PFN_vkVoidFunction values.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast) -- Vulkan proc-address boundary.
    const auto create_messenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
      vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast) -- Vulkan proc-address boundary.
    destroy_debug_messenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
      vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
    if (create_messenger == nullptr || destroy_debug_messenger == nullptr) {
      fail(SCANNER_STATUS_NOT_SUPPORTED,
           SCANNER_DIAGNOSTIC_GPU_VULKAN_INSTANCE_FAILED,
           VK_ERROR_EXTENSION_NOT_PRESENT);
      return false;
    }
    VkDebugUtilsMessengerCreateInfoEXT messenger_info{};
    messenger_info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
    messenger_info.messageSeverity = kValidationSeverity;
    messenger_info.messageType = kValidationMessageType;
    messenger_info.pfnUserCallback = &validation_callback;
    if (const VkResult messenger_result =
          create_messenger(instance, &messenger_info, nullptr, &debug_messenger);
        !vulkan_succeeded(messenger_result)) {
      fail(map_initialization_status(messenger_result),
           SCANNER_DIAGNOSTIC_GPU_VULKAN_INSTANCE_FAILED,
           messenger_result);
      return false;
    }
  }

  std::uint32_t physical_count = 0;
  VkResult enumerate_result = vkEnumeratePhysicalDevices(instance, &physical_count, nullptr);
  if (!vulkan_succeeded(enumerate_result)) {
    fail(map_initialization_status(enumerate_result),
         SCANNER_DIAGNOSTIC_GPU_VULKAN_DEVICE_UNAVAILABLE,
         enumerate_result);
    return false;
  }
  if (physical_count == 0) {
    fail(SCANNER_STATUS_NOT_SUPPORTED,
         SCANNER_DIAGNOSTIC_GPU_VULKAN_DEVICE_UNAVAILABLE,
         VK_ERROR_INITIALIZATION_FAILED);
    return false;
  }
  std::vector<VkPhysicalDevice> physical_devices(physical_count);
  enumerate_result = vkEnumeratePhysicalDevices(instance, &physical_count, physical_devices.data());
  if (!vulkan_succeeded(enumerate_result) && enumerate_result != VK_INCOMPLETE) {
    fail(map_initialization_status(enumerate_result),
         SCANNER_DIAGNOSTIC_GPU_VULKAN_DEVICE_UNAVAILABLE,
         enumerate_result);
    return false;
  }
  physical_devices.resize(physical_count);

  struct Candidate {
    VkPhysicalDevice device{VK_NULL_HANDLE};
    VkPhysicalDeviceProperties properties{};
    std::uint32_t queue_family{0};
    VkPhysicalDeviceFeatures2 features{};
    VkPhysicalDevice8BitStorageFeatures features8{};
    VkPhysicalDevice16BitStorageFeatures features16{};
    bool supported{false};
  };

  std::vector<Candidate> candidates;
  candidates.reserve(physical_devices.size());
  for (VkPhysicalDevice physical : physical_devices) {
    Candidate candidate{};
    candidate.device = physical;
    vkGetPhysicalDeviceProperties(physical, &candidate.properties);
    const auto queue_family = find_compute_queue_family(physical);
    if (queue_family.has_value()) {
      candidate.queue_family = *queue_family;
    }
    candidate.supported =
      candidate.properties.apiVersion >= VK_API_VERSION_1_2 && queue_family.has_value() &&
      candidate.properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU &&
      required_features_supported(physical, candidate.features, candidate.features8, candidate.features16);
    candidates.push_back(candidate);
  }

  std::optional<std::size_t> selected;
  const std::optional<std::string> selector = env_string("SCANNER_VULKAN_DEVICE");
  if (selector.has_value() && !selector->empty()) {
    if (std::uint32_t requested_index = 0;
        parse_unsigned_index(*selector, requested_index) && requested_index < candidates.size()) {
      selected = requested_index;
    } else {
      const std::string lowered_selector = ascii_lower(*selector);
      for (std::size_t index = 0; index < candidates.size(); ++index) {
        if (const std::string lowered_name =
              ascii_lower(bounded_vk_string(candidates.at(index).properties.deviceName));
            lowered_name.contains(lowered_selector)) {
          selected = index;
          break;
        }
      }
    }
    if (!selected.has_value()) {
      fail(SCANNER_STATUS_NOT_SUPPORTED,
           SCANNER_DIAGNOSTIC_GPU_VULKAN_DEVICE_UNAVAILABLE,
           VK_ERROR_INITIALIZATION_FAILED);
      return false;
    }
    if (!candidates.at(*selected).supported) {
      fail(SCANNER_STATUS_NOT_SUPPORTED,
           SCANNER_DIAGNOSTIC_GPU_VULKAN_DEVICE_UNSUPPORTED,
           VK_ERROR_FEATURE_NOT_PRESENT);
      return false;
    }
  } else {
    int best_score = -1;
    bool had_non_cpu_device = false;
    for (std::size_t index = 0; index < candidates.size(); ++index) {
      const Candidate& candidate = candidates.at(index);
      if (candidate.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) {
        continue;
      }
      had_non_cpu_device = true;
      if (!candidate.supported) {
        continue;
      }
      int score = 1;
      if (candidate.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
        score = 4;
      } else if (candidate.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
        score = 3;
      } else if (candidate.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU) {
        score = 2;
      }
      if (score > best_score) {
        best_score = score;
        selected = index;
      }
    }
    if (!selected.has_value()) {
      fail(SCANNER_STATUS_NOT_SUPPORTED,
           had_non_cpu_device ? SCANNER_DIAGNOSTIC_GPU_VULKAN_DEVICE_UNSUPPORTED
                              : SCANNER_DIAGNOSTIC_GPU_VULKAN_DEVICE_UNAVAILABLE,
           had_non_cpu_device ? VK_ERROR_FEATURE_NOT_PRESENT : VK_ERROR_INITIALIZATION_FAILED);
      return false;
    }
  }

  const Candidate& chosen = candidates.at(*selected);
  physical_device = chosen.device;
  queue_family_index = chosen.queue_family;
  properties = chosen.properties;

  VkPhysicalDeviceShaderFloat16Int8Features enabled_int{};
  enabled_int.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES;
  enabled_int.shaderInt8 = VK_TRUE;
  VkPhysicalDevice8BitStorageFeatures enabled8{};
  enabled8.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES;
  enabled8.storageBuffer8BitAccess = VK_TRUE;
  enabled8.uniformAndStorageBuffer8BitAccess = VK_TRUE;
  VkPhysicalDevice16BitStorageFeatures enabled16{};
  enabled16.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES;
  enabled16.storageBuffer16BitAccess = VK_TRUE;
  enabled16.uniformAndStorageBuffer16BitAccess = VK_TRUE;
  enabled_int.pNext = &enabled8;
  enabled8.pNext = &enabled16;
  VkPhysicalDeviceFeatures2 enabled_features{};
  enabled_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  enabled_features.pNext = &enabled_int;
  enabled_features.features.shaderInt16 = VK_TRUE;

  constexpr float queue_priority = 1.0F;
  VkDeviceQueueCreateInfo queue_info{};
  queue_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  queue_info.queueFamilyIndex = queue_family_index;
  queue_info.queueCount = 1;
  queue_info.pQueuePriorities = &queue_priority;
  VkDeviceCreateInfo device_info{};
  device_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  device_info.pNext = &enabled_features;
  device_info.queueCreateInfoCount = 1;
  device_info.pQueueCreateInfos = &queue_info;
  if (const VkResult device_result = vkCreateDevice(physical_device, &device_info, nullptr, &device);
      !vulkan_succeeded(device_result)) {
    fail(map_initialization_status(device_result),
         SCANNER_DIAGNOSTIC_GPU_VULKAN_DEVICE_UNAVAILABLE,
         device_result);
    return false;
  }
  vkGetDeviceQueue(device, queue_family_index, 0, &queue);

  vkGetPhysicalDeviceProperties(physical_device, &properties);
  vkGetPhysicalDeviceMemoryProperties(physical_device, &memory_properties);
  VkPhysicalDeviceMaintenance3Properties maintenance{};
  maintenance.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES;
  VkPhysicalDeviceProperties2 properties2{};
  properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
  properties2.pNext = &maintenance;
  vkGetPhysicalDeviceProperties2(physical_device, &properties2);
  max_memory_allocation_size = maintenance.maxMemoryAllocationSize != 0
                                 ? maintenance.maxMemoryAllocationSize
                                 : std::numeric_limits<VkDeviceSize>::max();

  const VkPhysicalDeviceLimits& limits = properties.limits;
  if (limits.maxComputeWorkGroupSize[0] < kDefaultThreadgroupSize ||
      limits.maxComputeWorkGroupInvocations < kDefaultThreadgroupSize || limits.maxBoundDescriptorSets < 1U ||
      limits.maxPerStageDescriptorUniformBuffers < 1U ||
      limits.maxPerStageDescriptorStorageBuffers < kMaxStorageBindings ||
      limits.maxDescriptorSetUniformBuffers < 1U ||
      limits.maxDescriptorSetStorageBuffers < kMaxStorageBindings || limits.maxUniformBufferRange == 0U ||
      limits.maxStorageBufferRange == 0U) {
    fail(SCANNER_STATUS_NOT_SUPPORTED,
         SCANNER_DIAGNOSTIC_GPU_VULKAN_DEVICE_UNSUPPORTED,
         VK_ERROR_FEATURE_NOT_PRESENT);
    return false;
  }
  for (const auto& shader : vulkan_library::kKernelShaders) {
    if (shader.uniform_buffer_size > limits.maxUniformBufferRange) {
      fail(SCANNER_STATUS_NOT_SUPPORTED,
           SCANNER_DIAGNOSTIC_GPU_VULKAN_DEVICE_UNSUPPORTED,
           VK_ERROR_FEATURE_NOT_PRESENT);
      return false;
    }
  }

  for (std::uint32_t storage_count = 1; storage_count <= kMaxStorageBindings; ++storage_count) {
    std::array<VkDescriptorSetLayoutBinding, kMaxKernelBuffers> bindings{};
    bindings.at(0).binding = 0;
    bindings.at(0).descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    bindings.at(0).descriptorCount = 1;
    bindings.at(0).stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    for (std::uint32_t index = 0; index < storage_count; ++index) {
      auto& binding = bindings.at(index + 1U);
      binding.binding = index + 1U;
      binding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
      binding.descriptorCount = 1;
      binding.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo layout_info{};
    layout_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layout_info.bindingCount = storage_count + 1U;
    layout_info.pBindings = bindings.data();
    const VkResult layout_result =
      vkCreateDescriptorSetLayout(device, &layout_info, nullptr, &descriptor_set_layouts.at(storage_count));
    if (!vulkan_succeeded(layout_result)) {
      fail(map_operation_status(layout_result), SCANNER_DIAGNOSTIC_GPU_VULKAN_PIPELINE_FAILED, layout_result);
      return false;
    }
    VkPipelineLayoutCreateInfo pipeline_layout_info{};
    pipeline_layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipeline_layout_info.setLayoutCount = 1;
    pipeline_layout_info.pSetLayouts = &descriptor_set_layouts.at(storage_count);
    const VkResult pipeline_layout_result =
      vkCreatePipelineLayout(device, &pipeline_layout_info, nullptr, &pipeline_layouts.at(storage_count));
    if (!vulkan_succeeded(pipeline_layout_result)) {
      fail(map_operation_status(pipeline_layout_result),
           SCANNER_DIAGNOSTIC_GPU_VULKAN_PIPELINE_FAILED,
           pipeline_layout_result);
      return false;
    }
  }

  for (std::size_t index = 0; index < vulkan_library::kKernelShaders.size(); ++index) {
    const auto& [spirv_data,
                 spirv_size,
                 uniform_buffer_size,
                 storage_buffer_count,
                 entry_name,
                 threads_x,
                 threads_y,
                 threads_z] = vulkan_library::kKernelShaders.at(index);
    if (spirv_data == nullptr || spirv_size == 0 || spirv_size % sizeof(std::uint32_t) != 0 ||
        uniform_buffer_size == 0 || storage_buffer_count == 0 || storage_buffer_count > kMaxStorageBindings ||
        entry_name == nullptr || threads_x != kDefaultThreadgroupSize || threads_y != 1U || threads_z != 1U) {
      fail(SCANNER_STATUS_INTERNAL,
           SCANNER_DIAGNOSTIC_GPU_VULKAN_PIPELINE_FAILED,
           VK_ERROR_INITIALIZATION_FAILED);
      return false;
    }
    VkShaderModuleCreateInfo module_info{};
    module_info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    module_info.codeSize = spirv_size;
    module_info.pCode = spirv_data;
    VkShaderModule module = VK_NULL_HANDLE;
    if (const VkResult module_result = vkCreateShaderModule(device, &module_info, nullptr, &module);
        !vulkan_succeeded(module_result)) {
      fail(map_operation_status(module_result), SCANNER_DIAGNOSTIC_GPU_VULKAN_PIPELINE_FAILED, module_result);
      return false;
    }
    const VkComputePipelineCreateInfo pipeline_info{
      .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0U,
      .stage =
        {
          .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .pNext = nullptr,
          .flags = 0U,
          .stage = VK_SHADER_STAGE_COMPUTE_BIT,
          .module = module,
          .pName = entry_name,
          .pSpecializationInfo = nullptr,
        },
      .layout = pipeline_layouts.at(storage_buffer_count),
      .basePipelineHandle = VK_NULL_HANDLE,
      .basePipelineIndex = 0,
    };
    const VkResult pipeline_result =
      vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipelines.at(index));
    vkDestroyShaderModule(device, module, nullptr);
    if (!vulkan_succeeded(pipeline_result)) {
      fail(map_operation_status(pipeline_result),
           SCANNER_DIAGNOSTIC_GPU_VULKAN_PIPELINE_FAILED,
           pipeline_result);
      return false;
    }
  }

  return true;
}

void VulkanContext::destroy() noexcept {
  if (destroyed) {
    return;
  }
  destroyed = true;
  if (device != VK_NULL_HANDLE) {
    for (VkPipeline& pipeline : pipelines) {
      if (pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, pipeline, nullptr);
        pipeline = VK_NULL_HANDLE;
      }
    }
    for (VkPipelineLayout& layout : pipeline_layouts) {
      if (layout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device, layout, nullptr);
        layout = VK_NULL_HANDLE;
      }
    }
    for (VkDescriptorSetLayout& layout : descriptor_set_layouts) {
      if (layout != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device, layout, nullptr);
        layout = VK_NULL_HANDLE;
      }
    }
  }
  if (debug_messenger != VK_NULL_HANDLE && destroy_debug_messenger != nullptr && instance != VK_NULL_HANDLE) {
    destroy_debug_messenger(instance, debug_messenger, nullptr);
    debug_messenger = VK_NULL_HANDLE;
  }
  if (device != VK_NULL_HANDLE) {
    vkDestroyDevice(device, nullptr);
    device = VK_NULL_HANDLE;
  }
  if (instance != VK_NULL_HANDLE) {
    vkDestroyInstance(instance, nullptr);
    instance = VK_NULL_HANDLE;
  }
}

auto vulkan_context() -> std::shared_ptr<VulkanContext> {
  static const auto context = std::make_shared<VulkanContext>();
  return context;
}

struct BufferAllocationRequest {
  std::size_t size;
  VkBufferUsageFlags usage;
};

[[nodiscard]] auto create_buffer_allocation(const std::shared_ptr<VulkanContext>& context,
                                            const BufferAllocationRequest& request)
  -> Result<std::shared_ptr<BufferAllocation>> {
  const std::size_t logical_size = std::max<std::size_t>(request.size, 1U);
  const std::uint64_t maximum_allocation =
    std::min<std::uint64_t>(static_cast<std::uint64_t>(context->max_memory_allocation_size),
                            static_cast<std::uint64_t>(context->properties.limits.maxStorageBufferRange));
  if (static_cast<std::uint64_t>(logical_size) > maximum_allocation) {
    return std::unexpected(make_size_error(SCANNER_STATUS_OUT_OF_MEMORY,
                                           SCANNER_DIAGNOSTIC_GPU_BUFFER_REQUEST_TOO_LARGE,
                                           maximum_allocation,
                                           logical_size));
  }
  auto allocation = std::make_shared<BufferAllocation>(context);
  allocation->logical_size = logical_size;

  VkBufferCreateInfo buffer_info{};
  buffer_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  buffer_info.size = static_cast<VkDeviceSize>(logical_size);
  buffer_info.usage = request.usage;
  buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  VkResult result = vkCreateBuffer(context->device, &buffer_info, nullptr, &allocation->buffer);
  if (!vulkan_succeeded(result)) {
    return std::unexpected(
      make_vulkan_error(map_operation_status(result), SCANNER_DIAGNOSTIC_GPU_VULKAN_MEMORY_FAILED, result));
  }

  VkMemoryRequirements requirements{};
  vkGetBufferMemoryRequirements(context->device, allocation->buffer, &requirements);
  if (requirements.size > context->max_memory_allocation_size) {
    return std::unexpected(make_size_error(SCANNER_STATUS_OUT_OF_MEMORY,
                                           SCANNER_DIAGNOSTIC_GPU_VULKAN_MEMORY_FAILED,
                                           context->max_memory_allocation_size,
                                           requirements.size));
  }
  const auto memory_type = find_host_visible_memory_type(requirements.memoryTypeBits, *context);
  if (!memory_type.has_value()) {
    return std::unexpected(make_vulkan_error(SCANNER_STATUS_NOT_SUPPORTED,
                                             SCANNER_DIAGNOSTIC_GPU_VULKAN_MEMORY_FAILED,
                                             VK_ERROR_FEATURE_NOT_PRESENT));
  }
  VkMemoryAllocateInfo memory_info{};
  memory_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  memory_info.allocationSize = requirements.size;
  memory_info.memoryTypeIndex = *memory_type;
  result = vkAllocateMemory(context->device, &memory_info, nullptr, &allocation->memory);
  if (!vulkan_succeeded(result)) {
    return std::unexpected(
      make_vulkan_error(map_operation_status(result), SCANNER_DIAGNOSTIC_GPU_VULKAN_MEMORY_FAILED, result));
  }
  result = vkBindBufferMemory(context->device, allocation->buffer, allocation->memory, 0);
  if (!vulkan_succeeded(result)) {
    return std::unexpected(
      make_vulkan_error(map_operation_status(result), SCANNER_DIAGNOSTIC_GPU_VULKAN_MEMORY_FAILED, result));
  }
  result = vkMapMemory(context->device, allocation->memory, 0, requirements.size, 0, &allocation->mapped);
  if (!vulkan_succeeded(result)) {
    return std::unexpected(
      make_vulkan_error(map_operation_status(result), SCANNER_DIAGNOSTIC_GPU_VULKAN_MEMORY_FAILED, result));
  }
  allocation->allocation_size = requirements.size;
  allocation->coherent = (static_cast<std::uint32_t>(memory_type_property_flags(*context, *memory_type)) &
                          static_cast<std::uint32_t>(VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) != 0U;
  return allocation;
}

[[nodiscard]] auto flush_mapped(const VulkanContext& context, const BufferAllocation& allocation)
  -> Result<void> {
  if (allocation.coherent) {
    return {};
  }
  VkMappedMemoryRange range{};
  range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
  range.memory = allocation.memory;
  range.offset = 0;
  range.size = VK_WHOLE_SIZE;
  if (const VkResult result = vkFlushMappedMemoryRanges(context.device, 1, &range);
      !vulkan_succeeded(result)) {
    return std::unexpected(
      make_vulkan_error(map_operation_status(result), SCANNER_DIAGNOSTIC_GPU_VULKAN_MEMORY_FAILED, result));
  }
  return {};
}

[[nodiscard]] auto invalidate_mapped(const VulkanContext& context, const BufferAllocation& allocation)
  -> Result<void> {
  if (allocation.coherent) {
    return {};
  }
  VkMappedMemoryRange range{};
  range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
  range.memory = allocation.memory;
  range.offset = 0;
  range.size = VK_WHOLE_SIZE;
  if (const VkResult result = vkInvalidateMappedMemoryRanges(context.device, 1, &range);
      !vulkan_succeeded(result)) {
    return std::unexpected(
      make_vulkan_error(map_operation_status(result), SCANNER_DIAGNOSTIC_GPU_VULKAN_MEMORY_FAILED, result));
  }
  return {};
}

class VulkanBufferPool {
public:
  explicit VulkanBufferPool(std::shared_ptr<VulkanContext> context) : context_(std::move(context)) {}

  VulkanBufferPool(const VulkanBufferPool&) = delete;
  auto operator=(const VulkanBufferPool&) -> VulkanBufferPool& = delete;
  VulkanBufferPool(VulkanBufferPool&&) = delete;
  auto operator=(VulkanBufferPool&&) -> VulkanBufferPool& = delete;
  ~VulkanBufferPool() = default;

  [[nodiscard]] auto acquire(const std::size_t byte_size) -> Result<std::shared_ptr<BufferAllocation>> {
    const std::size_t logical_size = std::max<std::size_t>(byte_size, 1U);
    if (const auto found = free_buffers_.find(logical_size);
        found != free_buffers_.end() && !found->second.empty()) {
      auto allocation = std::move(found->second.back());
      found->second.pop_back();
      if (found->second.empty()) {
        free_buffers_.erase(found);
      }
      return allocation;
    }
    return create_buffer_allocation(context_,
                                    BufferAllocationRequest{
                                      .size = byte_size,
                                      .usage = kStorageBufferUsage,
                                    });
  }

  void mark_in_flight(const std::shared_ptr<BufferAllocation>& allocation) {
    if (allocation == nullptr || is_in_flight(*allocation)) {
      return;
    }
    in_flight_.push_back(allocation);
  }

  [[nodiscard]] auto is_in_flight(const BufferAllocation& allocation) const noexcept -> bool {
    return std::ranges::any_of(
      in_flight_, [&allocation](const auto& pending) -> bool { return pending.get() == &allocation; });
  }

  void end_batch() noexcept {
    for (const auto& allocation : in_flight_) {
      if (allocation.use_count() != 1) {
        continue;
      }
      try {
        free_buffers_[allocation->logical_size].push_back(allocation);
      } catch (...) {
        // Reuse is optional; dropping the cache entry preserves safety under allocation failure.
        // ReSharper disable once CppRedundantControlFlowJump
        continue;
      }
    }
    in_flight_.clear();
  }

  void release(std::shared_ptr<BufferAllocation> allocation) noexcept {
    if (allocation == nullptr || is_in_flight(*allocation)) {
      return;
    }
    try {
      free_buffers_[allocation->logical_size].push_back(std::move(allocation));
    } catch (...) {
      // Reuse is optional; the local shared pointer releases the allocation on failure.
      // ReSharper disable once CppRedundantControlFlowJump
      return;
    }
  }

private:
  std::shared_ptr<VulkanContext> context_;
  std::unordered_map<std::size_t, std::vector<std::shared_ptr<BufferAllocation>>> free_buffers_;
  std::vector<std::shared_ptr<BufferAllocation>> in_flight_;
};

class VulkanGpuBuffer final : public Buffer {
public:
  VulkanGpuBuffer(std::shared_ptr<BufferAllocation> allocation, std::shared_ptr<VulkanBufferPool> pool)
    : allocation_(std::move(allocation)), pool_(std::move(pool)) {}

  VulkanGpuBuffer(const VulkanGpuBuffer&) = delete;
  auto operator=(const VulkanGpuBuffer&) -> VulkanGpuBuffer& = delete;
  VulkanGpuBuffer(VulkanGpuBuffer&&) = delete;
  auto operator=(VulkanGpuBuffer&&) -> VulkanGpuBuffer& = delete;

  ~VulkanGpuBuffer() override {
    if (pool_ != nullptr && allocation_ != nullptr) {
      pool_->release(std::move(allocation_));
    }
  }

  [[nodiscard]] auto byte_size() const noexcept -> std::size_t override { return allocation_->logical_size; }

  [[nodiscard]] auto allocation() noexcept -> std::shared_ptr<BufferAllocation>& { return allocation_; }

  [[nodiscard]] auto allocation() const noexcept -> const std::shared_ptr<BufferAllocation>& {
    return allocation_;
  }

private:
  std::shared_ptr<BufferAllocation> allocation_;
  std::shared_ptr<VulkanBufferPool> pool_;
};

struct DispatchShape {
  std::uint32_t groups_x{0};
  std::uint32_t groups_y{0};
  std::uint32_t groups_z{0};
};

[[nodiscard]] auto compute_dispatch_shape(const vulkan_library::KernelShader& shader,
                                          const std::uint32_t invocations) noexcept -> DispatchShape {
  const std::uint64_t count = invocations;
  const std::uint64_t threads_x = shader.threads_x;
  constexpr std::uint64_t tile_x = kDispatchThreadsX;
  constexpr std::uint64_t layer = kDispatchThreadsPerLayer;
  if (count <= tile_x) {
    return DispatchShape{
      .groups_x = static_cast<std::uint32_t>((count + threads_x - 1U) / threads_x),
      .groups_y = 1U,
      .groups_z = 1U,
    };
  }
  if (count <= layer) {
    return DispatchShape{
      .groups_x = kDispatchWorkgroupsX,
      .groups_y = static_cast<std::uint32_t>((count + tile_x - 1U) / tile_x),
      .groups_z = 1U,
    };
  }
  return DispatchShape{
    .groups_x = kDispatchWorkgroupsX,
    .groups_y = kDispatchWorkgroupsY,
    .groups_z = static_cast<std::uint32_t>((count + layer - 1U) / layer),
  };
}

class VulkanGpuBackend final : public Backend {
public:
  explicit VulkanGpuBackend(std::shared_ptr<VulkanContext> context)
    : context_(std::move(context)), buffer_pool_(std::make_shared<VulkanBufferPool>(context_)) {}

  VulkanGpuBackend(const VulkanGpuBackend&) = delete;
  auto operator=(const VulkanGpuBackend&) -> VulkanGpuBackend& = delete;
  VulkanGpuBackend(VulkanGpuBackend&&) = delete;
  auto operator=(VulkanGpuBackend&&) -> VulkanGpuBackend& = delete;

  ~VulkanGpuBackend() override {
    if (recording_ && command_pool_ != VK_NULL_HANDLE) {
      vkResetCommandPool(context_->device, command_pool_, 0);
      recording_ = false;
    } else if (failure_.has_value()) {
      std::scoped_lock const lock(context_->queue_mutex);
      vkDeviceWaitIdle(context_->device);
    }
    buffer_pool_->end_batch();
    param_arena_.reset();
    if (descriptor_pool_ != VK_NULL_HANDLE) {
      vkDestroyDescriptorPool(context_->device, descriptor_pool_, nullptr);
      descriptor_pool_ = VK_NULL_HANDLE;
    }
    if (fence_ != VK_NULL_HANDLE) {
      vkDestroyFence(context_->device, fence_, nullptr);
      fence_ = VK_NULL_HANDLE;
    }
    if (command_pool_ != VK_NULL_HANDLE) {
      vkDestroyCommandPool(context_->device, command_pool_, nullptr);
      command_pool_ = VK_NULL_HANDLE;
    }
  }

  [[nodiscard]] auto initialize() -> Result<void> {
    VkCommandPoolCreateInfo command_pool_info{};
    command_pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    command_pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    command_pool_info.queueFamilyIndex = context_->queue_family_index;
    VkResult result = vkCreateCommandPool(context_->device, &command_pool_info, nullptr, &command_pool_);
    if (!vulkan_succeeded(result)) {
      return std::unexpected(make_vulkan_error(
        map_operation_status(result), SCANNER_DIAGNOSTIC_GPU_VULKAN_COMMAND_FAILED, result));
    }

    VkCommandBufferAllocateInfo command_buffer_info{};
    command_buffer_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    command_buffer_info.commandPool = command_pool_;
    command_buffer_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    command_buffer_info.commandBufferCount = 1;
    result = vkAllocateCommandBuffers(context_->device, &command_buffer_info, &command_buffer_);
    if (!vulkan_succeeded(result)) {
      return std::unexpected(make_vulkan_error(
        map_operation_status(result), SCANNER_DIAGNOSTIC_GPU_VULKAN_COMMAND_FAILED, result));
    }

    VkFenceCreateInfo fence_info{};
    fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    result = vkCreateFence(context_->device, &fence_info, nullptr, &fence_);
    if (!vulkan_succeeded(result)) {
      return std::unexpected(make_vulkan_error(
        map_operation_status(result), SCANNER_DIAGNOSTIC_GPU_VULKAN_COMMAND_FAILED, result));
    }

    constexpr std::array<VkDescriptorPoolSize, 2> pool_sizes{
      {
        VkDescriptorPoolSize{
          .type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
          .descriptorCount = kDescriptorPoolMaxSets,
        },
        VkDescriptorPoolSize{
          .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
          .descriptorCount = kDescriptorPoolMaxSets * kMaxStorageBindings,
        },
      },
    };
    VkDescriptorPoolCreateInfo descriptor_pool_info{};
    descriptor_pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    descriptor_pool_info.maxSets = kDescriptorPoolMaxSets;
    descriptor_pool_info.poolSizeCount = static_cast<std::uint32_t>(pool_sizes.size());
    descriptor_pool_info.pPoolSizes = pool_sizes.data();
    result = vkCreateDescriptorPool(context_->device, &descriptor_pool_info, nullptr, &descriptor_pool_);
    if (!vulkan_succeeded(result)) {
      return std::unexpected(
        make_vulkan_error(map_operation_status(result), SCANNER_DIAGNOSTIC_GPU_VULKAN_MEMORY_FAILED, result));
    }

    auto arena = create_buffer_allocation(context_,
                                          BufferAllocationRequest{
                                            .size = static_cast<std::size_t>(kParameterArenaBytes),
                                            .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                          });
    if (!arena) {
      return std::unexpected(arena.error());
    }
    param_arena_ = std::move(*arena);
    param_arena_offset_ = 0;
    return {};
  }

  [[nodiscard]] auto allocate(const std::size_t byte_size) -> Result<std::unique_ptr<Buffer>> override {
    if (failure_.has_value()) {
      return std::unexpected(*failure_);
    }
    auto allocation = buffer_pool_->acquire(byte_size);
    if (!allocation) {
      return std::unexpected(allocation.error());
    }
    return std::make_unique<VulkanGpuBuffer>(std::move(*allocation), buffer_pool_);
  }

  [[nodiscard]] auto write(Buffer& buffer, const std::span<const std::byte> bytes) -> Result<void> override {
    if (failure_.has_value()) {
      return std::unexpected(*failure_);
    }
    auto* const vulkan_buffer = dynamic_cast<VulkanGpuBuffer*>(&buffer);
    if (vulkan_buffer == nullptr || vulkan_buffer->allocation()->context != context_) {
      return std::unexpected(make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_INTERNAL_INVARIANT));
    }
    if (bytes.size() > vulkan_buffer->byte_size()) {
      return std::unexpected(make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                             SCANNER_DIAGNOSTIC_GPU_BUFFER_WRITE_OUT_OF_BOUNDS,
                                             vulkan_buffer->byte_size(),
                                             bytes.size()));
    }
    if (buffer_pool_->is_in_flight(*vulkan_buffer->allocation())) {
      if (auto result = flush(); !result) {
        return std::unexpected(result.error());
      }
    }
    if (!bytes.empty()) {
      std::memcpy(vulkan_buffer->allocation()->mapped, bytes.data(), bytes.size());
    }
    return flush_mapped(*context_, *vulkan_buffer->allocation());
  }

  [[nodiscard]] auto read(const Buffer& buffer, const std::span<std::byte> bytes) -> Result<void> override {
    if (failure_.has_value()) {
      return std::unexpected(*failure_);
    }
    const auto* const vulkan_buffer = dynamic_cast<const VulkanGpuBuffer*>(&buffer);
    if (vulkan_buffer == nullptr || vulkan_buffer->allocation()->context != context_) {
      return std::unexpected(make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_INTERNAL_INVARIANT));
    }
    if (bytes.size() > vulkan_buffer->byte_size()) {
      return std::unexpected(make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                             SCANNER_DIAGNOSTIC_GPU_BUFFER_READ_OUT_OF_BOUNDS,
                                             vulkan_buffer->byte_size(),
                                             bytes.size()));
    }
    if (auto result = flush(); !result) {
      return std::unexpected(result.error());
    }
    if (auto result = invalidate_mapped(*context_, *vulkan_buffer->allocation()); !result) {
      return std::unexpected(result.error());
    }
    if (!bytes.empty()) {
      std::memcpy(bytes.data(), vulkan_buffer->allocation()->mapped, bytes.size());
    }
    return {};
  }

  // Validation, descriptor-pool retry, mappings, barriers, and command recording share one
  // dispatch transaction and failure path.
  // NOLINTNEXTLINE(readability-function-cognitive-complexity) -- Atomic Vulkan dispatch transaction.
  [[nodiscard]] auto dispatch(const Dispatch& dispatch_request) -> Result<void> override {
    if (failure_.has_value()) {
      return std::unexpected(*failure_);
    }
    const auto kernel_index = static_cast<std::size_t>(std::to_underlying(dispatch_request.kernel));
    if (kernel_index >= vulkan_library::kKernelShaders.size() || dispatch_request.threadgroup_size == 0) {
      return std::unexpected(make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_INTERNAL_INVARIANT));
    }
    if (dispatch_request.invocations == 0) {
      return {};
    }
    const vulkan_library::KernelShader& shader = vulkan_library::kKernelShaders.at(kernel_index);
    if (dispatch_request.threadgroup_size != shader.threads_x || shader.threads_y != 1U ||
        shader.threads_z != 1U) {
      return std::unexpected(make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_INTERNAL_INVARIANT));
    }
    if (dispatch_request.params.size() > shader.uniform_buffer_size) {
      return std::unexpected(make_size_error(SCANNER_STATUS_INTERNAL,
                                             SCANNER_DIAGNOSTIC_GPU_KERNEL_PARAMETERS_TOO_LARGE,
                                             shader.uniform_buffer_size,
                                             dispatch_request.params.size()));
    }

    std::array<std::shared_ptr<BufferAllocation>, kMaxStorageBindings> storage{};
    for (std::size_t index = 0; index < dispatch_request.buffers.size(); ++index) {
      Buffer* const buffer = dispatch_request.buffers.at(index);
      if (buffer == nullptr) {
        continue;
      }
      if (index >= storage.size()) {
        return std::unexpected(make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_INTERNAL_INVARIANT));
      }
      auto* const vulkan_buffer = dynamic_cast<VulkanGpuBuffer*>(buffer);
      if (vulkan_buffer == nullptr || vulkan_buffer->allocation()->context != context_) {
        return std::unexpected(make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_INTERNAL_INVARIANT));
      }
      storage.at(index) = vulkan_buffer->allocation();
    }
    for (std::size_t index = 0; index < shader.storage_buffer_count; ++index) {
      const auto& allocation = storage.at(index);
      if (allocation == nullptr) {
        return std::unexpected(make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_INTERNAL_INVARIANT));
      }
      if (allocation->logical_size > context_->properties.limits.maxStorageBufferRange) {
        return std::unexpected(make_size_error(SCANNER_STATUS_OUT_OF_MEMORY,
                                               SCANNER_DIAGNOSTIC_GPU_BUFFER_REQUEST_TOO_LARGE,
                                               context_->properties.limits.maxStorageBufferRange,
                                               allocation->logical_size));
      }
    }
    for (std::size_t index = shader.storage_buffer_count; index < dispatch_request.buffers.size(); ++index) {
      if (dispatch_request.buffers.at(index) != nullptr) {
        return std::unexpected(make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_INTERNAL_INVARIANT));
      }
    }

    const auto [groups_x, groups_y, groups_z] = compute_dispatch_shape(shader, dispatch_request.invocations);
    if (const VkPhysicalDeviceLimits& limits = context_->properties.limits;
        groups_x == 0 || groups_y == 0 || groups_z == 0 || groups_x > limits.maxComputeWorkGroupCount[0] ||
        groups_y > limits.maxComputeWorkGroupCount[1] || groups_z > limits.maxComputeWorkGroupCount[2]) {
      return std::unexpected(make_size_error(SCANNER_STATUS_NOT_SUPPORTED,
                                             SCANNER_DIAGNOSTIC_GPU_DISPATCH_LIMITS_EXCEEDED,
                                             limits.maxComputeWorkGroupCount[0],
                                             dispatch_request.invocations));
    }

    std::optional<VkDeviceSize> reserved_offset;
    VkDescriptorSet descriptor_set = VK_NULL_HANDLE;
    for (int attempt = 0; attempt < 2; ++attempt) {
      if (!ensure_recording()) {
        return std::unexpected(failure_error());
      }
      reserved_offset = reserve_parameters(shader.uniform_buffer_size);
      if (!reserved_offset.has_value()) {
        if (attempt == 0) {
          if (auto flushed = flush(); !flushed) {
            return std::unexpected(flushed.error());
          }
          continue;
        }
        return std::unexpected(make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_INTERNAL_INVARIANT));
      }
      const VkResult descriptor_result = allocate_descriptor_set(shader.storage_buffer_count, descriptor_set);
      if (vulkan_succeeded(descriptor_result)) {
        break;
      }
      if ((descriptor_result == VK_ERROR_OUT_OF_POOL_MEMORY ||
           descriptor_result == VK_ERROR_FRAGMENTED_POOL) &&
          attempt == 0) {
        if (auto flushed = flush(); !flushed) {
          return std::unexpected(flushed.error());
        }
        continue;
      }
      return std::unexpected(make_vulkan_error(map_operation_status(descriptor_result),
                                               SCANNER_DIAGNOSTIC_GPU_VULKAN_COMMAND_FAILED,
                                               descriptor_result));
    }
    if (!reserved_offset.has_value() || descriptor_set == VK_NULL_HANDLE) {
      return std::unexpected(make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_INTERNAL_INVARIANT));
    }

    const VkDeviceSize parameter_offset = *reserved_offset;
    const VkDeviceSize uniform_size = shader.uniform_buffer_size;
    param_arena_offset_ = parameter_offset + uniform_size;
    const std::span parameter_memory(static_cast<std::byte*>(param_arena_->mapped),
                                     static_cast<std::size_t>(kParameterArenaBytes));
    const auto parameter_span =
      parameter_memory.subspan(static_cast<std::size_t>(parameter_offset), shader.uniform_buffer_size);
    std::memset(parameter_span.data(), 0, parameter_span.size());
    if (!dispatch_request.params.empty()) {
      std::memcpy(parameter_span.data(), dispatch_request.params.data(), dispatch_request.params.size());
    }
    if (auto flushed = flush_mapped(*context_, *param_arena_); !flushed) {
      return std::unexpected(flushed.error());
    }

    std::array<VkDescriptorBufferInfo, kMaxKernelBuffers> buffer_infos{};
    std::array<VkWriteDescriptorSet, kMaxKernelBuffers> writes{};
    buffer_infos.at(0).buffer = param_arena_->buffer;
    buffer_infos.at(0).offset = parameter_offset;
    buffer_infos.at(0).range = uniform_size;
    writes.at(0).sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes.at(0).dstSet = descriptor_set;
    writes.at(0).dstBinding = 0;
    writes.at(0).descriptorCount = 1;
    writes.at(0).descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    writes.at(0).pBufferInfo = &buffer_infos.at(0);
    for (std::size_t index = 0; index < shader.storage_buffer_count; ++index) {
      const auto& allocation = storage.at(index);
      buffer_infos.at(index + 1U).buffer = allocation->buffer;
      buffer_infos.at(index + 1U).offset = 0;
      buffer_infos.at(index + 1U).range = allocation->logical_size;
      writes.at(index + 1U).sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      writes.at(index + 1U).dstSet = descriptor_set;
      writes.at(index + 1U).dstBinding = static_cast<std::uint32_t>(index + 1U);
      writes.at(index + 1U).descriptorCount = 1;
      writes.at(index + 1U).descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
      writes.at(index + 1U).pBufferInfo = &buffer_infos.at(index + 1U);
    }
    vkUpdateDescriptorSets(context_->device,
                           static_cast<std::uint32_t>(shader.storage_buffer_count + 1U),
                           writes.data(),
                           0,
                           nullptr);

    try {
      for (std::size_t index = 0; index < shader.storage_buffer_count; ++index) {
        buffer_pool_->mark_in_flight(storage.at(index));
      }
    } catch (const std::bad_alloc&) {
      return std::unexpected(
        make_error(SCANNER_STATUS_OUT_OF_MEMORY, SCANNER_DIAGNOSTIC_GPU_BUFFER_ALLOCATION_FAILED));
    }

    if (batch_dispatch_count_ != 0) {
      record_compute_barrier();
    }
    vkCmdBindPipeline(command_buffer_, VK_PIPELINE_BIND_POINT_COMPUTE, context_->pipelines.at(kernel_index));
    vkCmdBindDescriptorSets(command_buffer_,
                            VK_PIPELINE_BIND_POINT_COMPUTE,
                            context_->pipeline_layouts.at(shader.storage_buffer_count),
                            0,
                            1,
                            &descriptor_set,
                            0,
                            nullptr);
    vkCmdDispatch(command_buffer_, groups_x, groups_y, groups_z);
    ++batch_dispatch_count_;
    return {};
  }

  [[nodiscard]] auto flush() -> Result<void> override {
    if (failure_.has_value()) {
      return std::unexpected(*failure_);
    }
    if (!recording_) {
      return {};
    }
    record_compute_to_host_barrier();
    VkResult result = vkEndCommandBuffer(command_buffer_);
    if (!vulkan_succeeded(result)) {
      recording_ = false;
      failure_ =
        make_vulkan_error(map_operation_status(result), SCANNER_DIAGNOSTIC_GPU_VULKAN_COMMAND_FAILED, result);
      return std::unexpected(*failure_);
    }
    result = vkResetFences(context_->device, 1, &fence_);
    if (!vulkan_succeeded(result)) {
      recording_ = false;
      failure_ =
        make_vulkan_error(map_operation_status(result), SCANNER_DIAGNOSTIC_GPU_VULKAN_COMMAND_FAILED, result);
      return std::unexpected(*failure_);
    }
    VkSubmitInfo submit_info{};
    submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit_info.commandBufferCount = 1;
    submit_info.pCommandBuffers = &command_buffer_;
    {
      std::scoped_lock const lock(context_->queue_mutex);
      result = vkQueueSubmit(context_->queue, 1, &submit_info, fence_);
      if (vulkan_succeeded(result)) {
        result =
          vkWaitForFences(context_->device, 1, &fence_, VK_TRUE, std::numeric_limits<std::uint64_t>::max());
      }
    }
    recording_ = false;
    if (!vulkan_succeeded(result)) {
      failure_ =
        make_vulkan_error(map_operation_status(result), SCANNER_DIAGNOSTIC_GPU_VULKAN_COMMAND_FAILED, result);
      return std::unexpected(*failure_);
    }
    buffer_pool_->end_batch();
    param_arena_offset_ = 0;
    batch_dispatch_count_ = 0;
    if (const VkResult reset_result = vkResetDescriptorPool(context_->device, descriptor_pool_, 0);
        !vulkan_succeeded(reset_result)) {
      failure_ = make_vulkan_error(
        map_operation_status(reset_result), SCANNER_DIAGNOSTIC_GPU_VULKAN_COMMAND_FAILED, reset_result);
      return std::unexpected(*failure_);
    }
    return {};
  }

private:
  [[nodiscard]] auto failure_error() const -> Error {
    if (failure_.has_value()) {
      return *failure_;
    }
    return make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_INTERNAL_INVARIANT);
  }

  [[nodiscard]] auto ensure_recording() -> bool {
    if (recording_) {
      return true;
    }
    VkResult result = vkResetCommandBuffer(command_buffer_, 0);
    if (!vulkan_succeeded(result)) {
      failure_ =
        make_vulkan_error(map_operation_status(result), SCANNER_DIAGNOSTIC_GPU_VULKAN_COMMAND_FAILED, result);
      return false;
    }
    VkCommandBufferBeginInfo begin_info{};
    begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    result = vkBeginCommandBuffer(command_buffer_, &begin_info);
    if (!vulkan_succeeded(result)) {
      failure_ =
        make_vulkan_error(map_operation_status(result), SCANNER_DIAGNOSTIC_GPU_VULKAN_COMMAND_FAILED, result);
      return false;
    }
    recording_ = true;
    batch_dispatch_count_ = 0;
    param_arena_offset_ = 0;
    VkMemoryBarrier host_barrier{};
    host_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    host_barrier.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
    host_barrier.dstAccessMask = kShaderReadWriteAccess;
    vkCmdPipelineBarrier(command_buffer_,
                         VK_PIPELINE_STAGE_HOST_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0,
                         1,
                         &host_barrier,
                         0,
                         nullptr,
                         0,
                         nullptr);
    return true;
  }

  // Records a command in the owned Vulkan command buffer.
  // ReSharper disable once CppMemberFunctionMayBeConst
  void record_compute_barrier() noexcept {
    VkMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    barrier.srcAccessMask = kShaderReadWriteAccess;
    barrier.dstAccessMask = kShaderReadWriteAccess;
    vkCmdPipelineBarrier(command_buffer_,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0,
                         1,
                         &barrier,
                         0,
                         nullptr,
                         0,
                         nullptr);
  }

  // Records a command in the owned Vulkan command buffer before submission.
  // ReSharper disable once CppMemberFunctionMayBeConst
  void record_compute_to_host_barrier() noexcept {
    VkMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(command_buffer_,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_HOST_BIT,
                         0,
                         1,
                         &barrier,
                         0,
                         nullptr,
                         0,
                         nullptr);
  }

  [[nodiscard]] auto reserve_parameters(const std::uint32_t size) const noexcept
    -> std::optional<VkDeviceSize> {
    const VkDeviceSize alignment =
      std::max<VkDeviceSize>(1U, context_->properties.limits.minUniformBufferOffsetAlignment);
    const VkDeviceSize remainder = param_arena_offset_ % alignment;
    const VkDeviceSize padding = remainder == 0 ? 0 : alignment - remainder;
    if (const VkDeviceSize requested = size;
        requested > kParameterArenaBytes || padding > kParameterArenaBytes - param_arena_offset_ ||
        requested > kParameterArenaBytes - param_arena_offset_ - padding) {
      return std::nullopt;
    }
    return param_arena_offset_ + padding;
  }

  // Allocating descriptor sets mutates the owned Vulkan descriptor pool.
  // ReSharper disable once CppMemberFunctionMayBeConst
  [[nodiscard]] auto allocate_descriptor_set(const std::uint32_t storage_count,
                                             VkDescriptorSet& descriptor_set) noexcept -> VkResult {
    VkDescriptorSetAllocateInfo allocate_info{};
    allocate_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocate_info.descriptorPool = descriptor_pool_;
    allocate_info.descriptorSetCount = 1;
    allocate_info.pSetLayouts = &context_->descriptor_set_layouts.at(storage_count);
    return vkAllocateDescriptorSets(context_->device, &allocate_info, &descriptor_set);
  }

  std::shared_ptr<VulkanContext> context_;
  std::shared_ptr<VulkanBufferPool> buffer_pool_;
  VkCommandPool command_pool_{VK_NULL_HANDLE};
  VkCommandBuffer command_buffer_{VK_NULL_HANDLE};
  VkFence fence_{VK_NULL_HANDLE};
  VkDescriptorPool descriptor_pool_{VK_NULL_HANDLE};
  std::shared_ptr<BufferAllocation> param_arena_;
  VkDeviceSize param_arena_offset_{0};
  std::optional<Error> failure_;
  std::uint32_t batch_dispatch_count_{0};
  bool recording_{false};
};

} // namespace

auto create_vulkan_backend() -> Result<std::unique_ptr<Backend>> {
  try {
    const auto context = vulkan_context();
    if (!context || !context->valid) {
      return std::unexpected(make_platform_error(
        context != nullptr ? context->failure_status : SCANNER_STATUS_NOT_SUPPORTED,
        context != nullptr ? context->failure_id : SCANNER_DIAGNOSTIC_GPU_VULKAN_UNAVAILABLE,
        context != nullptr ? context->failure_code : 0));
    }
    auto backend = std::make_unique<VulkanGpuBackend>(context);
    if (auto initialized = backend->initialize(); !initialized) {
      return std::unexpected(initialized.error());
    }
    return std::unique_ptr<Backend>(std::move(backend));
  } catch (const std::bad_alloc&) {
    return std::unexpected(make_vulkan_error(SCANNER_STATUS_OUT_OF_MEMORY,
                                             SCANNER_DIAGNOSTIC_GPU_VULKAN_MEMORY_FAILED,
                                             VK_ERROR_OUT_OF_HOST_MEMORY));
  } catch (...) {
    return std::unexpected(make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_INTERNAL_INVARIANT));
  }
}

auto vulkan_backend_available() noexcept -> bool {
  try {
    const auto context = vulkan_context();
    return context && context->valid;
  } catch (...) {
    return false;
  }
}

} // namespace scanner::core::gpu
