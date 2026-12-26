#include "gpu_backend.hpp"

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <utility>

namespace scanner::core::gpu::metal_library {

// Generated binary blob uses an incomplete external array declaration so
// consumers do not duplicate the metallib byte count.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays)
extern const unsigned char kPipelineMetallib[];
extern const std::size_t kPipelineMetallibSize;

} // namespace scanner::core::gpu::metal_library

namespace scanner::core::gpu {

namespace {

constexpr std::size_t kMaxKernelParameterBytes = 4096U;
constexpr auto kMaxMetalBufferLength = std::numeric_limits<NSUInteger>::max();

struct MetalContext {
  __strong id<MTLDevice> device{nil};
  __strong id<MTLCommandQueue> queue{nil};
  __strong NSMutableDictionary<NSNumber*, id<MTLComputePipelineState>>* pipelines{nil};
  scanner_diagnostic_id failure_id{SCANNER_DIAGNOSTIC_GPU_METAL_UNAVAILABLE};
  std::int64_t failure_code{0};
  bool valid{false};

  MetalContext() {
    @autoreleasepool {
      id<MTLDevice> const created_device = MTLCreateSystemDefaultDevice();
      if (created_device == nil) {
        failure_id = SCANNER_DIAGNOSTIC_GPU_METAL_DEVICE_UNAVAILABLE;
        return;
      }
      id<MTLCommandQueue> const created_queue = [created_device newCommandQueue];
      if (created_queue == nil) {
        failure_id = SCANNER_DIAGNOSTIC_GPU_METAL_QUEUE_FAILED;
        return;
      }

      dispatch_data_t const data =
        dispatch_data_create(static_cast<const void*>(metal_library::kPipelineMetallib),
                             metal_library::kPipelineMetallibSize,
                             dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0),
                             DISPATCH_DATA_DESTRUCTOR_DEFAULT);
      NSError* library_error = nil;
      id<MTLLibrary> const library = [created_device newLibraryWithData:data error:&library_error];
      if (library == nil) {
        failure_id = SCANNER_DIAGNOSTIC_GPU_METAL_LIBRARY_FAILED;
        failure_code = library_error != nil ? library_error.code : 0;
        return;
      }

      const auto kernel_count = std::to_underlying(Kernel::count);
      NSMutableDictionary<NSNumber*, id<MTLComputePipelineState>>* const created_pipelines =
        [NSMutableDictionary dictionaryWithCapacity:kernel_count];
      for (std::uint32_t kernel_index = 0; kernel_index < kernel_count; ++kernel_index) {
        const auto kernel = static_cast<Kernel>(kernel_index);
        const char* entry_name = kernel_entry_name(kernel);
        NSString* const name = [NSString stringWithUTF8String:entry_name];
        id<MTLFunction> const function = name == nil ? nil : [library newFunctionWithName:name];
        if (function == nil) {
          failure_id = SCANNER_DIAGNOSTIC_GPU_METAL_FUNCTION_MISSING;
          return;
        }
        NSError* pipeline_error = nil;
        id<MTLComputePipelineState> const pipeline =
          [created_device newComputePipelineStateWithFunction:function error:&pipeline_error];
        if (pipeline == nil) {
          failure_id = SCANNER_DIAGNOSTIC_GPU_METAL_PIPELINE_CREATION_FAILED;
          failure_code = pipeline_error != nil ? pipeline_error.code : 0;
          return;
        }
        // Objective-C boxed expressions require these parentheses.
        // NOLINTNEXTLINE(readability-redundant-parentheses)
        created_pipelines[@(kernel_index)] = pipeline;
      }

      device = created_device;
      queue = created_queue;
      pipelines = created_pipelines;
      valid = true;
    }
  }
};

auto metal_context() -> std::shared_ptr<MetalContext> {
  static const std::shared_ptr<MetalContext> context = std::make_shared<MetalContext>();
  return context;
}

class MetalGpuBuffer final : public Buffer {
public:
  explicit MetalGpuBuffer(id<MTLBuffer> buffer) : buffer_(buffer) {}

  [[nodiscard]] auto byte_size() const noexcept -> std::size_t override {
    return static_cast<std::size_t>(buffer_.length);
  }

  __strong id<MTLBuffer> buffer_;
};

class MetalGpuBackend final : public Backend {
public:
  explicit MetalGpuBackend(std::shared_ptr<MetalContext> context) : context_(std::move(context)) {}

  [[nodiscard]] auto allocate(const std::size_t byte_size) -> Result<std::unique_ptr<Buffer>> override {
    const std::size_t allocation_size = std::max<std::size_t>(byte_size, 1U);
    if (allocation_size > static_cast<std::size_t>(kMaxMetalBufferLength)) {
      return std::unexpected(make_size_error(SCANNER_STATUS_OUT_OF_MEMORY,
                                             SCANNER_DIAGNOSTIC_GPU_BUFFER_REQUEST_TOO_LARGE,
                                             static_cast<std::uint64_t>(kMaxMetalBufferLength),
                                             allocation_size));
    }
    id<MTLBuffer> const buffer =
      [context_->device newBufferWithLength:static_cast<NSUInteger>(allocation_size)
                                    options:MTLResourceStorageModeShared];
    if (buffer == nil) {
      return std::unexpected(make_size_error(
        SCANNER_STATUS_OUT_OF_MEMORY, SCANNER_DIAGNOSTIC_GPU_BUFFER_ALLOCATION_FAILED, allocation_size, 0));
    }
    return std::unique_ptr<Buffer>(new MetalGpuBuffer(buffer));
  }

