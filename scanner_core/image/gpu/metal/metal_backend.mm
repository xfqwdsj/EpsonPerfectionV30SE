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

class MetalBufferPool {
public:
  MetalBufferPool()
    : free_buffers_([NSMutableDictionary dictionary]), in_flight_([NSMutableArray array]),
      retired_([NSMutableArray array]) {}

  [[nodiscard]] auto acquire(const std::size_t allocation_size) -> id<MTLBuffer> {
    // Objective-C boxed expressions require these parentheses.
    // NOLINTNEXTLINE(readability-redundant-parentheses)
    NSNumber* const key = @(allocation_size);
    NSMutableArray<id<MTLBuffer>>* const buffers = free_buffers_[key];
    if (buffers == nil || buffers.count == 0U) {
      return nil;
    }
    id<MTLBuffer> const buffer = buffers.lastObject;
    [buffers removeLastObject];
    if (buffers.count == 0U) {
      [free_buffers_ removeObjectForKey:key];
    }
    return buffer;
  }

  [[nodiscard]] auto is_in_flight(id<MTLBuffer> buffer) const noexcept -> bool {
    return buffer != nil && [in_flight_ indexOfObjectIdenticalTo:buffer] != NSNotFound;
  }

  void mark_in_flight(id<MTLBuffer> buffer) {
    if (buffer != nil && !is_in_flight(buffer)) {
      [in_flight_ addObject:buffer];
    }
  }

  void recycle(id<MTLBuffer> buffer) {
    if (buffer == nil) {
      return;
    }
    if (is_in_flight(buffer)) {
      [retired_ addObject:buffer];
      return;
    }
    add_to_free(buffer);
  }

  void finish_in_flight(NSArray<id<MTLBuffer>>* buffers) {
    for (id<MTLBuffer> buffer in buffers) {
      [in_flight_ removeObjectIdenticalTo:buffer];
    }
    recycle_retired();
  }

  void cancel_in_flight(NSArray<id<MTLBuffer>>* buffers) {
    for (id<MTLBuffer> buffer in buffers) {
      [in_flight_ removeObjectIdenticalTo:buffer];
    }
    recycle_retired();
  }

private:
  void add_to_free(id<MTLBuffer> buffer) {
    NSNumber* const key = @(buffer.length);
    NSMutableArray<id<MTLBuffer>>* buffers = free_buffers_[key];
    if (buffers == nil) {
      buffers = [NSMutableArray array];
      free_buffers_[key] = buffers;
    }
    [buffers addObject:buffer];
  }

  void recycle_retired() {
    NSArray<id<MTLBuffer>>* const retired = [retired_ copy];
    for (id<MTLBuffer> buffer in retired) {
      if (!is_in_flight(buffer)) {
        [retired_ removeObjectIdenticalTo:buffer];
        add_to_free(buffer);
      }
    }
  }

  __strong NSMutableDictionary<NSNumber*, NSMutableArray<id<MTLBuffer>>*>* free_buffers_{nil};
  __strong NSMutableArray<id<MTLBuffer>>* in_flight_{nil};
  __strong NSMutableArray<id<MTLBuffer>>* retired_{nil};
};

class MetalGpuBuffer final : public Buffer {
public:
  MetalGpuBuffer(id<MTLBuffer> buffer, std::shared_ptr<MetalBufferPool> pool)
    : buffer_(buffer), pool_(std::move(pool)) {}

  MetalGpuBuffer(const MetalGpuBuffer&) = delete;
  auto operator=(const MetalGpuBuffer&) -> MetalGpuBuffer& = delete;
  MetalGpuBuffer(MetalGpuBuffer&&) = delete;
  auto operator=(MetalGpuBuffer&&) -> MetalGpuBuffer& = delete;

  ~MetalGpuBuffer() override {
    if (pool_ != nullptr) {
      pool_->recycle(buffer_);
    }
  }

  [[nodiscard]] auto byte_size() const noexcept -> std::size_t override {
    return static_cast<std::size_t>(buffer_.length);
  }

  __strong id<MTLBuffer> buffer_;
  std::shared_ptr<MetalBufferPool> pool_;
};

class MetalGpuBackend final : public Backend {
public:
  explicit MetalGpuBackend(std::shared_ptr<MetalContext> context)
    : context_(std::move(context)), pool_(std::make_shared<MetalBufferPool>()) {
    pending_resources_ = [NSMutableArray array];
  }

  MetalGpuBackend(const MetalGpuBackend&) = delete;
  auto operator=(const MetalGpuBackend&) -> MetalGpuBackend& = delete;
  MetalGpuBackend(MetalGpuBackend&&) = delete;
  auto operator=(MetalGpuBackend&&) -> MetalGpuBackend& = delete;