  [[nodiscard]] auto write(Buffer& buffer, const std::span<const std::byte> bytes) -> Result<void> override {
    auto const* const metal_buffer = dynamic_cast<MetalGpuBuffer*>(&buffer);
    if (metal_buffer == nullptr) {
      return std::unexpected(make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_INTERNAL_INVARIANT));
    }
    if (bytes.size() > metal_buffer->byte_size()) {
      return std::unexpected(make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                             SCANNER_DIAGNOSTIC_GPU_BUFFER_WRITE_OUT_OF_BOUNDS,
                                             metal_buffer->byte_size(),
                                             bytes.size()));
    }
    if (!bytes.empty()) {
      std::memcpy(metal_buffer->buffer_.contents, bytes.data(), bytes.size());
    }
    return {};
  }

  [[nodiscard]] auto read(const Buffer& buffer, const std::span<std::byte> bytes) -> Result<void> override {
    const auto* const metal_buffer = dynamic_cast<const MetalGpuBuffer*>(&buffer);
    if (metal_buffer == nullptr) {
      return std::unexpected(make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_INTERNAL_INVARIANT));
    }
    if (bytes.size() > metal_buffer->byte_size()) {
      return std::unexpected(make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                             SCANNER_DIAGNOSTIC_GPU_BUFFER_READ_OUT_OF_BOUNDS,
                                             metal_buffer->byte_size(),
                                             bytes.size()));
    }
    if (!bytes.empty()) {
      std::memcpy(bytes.data(), metal_buffer->buffer_.contents, bytes.size());
    }
    return {};
  }

  [[nodiscard]] auto dispatch(const Dispatch& dispatch_request) -> Result<void> override {
    if (dispatch_request.kernel >= Kernel::count || dispatch_request.invocations == 0 ||
        dispatch_request.threadgroup_size == 0) {
      return {};
    }
    if (dispatch_request.params.size() > kMaxKernelParameterBytes) {
      return std::unexpected(make_size_error(SCANNER_STATUS_INTERNAL,
                                             SCANNER_DIAGNOSTIC_GPU_KERNEL_PARAMETERS_TOO_LARGE,
                                             kMaxKernelParameterBytes,
                                             dispatch_request.params.size()));
    }

    std::array<MetalGpuBuffer*, kMaxKernelBuffers> metal_buffers{};
    std::size_t metal_buffer_count = 0;
    for (Buffer* const buffer : dispatch_request.buffers) {
      if (buffer == nullptr) {
        break;
      }
      auto* const metal_buffer = dynamic_cast<MetalGpuBuffer*>(buffer);
      if (metal_buffer == nullptr) {
        return std::unexpected(make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_INTERNAL_INVARIANT));
      }
      metal_buffers.at(metal_buffer_count++) = metal_buffer;
    }

    Result<void> result;
    @autoreleasepool {
      id<MTLComputePipelineState> const pipeline =
        context_->pipelines[@(static_cast<std::uint32_t>(std::to_underlying(dispatch_request.kernel)))];
      if (pipeline == nil) {
        result =
          std::unexpected(make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_GPU_PIPELINE_UNAVAILABLE));
      } else {
        id<MTLCommandBuffer> const command_buffer = [context_->queue commandBuffer];
        id<MTLComputeCommandEncoder> const encoder = [command_buffer computeCommandEncoder];
        if (command_buffer == nil || encoder == nil) {
          result =
            std::unexpected(make_error(SCANNER_STATUS_IMAGE, SCANNER_DIAGNOSTIC_GPU_COMMAND_ENCODER_FAILED));
        } else {
          [encoder setComputePipelineState:pipeline];
          if (!dispatch_request.params.empty()) {
            [encoder setBytes:dispatch_request.params.data() length:dispatch_request.params.size() atIndex:0];
          }
          for (std::size_t index = 0; index < metal_buffer_count; ++index) {
            const auto* const metal_buffer = metal_buffers.at(index);
            [encoder setBuffer:metal_buffer->buffer_ offset:0 atIndex:index + 1];
          }
          const MTLSize threads = MTLSizeMake(dispatch_request.invocations, 1, 1);
          const MTLSize threadgroup = MTLSizeMake(dispatch_request.threadgroup_size, 1, 1);
          [encoder dispatchThreads:threads threadsPerThreadgroup:threadgroup];
          [encoder endEncoding];
          [command_buffer commit];
          [command_buffer waitUntilCompleted];
          if (command_buffer.status != MTLCommandBufferStatusCompleted) {
            NSError* const error = command_buffer.error;
            result = std::unexpected(make_platform_error(SCANNER_STATUS_IMAGE,
                                                         SCANNER_DIAGNOSTIC_GPU_COMMAND_BUFFER_FAILED,
                                                         error != nil ? error.code : 0));
          }
        }
      }
    }
    return result;
  }

private:
  std::shared_ptr<MetalContext> context_;
};

} // namespace

auto create_metal_backend() -> Result<std::unique_ptr<Backend>> {
  auto context = metal_context();
  if (!context || !context->valid) {
    return std::unexpected(
      make_platform_error(SCANNER_STATUS_NOT_SUPPORTED,
                          context != nullptr ? context->failure_id : SCANNER_DIAGNOSTIC_GPU_METAL_UNAVAILABLE,
                          context != nullptr ? context->failure_code : 0));
  }
  return std::unique_ptr<Backend>(new MetalGpuBackend(std::move(context)));
}

auto metal_backend_available() noexcept -> bool {
  try {
    const auto context = metal_context();
    return context && context->valid;
  } catch (...) {
    return false;
  }
}

} // namespace scanner::core::gpu