  ~MetalGpuBackend() override { discard_pending(); }

  [[nodiscard]] auto allocate(const std::size_t byte_size) -> Result<std::unique_ptr<Buffer>> override {
    const std::size_t allocation_size = std::max<std::size_t>(byte_size, 1U);
    if (allocation_size > static_cast<std::size_t>(kMaxMetalBufferLength)) {
      return std::unexpected(make_size_error(SCANNER_STATUS_OUT_OF_MEMORY,
                                             SCANNER_DIAGNOSTIC_GPU_BUFFER_REQUEST_TOO_LARGE,
                                             static_cast<std::uint64_t>(kMaxMetalBufferLength),
                                             allocation_size));
    }
    id<MTLBuffer> buffer = pool_->acquire(allocation_size);
    if (buffer == nil && pending_command_buffer_ != nil) {
      if (auto flushed = flush(); !flushed) {
        return std::unexpected(flushed.error());
      }
      buffer = pool_->acquire(allocation_size);
    }
    if (buffer == nil) {
      buffer = [context_->device newBufferWithLength:static_cast<NSUInteger>(allocation_size)
                                             options:MTLResourceStorageModeShared];
    }
    if (buffer == nil) {
      return std::unexpected(make_size_error(
        SCANNER_STATUS_OUT_OF_MEMORY, SCANNER_DIAGNOSTIC_GPU_BUFFER_ALLOCATION_FAILED, allocation_size, 0));
    }
    return std::unique_ptr<Buffer>(new MetalGpuBuffer(buffer, pool_));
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
    if (pool_->is_in_flight(metal_buffer->buffer_)) {
      if (auto result = flush(); !result) {
        return std::unexpected(result.error());
      }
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
    if (auto result = flush(); !result) {
      return std::unexpected(result.error());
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

    @autoreleasepool {
      id<MTLComputePipelineState> const pipeline =
        context_->pipelines[@(static_cast<std::uint32_t>(std::to_underlying(dispatch_request.kernel)))];
      if (pipeline == nil) {
        return std::unexpected(
          make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_GPU_PIPELINE_UNAVAILABLE));
      }
      if (pending_command_buffer_ == nil) {
        pending_command_buffer_ = [context_->queue commandBuffer];
        if (pending_command_buffer_ == nil) {
          return std::unexpected(
            make_error(SCANNER_STATUS_IMAGE, SCANNER_DIAGNOSTIC_GPU_COMMAND_ENCODER_FAILED));
        }
      }
      id<MTLComputeCommandEncoder> const encoder = [pending_command_buffer_ computeCommandEncoder];
      if (encoder == nil) {
        discard_pending();
        return std::unexpected(
          make_error(SCANNER_STATUS_IMAGE, SCANNER_DIAGNOSTIC_GPU_COMMAND_ENCODER_FAILED));
      }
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
      for (std::size_t index = 0; index < metal_buffer_count; ++index) {
        id<MTLBuffer> const buffer = metal_buffers.at(index)->buffer_;
        if ([pending_resources_ indexOfObjectIdenticalTo:buffer] == NSNotFound) {
          [pending_resources_ addObject:buffer];
        }
        pool_->mark_in_flight(buffer);
      }
    }
    return {};
  }

  [[nodiscard]] auto flush() -> Result<void> override {
    if (pending_command_buffer_ == nil) {
      return {};
    }
    id<MTLCommandBuffer> const command_buffer = pending_command_buffer_;
    [command_buffer commit];
    [command_buffer waitUntilCompleted];
    const bool completed = command_buffer.status == MTLCommandBufferStatusCompleted;
    NSError* const error = completed ? nil : command_buffer.error;
    const std::int64_t error_code = error != nil ? error.code : 0;
    pending_command_buffer_ = nil;
    pool_->finish_in_flight(pending_resources_);
    [pending_resources_ removeAllObjects];
    if (!completed) {
      return std::unexpected(
        make_platform_error(SCANNER_STATUS_IMAGE, SCANNER_DIAGNOSTIC_GPU_COMMAND_BUFFER_FAILED, error_code));
    }
    return {};
  }

private:
  void discard_pending() noexcept {
    if (pool_ != nullptr && pending_resources_ != nil) {
      pool_->cancel_in_flight(pending_resources_);
      [pending_resources_ removeAllObjects];
    }
    pending_command_buffer_ = nil;
  }

  std::shared_ptr<MetalContext> context_;
  std::shared_ptr<MetalBufferPool> pool_;
  __strong id<MTLCommandBuffer> pending_command_buffer_{nil};
  __strong NSMutableArray<id<MTLBuffer>>* pending_resources_{nil};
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
