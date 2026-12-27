#include "gpu_backend.hpp"
#include "scanner/core/detail/image_math.hpp"
#include "scanner/core/detail/numeric.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/gpu_backend_policy.hpp"
#include "scanner/core/gpu_backend_support.hpp"
#include "scanner/core/image.hpp"
#include "scanner/core/image_gpu.hpp"
#include "scanner/core/image_pipeline.hpp"
#include "scanner/core/scan_options.hpp"
#include "scanner/core/types.hpp"
#include "scanner/scanner_diagnostics.h"
#include "scanner/scanner_gpu_support.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace scanner::core::gpu {

namespace {

using Byte = std::byte;

constexpr std::size_t kRawSampleBytes = 16U;
// Shader neighborhood loops add up to 192 to signed 32-bit pixel coordinates.
constexpr std::uint32_t kMaxGpuDimension =
  static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()) - 192U;
constexpr std::uint64_t kMaxGpuTileCount =
  std::min<std::uint64_t>(std::numeric_limits<std::uint32_t>::max() / 4U,
                          std::numeric_limits<std::size_t>::max() / (4U * sizeof(float)));
constexpr std::size_t kUnsharpKernelSizeSeven = 7U;
constexpr std::size_t kUnsharpKernelSizeNine = 9U;

using detail::kBackgroundNormalizationTarget;

struct LutParams {
  std::uint32_t width;
  std::uint32_t height;
  std::uint32_t channels;
  std::uint32_t table_size;
  std::uint32_t per_channel;
};

struct ShadingParams {
  std::uint32_t width;
  std::uint32_t height;
  std::uint32_t channels;
  float strength;
};

struct CropParams {
  std::uint32_t full_width;
  std::uint32_t full_height;
  std::uint32_t crop_x;
  std::uint32_t crop_y;
  std::uint32_t dst_width;
  std::uint32_t dst_height;
  std::uint32_t channels;
};

struct ResizeParams {
  std::uint32_t full_width;
  std::uint32_t full_height;
  std::uint32_t source_width;
  std::uint32_t source_height;
  std::uint32_t crop_x;
  std::uint32_t crop_y;
  std::uint32_t output_width;
  std::uint32_t output_height;
  std::uint32_t channels;
  std::uint32_t scale_mode;
  std::uint32_t content_width;
  std::uint32_t content_height;
  std::uint32_t offset_x;
  std::uint32_t offset_y;
  float visible_width;
  float visible_height;
  float origin_x;
  float origin_y;
};

struct ColorMatrixParams {
  std::uint32_t width;
  std::uint32_t height;
  float c00;
  float c01;
  float c02;
  float c10;
  float c11;
  float c12;
  float c20;
  float c21;
  float c22;
};

struct ColorAdjustmentParams {
  std::uint32_t width;
  std::uint32_t height;
  std::uint32_t channels;
  float brightness;
  float contrast;
  float saturation;
  float balance_r;
  float balance_g;
  float balance_b;
};

struct BackgroundTileParams {
  std::uint32_t width;
  std::uint32_t height;
  std::uint32_t channels;
  std::uint32_t tile_size;
  std::uint32_t tile_columns;
  std::uint32_t tile_rows;
};

struct BackgroundReferenceParams {
  std::uint32_t tile_count;
};

struct BackgroundSmoothParams {
  std::uint32_t tile_columns;
  std::uint32_t tile_rows;
  float luma_ratio;
  float chroma_limit;
  float sample_weight_floor;
  float fill_confidence;
};

struct BackgroundRefineParams {
  std::uint32_t tile_columns;
  std::uint32_t tile_rows;
  float strength;
  float color_sigma;
};

struct BackgroundSeedParams {
  std::uint32_t width;
  std::uint32_t height;
  std::uint32_t channels;
  std::uint32_t tile_columns;
  std::uint32_t tile_rows;
  float target;
  float seed_threshold;
};

struct BackgroundApplyParams {
  std::uint32_t width;
  std::uint32_t height;
  std::uint32_t channels;
  std::uint32_t tile_columns;
  std::uint32_t tile_rows;
  float strength;
  float target;
  float near_density_low;
  float near_density_high;
  float far_density_low;
  float far_density_high;
};

struct SampleParams {
  std::uint32_t width;
  std::uint32_t height;
  std::uint32_t channels;
  std::uint32_t step;
};

struct StencilParams {
  std::uint32_t width;
  std::uint32_t height;
  std::uint32_t channels;
  float strength;
};

struct UnsharpHorizontalParams {
  std::uint32_t width;
  std::uint32_t height;
  std::uint32_t channels;
  std::uint32_t half_extent;
  std::uint32_t kernel_size;
};

struct UnsharpVerticalParams {
  std::uint32_t width;
  std::uint32_t height;
  std::uint32_t channels;
  std::uint32_t half_extent;
  std::uint32_t kernel_size;
  float amount;
};

struct GrayscaleParams {
  std::uint32_t width;
  std::uint32_t height;
};

struct BinaryParams {
  std::uint32_t width;
  std::uint32_t height;
  std::uint32_t channels;
  std::uint32_t bytes_per_row;
};

struct RawSample {
  std::uint32_t r;
  std::uint32_t g;
  std::uint32_t b;
  std::uint32_t reserved;
};

struct GpuImage {
  std::unique_ptr<Buffer> storage;
  std::uint32_t width{0};
  std::uint32_t height{0};
  PixelFormat format{PixelFormat::rgb8};
};

static_assert(std::is_trivially_copyable_v<LutParams>);
static_assert(std::is_trivially_copyable_v<ShadingParams>);
static_assert(std::is_trivially_copyable_v<CropParams>);
static_assert(std::is_trivially_copyable_v<ResizeParams>);
static_assert(std::is_trivially_copyable_v<ColorMatrixParams>);
static_assert(std::is_trivially_copyable_v<ColorAdjustmentParams>);
static_assert(std::is_trivially_copyable_v<BackgroundTileParams>);
static_assert(std::is_trivially_copyable_v<BackgroundReferenceParams>);
static_assert(std::is_trivially_copyable_v<BackgroundSmoothParams>);
static_assert(std::is_trivially_copyable_v<BackgroundRefineParams>);
static_assert(std::is_trivially_copyable_v<BackgroundApplyParams>);
static_assert(std::is_trivially_copyable_v<SampleParams>);
static_assert(std::is_trivially_copyable_v<StencilParams>);
static_assert(std::is_trivially_copyable_v<UnsharpHorizontalParams>);
static_assert(std::is_trivially_copyable_v<UnsharpVerticalParams>);
static_assert(std::is_trivially_copyable_v<GrayscaleParams>);
static_assert(std::is_trivially_copyable_v<BinaryParams>);
static_assert(sizeof(RawSample) == kRawSampleBytes);

[[nodiscard]] auto clamp_u8_double(const double value) noexcept -> std::uint8_t {
  if (!(value > 0.0)) {
    return 0;
  }
  if (value >= detail::kU8MaxReal) {
    return static_cast<std::uint8_t>(detail::kU8Max);
  }
  return static_cast<std::uint8_t>(std::lround(value));
}

[[nodiscard]] auto clamp_u16_double(const double value) noexcept -> std::uint16_t {
  if (!(value > 0.0)) {
    return 0;
  }
  if (value >= detail::kU16MaxReal) {
    return static_cast<std::uint16_t>(detail::kU16Max);
  }
  return static_cast<std::uint16_t>(std::lround(value));
}

[[nodiscard]] auto is_rgb_format(const PixelFormat format) noexcept -> bool {
  return format == PixelFormat::rgb8 || format == PixelFormat::rgb16;
}

[[nodiscard]] auto is_16_format(const PixelFormat format) noexcept -> bool {
  return format == PixelFormat::gray16 || format == PixelFormat::rgb16;
}

[[nodiscard]] auto is_binary_format(const PixelFormat format) noexcept -> bool {
  return format == PixelFormat::binary1;
}

[[nodiscard]] auto image_byte_size(const std::uint32_t width,
                                   const std::uint32_t height,
                                   const PixelFormat format) -> Result<std::size_t> {
  if (width == 0 || height == 0) {
    return std::unexpected(make_image_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_GPU_IMAGE_DIMENSIONS_INVALID,
                                            width,
                                            height,
                                            channels(format),
                                            0));
  }
  if (width > kMaxGpuDimension || height > kMaxGpuDimension) {
    return std::unexpected(make_size_error(SCANNER_STATUS_NOT_SUPPORTED,
                                           SCANNER_DIAGNOSTIC_GPU_DISPATCH_LIMITS_EXCEEDED,
                                           kMaxGpuDimension,
                                           std::max(width, height)));
  }
  const auto channel_count = static_cast<std::uint32_t>(channels(format));
  if (const auto pixel_count = static_cast<std::uint64_t>(width) * height;
      !detail::checked_gpu_element_count(pixel_count, channel_count)) {
    const auto actual_elements =
      channel_count != 0U && pixel_count <= std::numeric_limits<std::uint64_t>::max() / channel_count
        ? pixel_count * channel_count
        : std::numeric_limits<std::uint64_t>::max();
    return std::unexpected(make_size_error(SCANNER_STATUS_NOT_SUPPORTED,
                                           SCANNER_DIAGNOSTIC_GPU_DISPATCH_LIMITS_EXCEEDED,
                                           std::numeric_limits<std::uint32_t>::max(),
                                           actual_elements));
  }
  const std::uint64_t row_bytes =
    is_binary_format(format)
      ? (static_cast<std::uint64_t>(width) + 7U) / 8U
      : static_cast<std::uint64_t>(width) * channel_count * (is_16_format(format) ? 2U : 1U);
  const std::uint64_t total = row_bytes * static_cast<std::uint64_t>(height);
  if (total > std::numeric_limits<std::size_t>::max()) {
    return std::unexpected(make_image_error(
      SCANNER_STATUS_IMAGE, SCANNER_DIAGNOSTIC_GPU_IMAGE_SIZE_OVERFLOW, width, height, channels(format), 0));
  }
  return total;
}

[[nodiscard]] auto allocate_gpu_image(Backend& backend,
                                      const std::uint32_t width,
                                      const std::uint32_t height,
                                      const PixelFormat format) -> Result<GpuImage> {
  auto bytes = image_byte_size(width, height, format);
  if (!bytes) {
    return std::unexpected(bytes.error());
  }
  auto storage = backend.allocate(*bytes);
  if (!storage) {
    return std::unexpected(storage.error());
  }
  return GpuImage{.storage = std::move(*storage), .width = width, .height = height, .format = format};
}

template <typename T>
[[nodiscard]] auto typed_bytes(const std::span<const T> values) noexcept -> std::span<const Byte> {
  return std::as_bytes(values);
}

template <typename T>
[[nodiscard]] auto typed_writable_bytes(const std::span<T> values) noexcept -> std::span<Byte> {
  return std::as_writable_bytes(values);
}

[[nodiscard]] auto upload_bytes(Backend& backend, const std::span<const Byte> bytes)
  -> Result<std::unique_ptr<Buffer>> {
  auto buffer = backend.allocate(bytes.size());
  if (!buffer) {
    return std::unexpected(buffer.error());
  }
  if (!bytes.empty()) {
    if (auto written = backend.write(**buffer, bytes); !written) {
      return std::unexpected(written.error());
    }
  }
  return buffer;
}

template <typename T>
[[nodiscard]] auto upload_typed(Backend& backend, const std::span<const T> values)
  -> Result<std::unique_ptr<Buffer>> {
  return upload_bytes(backend, typed_bytes(values));
}

[[nodiscard]] auto upload_image(Backend& backend, const Image& image) -> Result<GpuImage> {
  auto storage = upload_bytes(backend, image.pixels);
  if (!storage) {
    return std::unexpected(storage.error());
  }
  return GpuImage{
    .storage = std::move(*storage),
    .width = image.width,
    .height = image.height,
    .format = image.format,
  };
}

[[nodiscard]] auto download_image(Backend& backend, const GpuImage& image) -> Result<Image> {
  auto bytes = image_byte_size(image.width, image.height, image.format);
  if (!bytes) {
    return std::unexpected(bytes.error());
  }
  Image result;
  result.width = image.width;
  result.height = image.height;
  result.format = image.format;
  result.pixels.resize(*bytes);
  if (!result.pixels.empty()) {
    if (auto read = backend.read(*image.storage, std::span(result.pixels.data(), result.pixels.size()));
        !read) {
      return std::unexpected(read.error());
    }
  }
  return result;
}

template <typename Params>
[[nodiscard]] auto dispatch_kernel(Backend& backend,
                                   const Kernel kernel,
                                   const std::uint64_t invocation_count,
                                   const Params& params,
                                   const std::initializer_list<Buffer*> buffers) -> Result<void> {
  if (invocation_count == 0) {
    return {};
  }
  if (invocation_count > std::numeric_limits<std::uint32_t>::max() || buffers.size() > kMaxKernelBuffers) {
    return std::unexpected(make_size_error(SCANNER_STATUS_IMAGE,
                                           SCANNER_DIAGNOSTIC_GPU_DISPATCH_LIMITS_EXCEEDED,
                                           std::numeric_limits<std::uint32_t>::max(),
                                           invocation_count));
  }
  Dispatch dispatch;
  dispatch.kernel = kernel;
  dispatch.invocations = static_cast<std::uint32_t>(invocation_count);
  dispatch.params = std::as_bytes(std::span<const Params>(&params, 1U));
  std::size_t index = 0;
  for (Buffer* buffer : buffers) {
    dispatch.buffers.at(index++) = buffer;
  }
  return backend.dispatch(dispatch);
}

template <typename T> struct HostLut {
  std::uint32_t table_count{1U};
  std::uint32_t table_size{};
  std::vector<T> values;
};

template <typename T> [[nodiscard]] constexpr auto lut_table_size() noexcept -> std::uint32_t {
  if constexpr (std::is_same_v<T, std::uint8_t>) {
    return detail::kU8ValueCount;
  } else {
    return detail::kU16ValueCount;
  }
}

template <typename T, typename Formula>
[[nodiscard]] auto build_unit_lut(const std::uint32_t table_count, const Formula& formula) -> HostLut<T> {
  constexpr std::uint32_t table_size = lut_table_size<T>();
  constexpr double maximum = std::is_same_v<T, std::uint8_t> ? detail::kU8MaxReal : detail::kU16MaxReal;
  HostLut<T> lut{
    .table_count = table_count,
    .table_size = table_size,
    .values = std::vector<T>(static_cast<std::size_t>(table_count) * table_size),
  };
  for (std::uint32_t c = 0; c < table_count; ++c) {
    for (std::uint32_t raw = 0; raw < table_size; ++raw) {
      const double unit = static_cast<double>(raw) / maximum;
      const double output = formula(c, raw, unit) * maximum;
      if constexpr (std::is_same_v<T, std::uint8_t>) {
        lut.values.at((static_cast<std::size_t>(c) * table_size) + raw) = clamp_u8_double(output);
      } else {
        lut.values.at((static_cast<std::size_t>(c) * table_size) + raw) = clamp_u16_double(output);
      }
    }
  }
  return lut;
}

template <typename T> [[nodiscard]] auto identity_lut() -> HostLut<T> {
  constexpr std::uint32_t table_size = lut_table_size<T>();
  HostLut<T> lut{
    .table_count = 1U,
    .table_size = table_size,
    .values = std::vector<T>(table_size),
  };
  for (std::uint32_t raw = 0; raw < table_size; ++raw) {
    lut.values.at(raw) = static_cast<T>(raw);
  }
  return lut;
}

template <typename T> void compose_lut(HostLut<T>& destination, const HostLut<T>& next) {
  const std::uint32_t table_size = destination.table_size;
  if (destination.table_count == 1U && next.table_count == 1U) {
    for (std::uint32_t raw = 0; raw < table_size; ++raw) {
      destination.values.at(raw) = next.values.at(destination.values.at(raw));
    }
    return;
  }
  if (destination.table_count == 1U) {
    std::vector<T> composed(static_cast<std::size_t>(next.table_count) * table_size);
    for (std::uint32_t c = 0; c < next.table_count; ++c) {
      for (std::uint32_t raw = 0; raw < table_size; ++raw) {
        const T intermediate = destination.values.at(raw);
        composed.at((static_cast<std::size_t>(c) * table_size) + raw) =
          next.values.at((static_cast<std::size_t>(c) * table_size) + intermediate);
      }
    }
    destination.table_count = next.table_count;
    destination.values = std::move(composed);
    return;
  }
  for (std::uint32_t c = 0; c < destination.table_count; ++c) {
    const std::uint32_t next_table = next.table_count == 1U ? 0U : c;
    for (std::uint32_t raw = 0; raw < table_size; ++raw) {
      const std::size_t index = (static_cast<std::size_t>(c) * table_size) + raw;
      destination.values.at(index) =
        next.values.at((static_cast<std::size_t>(next_table) * table_size) + destination.values.at(index));
    }
  }
}

template <typename T>
[[nodiscard]] auto apply_lut_typed(Backend& backend,
                                   GpuImage& image,
                                   const std::span<const T> lut,
                                   const std::uint32_t table_size,
                                   const bool per_channel) -> Result<void> {
  auto lut_buffer = upload_typed(backend, lut);
  if (!lut_buffer) {
    return std::unexpected(lut_buffer.error());
  }
  const LutParams params{
    .width = image.width,
    .height = image.height,
    .channels = channels(image.format),
    .table_size = table_size,
    .per_channel = per_channel ? 1U : 0U,
  };
  const Kernel kernel = std::is_same_v<T, std::uint8_t> ? Kernel::lut8 : Kernel::lut16;
  if (auto result = dispatch_kernel(backend,
                                    kernel,
                                    static_cast<std::uint64_t>(image.width) * image.height,
                                    params,
                                    {image.storage.get(), image.storage.get(), lut_buffer->get()});
      !result) {
    return result;
  }
  return {};
}

template <typename T>
[[nodiscard]] auto apply_host_lut(Backend& backend, GpuImage& image, const HostLut<T>& lut) -> Result<void> {
  return apply_lut_typed(
    backend, image, std::span<const T>(lut.values), lut.table_size, lut.table_count > 1U);
}

template <typename Formula>
[[nodiscard]] auto
apply_unit_lut(Backend& backend, GpuImage& image, const std::uint32_t table_count, const Formula& formula)
  -> Result<void> {
  if (is_16_format(image.format)) {
    return apply_host_lut(backend, image, build_unit_lut<std::uint16_t>(table_count, formula));
  }
  return apply_host_lut(backend, image, build_unit_lut<std::uint8_t>(table_count, formula));
}

[[nodiscard]] auto
apply_shading_stage(Backend& backend, const GpuImage& image, const ShadingMap& shading, const double strength)
  -> Result<void> {
  const std::uint32_t channel_count = channels(image.format);
  const std::size_t row_samples = static_cast<std::size_t>(image.width) * channel_count;
  std::vector<float> dark(row_samples);
  std::vector<float> gain(row_samples);
  for (std::uint32_t x = 0; x < image.width; ++x) {
    const std::uint64_t mapped = static_cast<std::uint64_t>(x) * shading.width / image.width;
    const auto map_x = static_cast<std::uint32_t>(
      std::min<std::uint64_t>(mapped, static_cast<std::uint64_t>(shading.width - 1U)));
    const std::size_t row_base = static_cast<std::size_t>(x) * channel_count;
    const std::size_t map_base = static_cast<std::size_t>(map_x) * channel_count;
    for (std::uint32_t c = 0; c < channel_count; ++c) {
      dark.at(row_base + c) = static_cast<float>(shading.dark.at(map_base + c));
      gain.at(row_base + c) = static_cast<float>(shading.gain.at(map_base + c));
    }
  }
  auto dark_buffer = upload_typed(backend, std::span<const float>(dark));
  auto gain_buffer = upload_typed(backend, std::span<const float>(gain));
  if (!dark_buffer) {
    return std::unexpected(dark_buffer.error());
  }
  if (!gain_buffer) {
    return std::unexpected(gain_buffer.error());
  }
  const ShadingParams params{
    .width = image.width,
    .height = image.height,
    .channels = channel_count,
    .strength = static_cast<float>(strength),
  };
  const Kernel kernel = is_16_format(image.format) ? Kernel::shading16 : Kernel::shading8;
  if (auto result =
        dispatch_kernel(backend,
                        kernel,
                        static_cast<std::uint64_t>(image.width) * image.height,
                        params,
                        {image.storage.get(), image.storage.get(), dark_buffer->get(), gain_buffer->get()});
      !result) {
    return result;
  }
  return {};
}

[[nodiscard]] auto apply_background_normalization_stage(Backend& backend,
                                                        GpuImage& image,
                                                        const BackgroundNormalizationOptions& options)
  -> Result<void> {
  if (!options.enabled || options.strength == 0.0 || image.format == PixelFormat::binary1) {
    return {};
  }
  const std::uint32_t tile_size = detail::background_tile_size(image.width, image.height, options.scale);
  const std::uint32_t tile_columns = detail::ceil_div_u32(image.width, tile_size);
  const std::uint32_t tile_rows = detail::ceil_div_u32(image.height, tile_size);
  const auto tile_count_64 = static_cast<std::uint64_t>(tile_columns) * tile_rows;
  if (tile_count_64 > kMaxGpuTileCount) {
    return std::unexpected(make_size_error(SCANNER_STATUS_NOT_SUPPORTED,
                                           SCANNER_DIAGNOSTIC_GPU_DISPATCH_LIMITS_EXCEEDED,
                                           kMaxGpuTileCount,
                                           tile_count_64));
  }
  const auto tile_count = static_cast<std::uint32_t>(tile_count_64);
  const std::size_t tile_bytes = static_cast<std::size_t>(tile_count) * 4U * sizeof(float);
  auto tile_map = backend.allocate(tile_bytes);
  if (!tile_map) {
    return std::unexpected(tile_map.error());
  }
  auto reference = backend.allocate(4U * sizeof(float));
  if (!reference) {
    return std::unexpected(reference.error());
  }
  auto background = backend.allocate(tile_bytes);
  if (!background) {
    return std::unexpected(background.error());
  }
  std::unique_ptr<Buffer> refined_background;
  if (options.smoothing > 0.0) {
    auto refined = backend.allocate(tile_bytes);
    if (!refined) {
      return std::unexpected(refined.error());
    }
    refined_background = std::move(*refined);
  }
  const std::uint64_t pixel_count = static_cast<std::uint64_t>(image.width) * image.height;
  auto seeds = backend.allocate(pixel_count);
  if (!seeds) {
    return std::unexpected(seeds.error());
  }
  auto destination = allocate_gpu_image(backend, image.width, image.height, image.format);
  if (!destination) {
    return std::unexpected(destination.error());
  }

  const BackgroundTileParams tile_params{
    .width = image.width,
    .height = image.height,
    .channels = channels(image.format),
    .tile_size = tile_size,
    .tile_columns = tile_columns,
    .tile_rows = tile_rows,
  };
  const Kernel tile_kernel =
    is_16_format(image.format) ? Kernel::background_tiles16 : Kernel::background_tiles8;
  if (auto result = dispatch_kernel(
        backend, tile_kernel, tile_count, tile_params, {image.storage.get(), tile_map->get()});
      !result) {
    return result;
  }

  const BackgroundReferenceParams reference_params{.tile_count = tile_count};
  if (auto result = dispatch_kernel(
        backend, Kernel::background_reference, 1, reference_params, {tile_map->get(), reference->get()});
      !result) {
    return result;
  }

  const BackgroundSmoothParams smooth_params{
    .tile_columns = tile_columns,
    .tile_rows = tile_rows,
    .luma_ratio = detail::background_luma_ratio(static_cast<float>(options.color_tolerance)),
    .chroma_limit = detail::background_chroma_limit(static_cast<float>(options.color_tolerance)),
    .sample_weight_floor = detail::kBackgroundSampleWeightFloor,
    .fill_confidence = detail::kBackgroundRefineFillConfidence,
  };
  if (auto result = dispatch_kernel(backend,
                                    Kernel::background_smooth,
                                    tile_count,
                                    smooth_params,
                                    {tile_map->get(), reference->get(), background->get()});
      !result) {
    return result;
  }
  if (refined_background) {
    const BackgroundRefineParams refine_params{
      .tile_columns = tile_columns,
      .tile_rows = tile_rows,
      .strength = static_cast<float>(options.smoothing),
      .color_sigma = detail::background_refine_color_sigma(static_cast<float>(options.smoothing)),
    };
    if (auto result = dispatch_kernel(backend,
                                      Kernel::background_refine,
                                      tile_count,
                                      refine_params,
                                      {background->get(), refined_background.get()});
        !result) {
      return result;
    }
  }
  Buffer* active_background = refined_background ? refined_background.get() : background->get();
  const auto ink_protection = static_cast<float>(options.ink_protection);
  const BackgroundSeedParams seed_params{
    .width = image.width,
    .height = image.height,
    .channels = channels(image.format),
    .tile_columns = tile_columns,
    .tile_rows = tile_rows,
    .target = kBackgroundNormalizationTarget,
    .seed_threshold = detail::background_strong_seed_density(ink_protection),
  };
  const Kernel seed_kernel =
    is_16_format(image.format) ? Kernel::background_seed16 : Kernel::background_seed8;
  if (auto result = dispatch_kernel(backend,
                                    seed_kernel,
                                    pixel_count,
                                    seed_params,
                                    {image.storage.get(), active_background, seeds->get()});
      !result) {
    return result;
  }
  const BackgroundApplyParams apply_params{
    .width = image.width,
    .height = image.height,
    .channels = channels(image.format),
    .tile_columns = tile_columns,
    .tile_rows = tile_rows,
    .strength = static_cast<float>(options.strength),
    .target = kBackgroundNormalizationTarget,
    .near_density_low = detail::background_near_density_low(ink_protection),
    .near_density_high = detail::background_near_density_high(ink_protection),
    .far_density_low = detail::background_far_density_low(ink_protection),
    .far_density_high = detail::background_far_density_high(ink_protection),
  };
  const Kernel apply_kernel =
    is_16_format(image.format) ? Kernel::background_apply16 : Kernel::background_apply8;
  if (auto result =
        dispatch_kernel(backend,
                        apply_kernel,
                        pixel_count,
                        apply_params,
                        {image.storage.get(), destination->storage.get(), active_background, seeds->get()});
      !result) {
    return result;
  }
  image = std::move(*destination);
  return {};
}

[[nodiscard]] auto apply_geometry_stage(Backend& backend,
                                        GpuImage& image,
                                        const GeometryOptions& geometry,
                                        const ImageSize output_size) -> Result<void> {
  const auto x0 = std::clamp<std::int64_t>(
    static_cast<std::int64_t>(std::llround(geometry.crop.left * static_cast<double>(image.width))),
    std::int64_t{0},
    static_cast<std::int64_t>(image.width) - 1);
  const auto y0 = std::clamp<std::int64_t>(
    static_cast<std::int64_t>(std::llround(geometry.crop.top * static_cast<double>(image.height))),
    std::int64_t{0},
    static_cast<std::int64_t>(image.height) - 1);
  const auto x1 = std::clamp<std::int64_t>(
    static_cast<std::int64_t>(
      std::llround((geometry.crop.left + geometry.crop.width) * static_cast<double>(image.width))),
    x0 + 1,
    static_cast<std::int64_t>(image.width));
  const auto y1 = std::clamp<std::int64_t>(
    static_cast<std::int64_t>(
      std::llround((geometry.crop.top + geometry.crop.height) * static_cast<double>(image.height))),
    y0 + 1,
    static_cast<std::int64_t>(image.height));
  const auto cropped_width = static_cast<std::uint32_t>(x1 - x0);
  const auto cropped_height = static_cast<std::uint32_t>(y1 - y0);

  if (const bool resize = geometry.output_width != 0 || geometry.output_height != 0; !resize) {
    if (x0 == 0 && y0 == 0 && cropped_width == image.width && cropped_height == image.height) {
      return {};
    }
    auto destination = allocate_gpu_image(backend, cropped_width, cropped_height, image.format);
    if (!destination) {
      return std::unexpected(destination.error());
    }
    const CropParams params{
      .full_width = image.width,
      .full_height = image.height,
      .crop_x = static_cast<std::uint32_t>(x0),
      .crop_y = static_cast<std::uint32_t>(y0),
      .dst_width = cropped_width,
      .dst_height = cropped_height,
      .channels = channels(image.format),
    };
    const Kernel kernel = is_16_format(image.format) ? Kernel::crop16 : Kernel::crop8;
    if (auto result = dispatch_kernel(backend,
                                      kernel,
                                      static_cast<std::uint64_t>(cropped_width) * cropped_height,
                                      params,
                                      {image.storage.get(), destination->storage.get()});
        !result) {
      return result;
    }
    image = std::move(*destination);
    return {};
  }

  std::uint32_t content_width = cropped_width;
  std::uint32_t content_height = cropped_height;
  std::uint32_t offset_x = 0;
  std::uint32_t offset_y = 0;
  double visible_width = cropped_width;
  double visible_height = cropped_height;
  double origin_x = 0.0;
  double origin_y = 0.0;
  if (geometry.scale_mode == ScaleMode::fit) {
    const double scale =
      std::min(static_cast<double>(output_size.width) / static_cast<double>(cropped_width),
               static_cast<double>(output_size.height) / static_cast<double>(cropped_height));
    content_width = std::clamp<std::uint32_t>(
      static_cast<std::uint32_t>(std::max(1L, std::lround(cropped_width * scale))), 1U, output_size.width);
    content_height = std::clamp<std::uint32_t>(
      static_cast<std::uint32_t>(std::max(1L, std::lround(cropped_height * scale))), 1U, output_size.height);
    offset_x = (output_size.width - content_width) / 2U;
    offset_y = (output_size.height - content_height) / 2U;
  } else if (geometry.scale_mode == ScaleMode::fill) {
    const double source_aspect = static_cast<double>(cropped_width) / static_cast<double>(cropped_height);
    const double output_aspect =
      static_cast<double>(output_size.width) / static_cast<double>(output_size.height);
    if (source_aspect > output_aspect) {
      visible_width = static_cast<double>(cropped_height) * output_aspect;
    } else {
      visible_height = static_cast<double>(cropped_width) / output_aspect;
    }
    origin_x = (static_cast<double>(cropped_width) - visible_width) * detail::kHalf;
    origin_y = (static_cast<double>(cropped_height) - visible_height) * detail::kHalf;
  }

  auto destination = allocate_gpu_image(backend, output_size.width, output_size.height, image.format);
  if (!destination) {
    return std::unexpected(destination.error());
  }
  const ResizeParams params{
    .full_width = image.width,
    .full_height = image.height,
    .source_width = cropped_width,
    .source_height = cropped_height,
    .crop_x = static_cast<std::uint32_t>(x0),
    .crop_y = static_cast<std::uint32_t>(y0),
    .output_width = output_size.width,
    .output_height = output_size.height,
    .channels = channels(image.format),
    .scale_mode = std::to_underlying(geometry.scale_mode),
    .content_width = content_width,
    .content_height = content_height,
    .offset_x = offset_x,
    .offset_y = offset_y,
    .visible_width = static_cast<float>(visible_width),
    .visible_height = static_cast<float>(visible_height),
    .origin_x = static_cast<float>(origin_x),
    .origin_y = static_cast<float>(origin_y),
  };
  const Kernel kernel = is_16_format(image.format) ? Kernel::resize16 : Kernel::resize8;
  if (auto result = dispatch_kernel(backend,
                                    kernel,
                                    static_cast<std::uint64_t>(output_size.width) * output_size.height,
                                    params,
                                    {image.storage.get(), destination->storage.get()});
      !result) {
    return result;
  }
  image = std::move(*destination);
  return {};
}

[[nodiscard]] auto
apply_color_matrix_stage(Backend& backend, const GpuImage& image, const ColorMatrix& matrix) -> Result<void> {
  const auto& [c00, c01, c02, c10, c11, c12, c20, c21, c22] = matrix.coefficients;
  const ColorMatrixParams params{
    .width = image.width,
    .height = image.height,
    .c00 = static_cast<float>(c00),
    .c01 = static_cast<float>(c01),
    .c02 = static_cast<float>(c02),
    .c10 = static_cast<float>(c10),
    .c11 = static_cast<float>(c11),
    .c12 = static_cast<float>(c12),
    .c20 = static_cast<float>(c20),
    .c21 = static_cast<float>(c21),
    .c22 = static_cast<float>(c22),
  };
  const Kernel kernel = is_16_format(image.format) ? Kernel::color_matrix16 : Kernel::color_matrix8;
  if (auto result = dispatch_kernel(backend,
                                    kernel,
                                    static_cast<std::uint64_t>(image.width) * image.height,
                                    params,
                                    {image.storage.get(), image.storage.get()});
      !result) {
    return result;
  }
  return {};
}

[[nodiscard]] auto apply_color_adjustments_stage(Backend& backend,
                                                 const GpuImage& image,
                                                 const ColorAdjustments& adjustments) -> Result<void> {
  const auto& [balance_r, balance_g, balance_b] = adjustments.color_balance;
  const ColorAdjustmentParams params{
    .width = image.width,
    .height = image.height,
    .channels = channels(image.format),
    .brightness = static_cast<float>(adjustments.brightness),
    .contrast = static_cast<float>(adjustments.contrast),
    .saturation = static_cast<float>(adjustments.saturation),
    .balance_r = static_cast<float>(balance_r),
    .balance_g = static_cast<float>(balance_g),
    .balance_b = static_cast<float>(balance_b),
  };
  const Kernel kernel = is_16_format(image.format) ? Kernel::color_adjustments16 : Kernel::color_adjustments8;
  if (auto result = dispatch_kernel(backend,
                                    kernel,
                                    static_cast<std::uint64_t>(image.width) * image.height,
                                    params,
                                    {image.storage.get(), image.storage.get()});
      !result) {
    return result;
  }
  return {};
}

struct SamplePlan {
  std::uint32_t step{1U};
  std::uint32_t count{0U};
};

[[nodiscard]] auto sample_plan(const std::uint64_t total_pixels) -> Result<SamplePlan> {
  if (total_pixels == 0) {
    return SamplePlan{};
  }
  const std::uint64_t step = std::max<std::uint64_t>(1U, total_pixels / 65536U);
  const std::uint64_t count = (total_pixels + step - 1U) / step;
  if (step > std::numeric_limits<std::uint32_t>::max() || count > std::numeric_limits<std::uint32_t>::max() ||
      total_pixels > std::numeric_limits<std::uint32_t>::max()) {
    return std::unexpected(make_size_error(SCANNER_STATUS_NOT_SUPPORTED,
                                           SCANNER_DIAGNOSTIC_GPU_IMAGE_TOO_LARGE_FOR_SAMPLING,
                                           std::numeric_limits<std::uint32_t>::max(),
                                           total_pixels));
  }
  return SamplePlan{
    .step = static_cast<std::uint32_t>(step),
    .count = static_cast<std::uint32_t>(count),
  };
}

[[nodiscard]] auto sample_raw_image(Backend& backend, const GpuImage& image, const SamplePlan plan)
  -> Result<std::vector<RawSample>> {
  auto sample_buffer = backend.allocate(static_cast<std::size_t>(plan.count) * sizeof(RawSample));
  if (!sample_buffer) {
    return std::unexpected(sample_buffer.error());
  }
  const SampleParams params{
    .width = image.width,
    .height = image.height,
    .channels = channels(image.format),
    .step = plan.step,
  };
  const Kernel kernel = is_16_format(image.format) ? Kernel::sample16 : Kernel::sample8;
  if (auto result =
        dispatch_kernel(backend, kernel, plan.count, params, {image.storage.get(), sample_buffer->get()});
      !result) {
    return std::unexpected(result.error());
  }
  std::vector<RawSample> samples(plan.count);
  if (!samples.empty()) {
    if (auto read = backend.read(**sample_buffer, typed_writable_bytes(std::span(samples))); !read) {
      return std::unexpected(read.error());
    }
  }
  return samples;
}

[[nodiscard]] auto sample_luma(const RawSample& sample, const PixelFormat format) -> double {
  const double maximum = is_16_format(format) ? 65535.0 : 255.0;
  const double r = static_cast<double>(sample.r) / maximum;
  if (!is_rgb_format(format)) {
    return r;
  }
  const double g = static_cast<double>(sample.g) / maximum;
  const double b = static_cast<double>(sample.b) / maximum;
  return (detail::kRec709LumaRed * r) + (detail::kRec709LumaGreen * g) + (detail::kRec709LumaBlue * b);
}

template <typename T>
[[nodiscard]] auto build_auto_exposure_lut(const PixelFormat format,
                                           const std::span<const RawSample> samples,
                                           const double strength) -> std::optional<HostLut<T>> {
  if (samples.size() < 2U) {
    return std::nullopt;
  }
  std::vector<double> lumas;
  lumas.reserve(samples.size());
  for (const auto& sample : samples) {
    lumas.push_back(sample_luma(sample, format));
  }
  std::ranges::sort(lumas);
  const std::size_t low_index = lumas.size() / 100U;
  const double low = lumas.at(low_index);
  const double high = lumas.at(lumas.size() - 1U - low_index);
  if (!(high - low > detail::kAutoExposureMinRange)) {
    return std::nullopt;
  }
  const double scale = 1.0 / (high - low);
  return build_unit_lut<T>(1U,
                           [low, scale, strength](std::uint32_t, std::uint32_t, const double unit) -> double {
                             const double stretched = std::clamp((unit - low) * scale, 0.0, 1.0);
                             return unit + (strength * (stretched - unit));
                           });
}

template <typename T>
[[nodiscard]] auto build_backlight_lut(const PixelFormat format,
                                       const std::span<const RawSample> samples,
                                       const double strength) -> std::optional<HostLut<T>> {
  if (samples.empty()) {
    return std::nullopt;
  }
  double sum = 0.0;
  for (const auto& sample : samples) {
    sum += sample_luma(sample, format);
  }
  const double mean = sum / static_cast<double>(samples.size());
  if (!(mean > 0.0) || mean >= detail::kBacklightCorrectionMeanLimit) {
    return std::nullopt;
  }
  const double exponent =
    std::clamp(std::log(detail::kBacklightCorrectionMeanLimit) / std::log(mean), 0.35, 1.0);
  return build_unit_lut<T>(1U,
                           [exponent, strength](std::uint32_t, std::uint32_t, const double unit) -> double {
                             const double corrected = std::pow(std::max(unit, 1.0e-6), exponent);
                             return unit + (strength * (corrected - unit));
                           });
}

template <typename T>
[[nodiscard]] auto build_color_restoration_lut(const PixelFormat format,
                                               const std::span<const RawSample> samples,
                                               const double strength) -> std::optional<HostLut<T>> {
  if (strength == 0.0 || !is_rgb_format(format)) {
    return std::nullopt;
  }
  const double maximum = is_16_format(format) ? 65535.0 : 255.0;
  std::array<double, 3> sums{};
  std::size_t count = 0;
  for (const auto& sample : samples) {
    const double r = static_cast<double>(sample.r) / maximum;
    const double g = static_cast<double>(sample.g) / maximum;
    const double b = static_cast<double>(sample.b) / maximum;
    if (const double luma =
          (detail::kRec709LumaRed * r) + (detail::kRec709LumaGreen * g) + (detail::kRec709LumaBlue * b);
        luma > detail::kColorRestorationLumaThreshold) {
      std::get<0>(sums) += r;
      std::get<1>(sums) += g;
      std::get<2>(sums) += b;
      ++count;
    }
  }
  if (count == 0) {
    return std::nullopt;
  }
  const double target =
    (std::get<0>(sums) + std::get<1>(sums) + std::get<2>(sums)) / (3.0 * static_cast<double>(count));
  std::array<double, 3> gains{};
  for (std::size_t c = 0; c < gains.size(); ++c) {
    const double mean = sums.at(c) / static_cast<double>(count);
    gains.at(c) =
      mean > detail::kUnitValueFloor
        ? std::clamp(target / mean, detail::kColorRestorationGainMin, detail::kColorRestorationGainMax)
        : 1.0;
  }
  return build_unit_lut<T>(
    3U, [gains, strength](const std::uint32_t c, std::uint32_t, const double unit) -> double {
      const double gain = gains.at(c);
      return std::clamp(unit * (1.0 + (strength * (gain - 1.0))), 0.0, 1.0);
    });
}

template <typename T>
void apply_lut_to_samples(std::vector<RawSample>& samples, const HostLut<T>& lut, const bool rgb) {
  const std::size_t table_size = lut.table_size;
  for (auto& sample : samples) {
    if (lut.table_count == 3U) {
      sample.r = static_cast<std::uint32_t>(lut.values.at(sample.r));
      sample.g = static_cast<std::uint32_t>(lut.values.at(table_size + sample.g));
      sample.b = static_cast<std::uint32_t>(lut.values.at((2U * table_size) + sample.b));
    } else {
      const auto mapped_r = static_cast<std::uint32_t>(lut.values.at(sample.r));
      if (rgb) {
        sample.g = static_cast<std::uint32_t>(lut.values.at(sample.g));
        sample.b = static_cast<std::uint32_t>(lut.values.at(sample.b));
      }
      sample.r = mapped_r;
    }
  }
}

template <typename T>
[[nodiscard]] auto apply_adaptive_lut_chain_typed(Backend& backend,
                                                  GpuImage& image,
                                                  const EnhancementOptions& enhancement) -> Result<void> {
  const bool rgb = is_rgb_format(image.format);
  const bool any_stage = enhancement.auto_exposure != 0.0 || enhancement.backlight_correction != 0.0 ||
                         (rgb && enhancement.color_restoration != 0.0) || enhancement.ade != 0.0;
  if (!any_stage) {
    return {};
  }
  const std::uint64_t total_pixels = static_cast<std::uint64_t>(image.width) * image.height;
  auto plan = sample_plan(total_pixels);
  if (!plan) {
    return std::unexpected(plan.error());
  }
  auto samples_result = sample_raw_image(backend, image, *plan);
  if (!samples_result) {
    return std::unexpected(samples_result.error());
  }
  std::vector<RawSample> samples = std::move(*samples_result);
  HostLut<T> combined = identity_lut<T>();
  bool changed = false;
  const auto append = [&](std::optional<HostLut<T>> stage) -> void {
    if (!stage) {
      return;
    }
    apply_lut_to_samples(samples, *stage, rgb);
    compose_lut(combined, *stage);
    changed = true;
  };
  if (enhancement.auto_exposure != 0.0) {
    append(build_auto_exposure_lut<T>(image.format, samples, enhancement.auto_exposure));
  }
  if (enhancement.backlight_correction != 0.0) {
    append(build_backlight_lut<T>(image.format, samples, enhancement.backlight_correction));
  }
  if (enhancement.color_restoration != 0.0 && rgb) {
    append(build_color_restoration_lut<T>(image.format, samples, enhancement.color_restoration));
  }
  if (enhancement.ade != 0.0) {
    append(build_auto_exposure_lut<T>(image.format, samples, enhancement.ade));
    append(build_color_restoration_lut<T>(image.format, samples, enhancement.ade));
  }
  if (!changed) {
    return {};
  }
  return apply_host_lut(backend, image, combined);
}

[[nodiscard]] auto apply_adaptive_lut_chain(Backend& backend,
                                            GpuImage& image,
                                            const EnhancementOptions& enhancement) -> Result<void> {
  if (is_16_format(image.format)) {
    return apply_adaptive_lut_chain_typed<std::uint16_t>(backend, image, enhancement);
  }
  return apply_adaptive_lut_chain_typed<std::uint8_t>(backend, image, enhancement);
}

[[nodiscard]] auto apply_stencil_stage(Backend& backend,
                                       GpuImage& image,
                                       const Kernel kernel8,
                                       const Kernel kernel16,
                                       const double strength) -> Result<void> {
  if (strength == 0.0) {
    return {};
  }
  auto destination = allocate_gpu_image(backend, image.width, image.height, image.format);
  if (!destination) {
    return std::unexpected(destination.error());
  }
  const StencilParams params{
    .width = image.width,
    .height = image.height,
    .channels = channels(image.format),
    .strength = static_cast<float>(strength),
  };
  const Kernel kernel = is_16_format(image.format) ? kernel16 : kernel8;
  if (auto result = dispatch_kernel(backend,
                                    kernel,
                                    static_cast<std::uint64_t>(image.width) * image.height,
                                    params,
                                    {image.storage.get(), destination->storage.get()});
      !result) {
    return result;
  }
  image = std::move(*destination);
  return {};
}

[[nodiscard]] auto tone_is_identity(const ChannelTone& tone) noexcept -> bool {
  return tone.shadow_input == 0.0 && tone.highlight_input == 1.0 && tone.shadow_output == 0.0 &&
         tone.highlight_output == 1.0 && tone.gamma == 1.0;
}

[[nodiscard]] auto tone_for_channel(const std::array<ChannelTone, 3>& tones,
                                    const bool rgb,
                                    const std::uint32_t channel) noexcept -> const ChannelTone& {
  if (!rgb || channel == 0U) {
    return tones.front();
  }
  return channel == 1U ? std::get<1>(tones) : tones.back();
}

template <typename T>
[[nodiscard]] auto build_gamma_tone_lut(const PixelFormat format, const PipelineOptions& options)
  -> std::optional<HostLut<T>> {
  const bool gamma_active = options.gamma != 1.0;
  const bool tone_active =
    !(tone_is_identity(options.tone.front()) && tone_is_identity(std::get<1>(options.tone)) &&
      tone_is_identity(options.tone.back()));
  if (!gamma_active && !tone_active) {
    return std::nullopt;
  }
  HostLut<T> combined = identity_lut<T>();
  if (gamma_active) {
    const double exponent = 1.0 / options.gamma;
    compose_lut(combined,
                build_unit_lut<T>(1U, [exponent](std::uint32_t, std::uint32_t, const double unit) -> double {
                  return std::pow(unit, exponent);
                }));
  }
  if (tone_active) {
    const bool rgb = is_rgb_format(format);
    const std::uint32_t table_count = rgb ? 3U : 1U;
    compose_lut(
      combined,
      build_unit_lut<T>(
        table_count, [&options, rgb](const std::uint32_t c, std::uint32_t, const double unit) -> double {
          const auto& [shadow_input, highlight_input, shadow_output, highlight_output, gamma] =
            tone_for_channel(options.tone, rgb, c);
          double normalized = (unit - shadow_input) / (highlight_input - shadow_input);
          normalized = std::clamp(normalized, 0.0, 1.0);
          if (gamma != 1.0) {
            normalized = std::pow(normalized, 1.0 / gamma);
          }
          const double output = shadow_output + (normalized * (highlight_output - shadow_output));
          return std::clamp(output, 0.0, 1.0);
        }));
  }
  return combined;
}

[[nodiscard]] auto apply_gamma_tone_stage(Backend& backend, GpuImage& image, const PipelineOptions& options)
  -> Result<void> {
  if (is_16_format(image.format)) {
    const auto lut = build_gamma_tone_lut<std::uint16_t>(image.format, options);
    if (!lut) {
      return {};
    }
    return apply_host_lut(backend, image, *lut);
  }
  const auto lut = build_gamma_tone_lut<std::uint8_t>(image.format, options);
  if (!lut) {
    return {};
  }
  return apply_host_lut(backend, image, *lut);
}

[[nodiscard]] auto apply_color_adjustments_stage_if_needed(Backend& backend,
                                                           const GpuImage& image,
                                                           const ColorAdjustments& adjustments)
  -> Result<void> {
  if (adjustments.brightness == 0.0 && adjustments.contrast == 0.0 && adjustments.saturation == 0.0 &&
      adjustments.color_balance == std::array{0.0, 0.0, 0.0}) {
    return {};
  }
  return apply_color_adjustments_stage(backend, image, adjustments);
}

[[nodiscard]] auto unsharp_horizontal_kernel(const PixelFormat format, const std::size_t kernel_size) noexcept
  -> Kernel {
  const bool sixteen = is_16_format(format);
  if (kernel_size == kUnsharpKernelSizeSeven) {
    return sixteen ? Kernel::unsharp_h_k7_16 : Kernel::unsharp_h_k7_8;
  }
  if (kernel_size == kUnsharpKernelSizeNine) {
    return sixteen ? Kernel::unsharp_h_k9_16 : Kernel::unsharp_h_k9_8;
  }
  return sixteen ? Kernel::unsharp_h16 : Kernel::unsharp_h8;
}

[[nodiscard]] auto unsharp_vertical_kernel(const PixelFormat format, const std::size_t kernel_size) noexcept
  -> Kernel {
  const bool sixteen = is_16_format(format);
  if (kernel_size == kUnsharpKernelSizeSeven) {
    return sixteen ? Kernel::unsharp_v_k7_16 : Kernel::unsharp_v_k7_8;
  }
  if (kernel_size == kUnsharpKernelSizeNine) {
    return sixteen ? Kernel::unsharp_v_k9_16 : Kernel::unsharp_v_k9_8;
  }
  return sixteen ? Kernel::unsharp_v16 : Kernel::unsharp_v8;
}

[[nodiscard]] auto apply_unsharp_stage(Backend& backend, GpuImage& image, const PipelineOptions& options)
  -> Result<void> {
  const double amount = options.unsharp_amount;
  const double radius = options.unsharp_radius;
  if (amount == 0.0) {
    return {};
  }
  const auto half_extent = static_cast<std::size_t>(std::ceil(3.0 * radius));
  const std::size_t kernel_size = (half_extent * 2U) + 1U;
  std::vector<float> kernel(kernel_size);
  std::vector<double> kernel_double(kernel_size);
  const double inverse_two_sigma_squared = 1.0 / (2.0 * radius * radius);
  double kernel_sum = 0.0;
  for (std::size_t i = 0; i < kernel_size; ++i) {
    const auto offset =
      static_cast<double>(static_cast<std::ptrdiff_t>(i) - static_cast<std::ptrdiff_t>(half_extent));
    kernel_double.at(i) = std::exp(-(offset * offset) * inverse_two_sigma_squared);
    kernel_sum += kernel_double.at(i);
  }
  for (std::size_t i = 0; i < kernel_size; ++i) {
    kernel.at(i) = static_cast<float>(kernel_double.at(i) / kernel_sum);
  }
  const auto half_extent_u32 = static_cast<std::uint32_t>(half_extent);
  if (kernel_size > std::numeric_limits<std::uint32_t>::max()) {
    return std::unexpected(make_size_error(SCANNER_STATUS_IMAGE,
                                           SCANNER_DIAGNOSTIC_UNSHARP_KERNEL_TOO_LARGE,
                                           std::numeric_limits<std::uint32_t>::max(),
                                           kernel_size));
  }
  auto kernel_buffer = upload_typed(backend, std::span<const float>(kernel));
  if (!kernel_buffer) {
    return std::unexpected(kernel_buffer.error());
  }
  const std::uint64_t sample_count =
    static_cast<std::uint64_t>(image.width) * image.height * channels(image.format);
  auto horizontal = backend.allocate(sample_count * sizeof(float));
  if (!horizontal) {
    return std::unexpected(horizontal.error());
  }
  const UnsharpHorizontalParams horizontal_params{
    .width = image.width,
    .height = image.height,
    .channels = channels(image.format),
    .half_extent = half_extent_u32,
    .kernel_size = static_cast<std::uint32_t>(kernel_size),
  };
  const Kernel horizontal_kernel = unsharp_horizontal_kernel(image.format, kernel_size);
  if (auto result = dispatch_kernel(backend,
                                    horizontal_kernel,
                                    static_cast<std::uint64_t>(image.width) * image.height,
                                    horizontal_params,
                                    {image.storage.get(), horizontal->get(), kernel_buffer->get()});
      !result) {
    return result;
  }
  auto destination = allocate_gpu_image(backend, image.width, image.height, image.format);
  if (!destination) {
    return std::unexpected(destination.error());
  }
  const UnsharpVerticalParams vertical_params{
    .width = image.width,
    .height = image.height,
    .channels = channels(image.format),
    .half_extent = half_extent_u32,
    .kernel_size = static_cast<std::uint32_t>(kernel_size),
    .amount = static_cast<float>(amount),
  };
  const Kernel vertical_kernel = unsharp_vertical_kernel(image.format, kernel_size);
  if (auto result = dispatch_kernel(
        backend,
        vertical_kernel,
        static_cast<std::uint64_t>(image.width) * image.height,
        vertical_params,
        {image.storage.get(), horizontal->get(), destination->storage.get(), kernel_buffer->get()});
      !result) {
    return result;
  }
  image = std::move(*destination);
  return {};
}

[[nodiscard]] auto apply_grayscale_stage(Backend& backend, GpuImage& image) -> Result<void> {
  if (!is_rgb_format(image.format)) {
    return {};
  }
  const PixelFormat output_format =
    image.format == PixelFormat::rgb16 ? PixelFormat::gray16 : PixelFormat::gray8;
  auto destination = allocate_gpu_image(backend, image.width, image.height, output_format);
  if (!destination) {
    return std::unexpected(destination.error());
  }
  const GrayscaleParams params{.width = image.width, .height = image.height};
  const Kernel kernel = image.format == PixelFormat::rgb16 ? Kernel::grayscale16 : Kernel::grayscale8;
  if (auto result = dispatch_kernel(backend,
                                    kernel,
                                    static_cast<std::uint64_t>(image.width) * image.height,
                                    params,
                                    {image.storage.get(), destination->storage.get()});
      !result) {
    return result;
  }
  image = std::move(*destination);
  return {};
}

[[nodiscard]] auto
apply_binary_ordered_stage(Backend& backend, GpuImage& image, const ProcessingBackend backend_used)
  -> Result<ProcessingResult> {
  const std::uint32_t bytes_per_row = detail::ceil_div_u32(image.width, detail::kBitsPerByte);
  auto destination = allocate_gpu_image(backend, image.width, image.height, PixelFormat::binary1);
  if (!destination) {
    return std::unexpected(destination.error());
  }
  const BinaryParams params{
    .width = image.width,
    .height = image.height,
    .channels = channels(image.format),
    .bytes_per_row = bytes_per_row,
  };
  const Kernel kernel = is_16_format(image.format) ? Kernel::binary16 : Kernel::binary8;
  const std::uint64_t invocation_count = static_cast<std::uint64_t>(bytes_per_row) * image.height;
  if (auto result = dispatch_kernel(
        backend, kernel, invocation_count, params, {image.storage.get(), destination->storage.get()});
      !result) {
    return std::unexpected(result.error());
  }
  image = std::move(*destination);
  auto cpu = download_image(backend, image);
  if (!cpu) {
    return std::unexpected(cpu.error());
  }
  return ProcessingResult{.image = std::move(*cpu), .backend_used = backend_used};
}

[[nodiscard]] auto
apply_binary_fallback_stage(Backend& backend, const GpuImage& image, const ProcessingBackend backend_used)
  -> Result<ProcessingResult> {
  auto cpu = download_image(backend, image);
  if (!cpu) {
    return std::unexpected(cpu.error());
  }
  if (auto result = convert_to_binary(*cpu, false); !result) {
    return std::unexpected(result.error());
  }
  return ProcessingResult{.image = std::move(*cpu), .backend_used = backend_used};
}

[[nodiscard]] auto validate_unit_strength(const double value, const scanner_diagnostic_id diagnostic)
  -> Result<void> {
  if (!std::isfinite(value) || value < 0.0 || value > 1.0) {
    return std::unexpected(
      make_range_error(SCANNER_STATUS_INVALID_ARGUMENT, diagnostic, value, 0.0, 1.0, true));
  }
  return {};
}

[[nodiscard]] auto validate_calibration_request(const Image& image,
                                                const PipelineOptions& options,
                                                const std::uint8_t channel_count) -> Result<void> {
  if (options.dark_levels.has_value() != options.white_levels.has_value()) {
    return std::unexpected(
      make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_DARK_WHITE_LEVELS_PAIR_REQUIRED));
  }
  if (options.dark_levels) {
    if (image.format == PixelFormat::binary1) {
      return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                              SCANNER_DIAGNOSTIC_CALIBRATION_REQUIRES_GRAY_OR_RGB,
                                              image.width,
                                              image.height,
                                              channel_count,
                                              0));
    }
    if (options.dark_levels->size() < channel_count || options.white_levels->size() < channel_count) {
      return std::unexpected(
        make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                        SCANNER_DIAGNOSTIC_CALIBRATION_VECTORS_INCOMPLETE,
                        channel_count,
                        std::min(options.dark_levels->size(), options.white_levels->size())));
    }
    for (std::uint8_t c = 0; c < channel_count; ++c) {
      if (options.white_levels->at(c) <= options.dark_levels->at(c)) {
        return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                                SCANNER_DIAGNOSTIC_CALIBRATION_LEVELS_INVALID,
                                                static_cast<double>(options.white_levels->at(c))));
      }
    }
  }
  if (options.calibration_enabled && options.shading_map) {
    const auto& [width, channels, dark, gain] = *options.shading_map;
    if (image.format == PixelFormat::binary1) {
      return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                              SCANNER_DIAGNOSTIC_CALIBRATION_REQUIRES_GRAY_OR_RGB,
                                              image.width,
                                              image.height,
                                              channel_count,
                                              0));
    }
    if (!std::isfinite(options.calibration_strength) || options.calibration_strength < 0.0 ||
        options.calibration_strength > 1.0) {
      return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                              SCANNER_DIAGNOSTIC_CALIBRATION_STRENGTH_INVALID,
                                              options.calibration_strength,
                                              0.0,
                                              1.0,
                                              true));
    }
    if (width == 0 || channels != channel_count) {
      return std::unexpected(make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                             SCANNER_DIAGNOSTIC_SHADING_DIMENSIONS_MISMATCH,
                                             channel_count,
                                             channels));
    }
    if (const auto expected = static_cast<std::size_t>(width) * channel_count;
        dark.size() != expected || gain.size() != expected) {
      return std::unexpected(make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                             SCANNER_DIAGNOSTIC_SHADING_ARRAYS_MISMATCH,
                                             expected,
                                             dark.size() == expected ? gain.size() : dark.size()));
    }
    if (static_cast<std::uint64_t>(image.width) * width > std::numeric_limits<std::uint32_t>::max()) {
      return std::unexpected(make_size_error(SCANNER_STATUS_NOT_SUPPORTED,
                                             SCANNER_DIAGNOSTIC_GPU_SHADING_COORDINATES_TOO_LARGE,
                                             std::numeric_limits<std::uint32_t>::max(),
                                             static_cast<std::uint64_t>(image.width) * width));
    }
  }
  return {};
}

[[nodiscard]] auto tone_is_valid(const ChannelTone& tone) noexcept -> bool {
  const bool finite = std::isfinite(tone.shadow_input) && std::isfinite(tone.highlight_input) &&
                      std::isfinite(tone.shadow_output) && std::isfinite(tone.highlight_output) &&
                      std::isfinite(tone.gamma);
  const bool input_ordered =
    tone.shadow_input >= 0.0 && tone.highlight_input <= 1.0 && tone.highlight_input > tone.shadow_input;
  const bool output_ordered =
    tone.shadow_output >= 0.0 && tone.highlight_output <= 1.0 && tone.highlight_output > tone.shadow_output;
  return finite && input_ordered && output_ordered && tone.gamma > 0.0;
}

[[nodiscard]] auto color_adjustments_are_valid(const ColorAdjustments& adjustments) noexcept -> bool {
  const auto in_range = [](const double value) noexcept -> bool {
    return std::isfinite(value) && value >= -1.0 && value <= 1.0;
  };
  return in_range(adjustments.brightness) && in_range(adjustments.contrast) &&
         in_range(adjustments.saturation) && std::ranges::all_of(adjustments.color_balance, in_range);
}

[[nodiscard]] auto validate_adjustment_request(const Image& image,
                                               const PipelineOptions& options,
                                               const std::uint8_t channel_count) -> Result<void> {
  if (options.color_matrix && !is_rgb_format(image.format)) {
    return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                            SCANNER_DIAGNOSTIC_COLOR_MATRIX_REQUIRES_RGB,
                                            image.width,
                                            image.height,
                                            channel_count,
                                            0));
  }
  if (!options.icc_profile.empty() && !is_rgb_format(image.format)) {
    return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                            SCANNER_DIAGNOSTIC_ICC_TRANSFORM_REQUIRES_RGB,
                                            image.width,
                                            image.height,
                                            channel_count,
                                            0));
  }
  if (!(options.gamma > 0.0) || !std::isfinite(options.gamma)) {
    return std::unexpected(
      make_range_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_GAMMA_INVALID, options.gamma));
  }
  for (const auto& tone : options.tone) {
    if (!tone_is_valid(tone)) {
      return std::unexpected(
        make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_TONE_LEVELS_INVALID));
    }
  }
  if (!color_adjustments_are_valid(options.color_adjustments)) {
    return std::unexpected(
      make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_COLOR_ADJUSTMENTS_INVALID));
  }
  if (!std::isfinite(options.unsharp_amount) || options.unsharp_amount < 0.0) {
    return std::unexpected(make_range_error(
      SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_UNSHARP_AMOUNT_INVALID, options.unsharp_amount));
  }
  if (!std::isfinite(options.unsharp_radius) || !(options.unsharp_radius > 0.0) ||
      options.unsharp_radius > detail::kUnsharpRadiusMax) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_UNSHARP_RADIUS_INVALID,
                                            options.unsharp_radius,
                                            0.0,
                                            detail::kUnsharpRadiusMax,
                                            true));
  }
  return {};
}

[[nodiscard]] auto validate_enhancement_strengths(const EnhancementOptions& enhancement) -> Result<void> {
  if (auto valid = validate_background_normalization_options(enhancement.background_normalization); !valid) {
    return std::unexpected(valid.error());
  }
  const auto checks = std::array{
    std::pair{enhancement.auto_exposure, SCANNER_DIAGNOSTIC_AUTO_EXPOSURE_STRENGTH_INVALID},
    std::pair{enhancement.backlight_correction, SCANNER_DIAGNOSTIC_BACKLIGHT_CORRECTION_STRENGTH_INVALID},
    std::pair{enhancement.color_restoration, SCANNER_DIAGNOSTIC_COLOR_RESTORATION_STRENGTH_INVALID},
    std::pair{enhancement.ade, SCANNER_DIAGNOSTIC_ADE_STRENGTH_INVALID},
    std::pair{enhancement.descreen, SCANNER_DIAGNOSTIC_DESCREEN_STRENGTH_INVALID},
    std::pair{enhancement.dust_removal, SCANNER_DIAGNOSTIC_DUST_REMOVAL_STRENGTH_INVALID},
    std::pair{enhancement.grain_reduction, SCANNER_DIAGNOSTIC_GRAIN_REDUCTION_STRENGTH_INVALID},
  };
  for (const auto& [value, diagnostic] : checks) {
    if (value == 0.0) {
      continue;
    }
    if (auto valid = validate_unit_strength(value, diagnostic); !valid) {
      return std::unexpected(valid.error());
    }
  }
  return {};
}

[[nodiscard]] auto validate_gpu_request(const Image& image, const PipelineOptions& options)
  -> Result<ImageSize> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (auto input_bytes = image_byte_size(image.width, image.height, image.format); !input_bytes) {
    return std::unexpected(input_bytes.error());
  }
  const auto channel_count = channels(image.format);
  if (auto valid = validate_calibration_request(image, options, channel_count); !valid) {
    return std::unexpected(valid.error());
  }
  auto output_size = pipeline_output_size(image.width, image.height, options.geometry);
  if (!output_size) {
    return std::unexpected(output_size.error());
  }
  if (auto output_bytes = image_byte_size(output_size->width, output_size->height, image.format);
      !output_bytes) {
    return std::unexpected(output_bytes.error());
  }
  if (auto valid = validate_adjustment_request(image, options, channel_count); !valid) {
    return std::unexpected(valid.error());
  }
  if (auto valid = validate_enhancement_strengths(options.enhancement); !valid) {
    return std::unexpected(valid.error());
  }
  if (output_size->width == 0 || output_size->height == 0) {
    return std::unexpected(make_image_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_GPU_OUTPUT_EMPTY,
                                            output_size->width,
                                            output_size->height,
                                            0,
                                            0));
  }
  return output_size;
}

[[nodiscard]] auto apply_gpu_calibration_stages(Backend& backend,
                                                GpuImage& current,
                                                const PipelineOptions& options) -> Result<void> {
  if (options.dark_levels && options.white_levels) {
    const auto& dark = *options.dark_levels;
    const auto& white = *options.white_levels;
    const std::uint32_t channel_count = channels(current.format);
    if (auto result = apply_unit_lut(backend,
                                     current,
                                     channel_count,
                                     // The LUT builder fixes channel before source value and normalized
                                     // sample. NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
                                     [&](const std::uint32_t c, const std::uint32_t raw, double) -> double {
                                       const auto dark_value = static_cast<double>(dark.at(c));
                                       const auto white_value = static_cast<double>(white.at(c));
                                       const double range = white_value - dark_value;
                                       return (static_cast<double>(raw) - dark_value) / range;
                                     });
        !result) {
      return std::unexpected(result.error());
    }
  }
  if (options.calibration_enabled && options.shading_map && options.calibration_strength != 0.0) {
    if (auto result =
          apply_shading_stage(backend, current, *options.shading_map, options.calibration_strength);
        !result) {
      return std::unexpected(result.error());
    }
  }
  return {};
}

[[nodiscard]] auto apply_gpu_color_management_stages(Backend& backend,
                                                     GpuImage& current,
                                                     const PipelineOptions& options,
                                                     const ImageSize output_size) -> Result<void> {
  if (auto result = apply_geometry_stage(backend, current, options.geometry, output_size); !result) {
    return std::unexpected(result.error());
  }
  if (options.color_matrix) {
    if (auto result = apply_color_matrix_stage(backend, current, *options.color_matrix); !result) {
      return std::unexpected(result.error());
    }
  }
  if (!options.icc_profile.empty()) {
    auto cpu = download_image(backend, current);
    if (!cpu) {
      return std::unexpected(cpu.error());
    }
    if (auto result = apply_icc_profile(*cpu, options.icc_profile, options.icc_rendering_intent); !result) {
      return std::unexpected(result.error());
    }
    auto uploaded = upload_image(backend, *cpu);
    if (!uploaded) {
      return std::unexpected(uploaded.error());
    }
    current = std::move(*uploaded);
  }
  return {};
}

[[nodiscard]] auto apply_gpu_enhancement_stages(Backend& backend,
                                                GpuImage& current,
                                                const PipelineOptions& options) -> Result<void> {
  if (auto result =
        apply_background_normalization_stage(backend, current, options.enhancement.background_normalization);
      !result) {
    return std::unexpected(result.error());
  }
  if (auto result = apply_adaptive_lut_chain(backend, current, options.enhancement); !result) {
    return std::unexpected(result.error());
  }
  if (options.enhancement.descreen != 0.0) {
    if (auto result = apply_stencil_stage(
          backend, current, Kernel::descreen8, Kernel::descreen16, options.enhancement.descreen);
        !result) {
      return std::unexpected(result.error());
    }
  }
  if (options.enhancement.dust_removal != 0.0) {
    if (auto result = apply_stencil_stage(
          backend, current, Kernel::dust8, Kernel::dust16, options.enhancement.dust_removal);
        !result) {
      return std::unexpected(result.error());
    }
  }
  if (options.enhancement.grain_reduction != 0.0) {
    if (auto result = apply_stencil_stage(
          backend, current, Kernel::grain8, Kernel::grain16, options.enhancement.grain_reduction);
        !result) {
      return std::unexpected(result.error());
    }
  }
  return {};
}

[[nodiscard]] auto
apply_gpu_output_stages(Backend& backend, GpuImage& current, const PipelineOptions& options) -> Result<void> {
  if (auto result = apply_gamma_tone_stage(backend, current, options); !result) {
    return std::unexpected(result.error());
  }
  if (auto result = apply_color_adjustments_stage_if_needed(backend, current, options.color_adjustments);
      !result) {
    return std::unexpected(result.error());
  }
  if (auto result = apply_unsharp_stage(backend, current, options); !result) {
    return std::unexpected(result.error());
  }
  if (options.output_color_mode == ColorMode::grayscale) {
    if (auto result = apply_grayscale_stage(backend, current); !result) {
      return std::unexpected(result.error());
    }
  }
  return {};
}

[[nodiscard]] auto run_gpu_pipeline(Backend& backend,
                                    Image image,
                                    const PipelineOptions& options,
                                    const ImageSize output_size,
                                    const ProcessingBackend backend_used) -> Result<ProcessingResult> {
  auto current_result = upload_image(backend, image);
  if (!current_result) {
    return std::unexpected(current_result.error());
  }
  GpuImage current = std::move(*current_result);
  image.pixels.clear();
  image.pixels.shrink_to_fit();

  if (auto result = apply_gpu_calibration_stages(backend, current, options); !result) {
    return std::unexpected(result.error());
  }
  if (auto result = apply_gpu_color_management_stages(backend, current, options, output_size); !result) {
    return std::unexpected(result.error());
  }
  if (auto result = apply_gpu_enhancement_stages(backend, current, options); !result) {
    return std::unexpected(result.error());
  }
  if (auto result = apply_gpu_output_stages(backend, current, options); !result) {
    return std::unexpected(result.error());
  }
  if (const bool wants_binary = options.output_color_mode == ColorMode::binary;
      wants_binary && current.format != PixelFormat::binary1) {
    if (options.ordered_dither) {
      return apply_binary_ordered_stage(backend, current, backend_used);
    }
    return apply_binary_fallback_stage(backend, current, backend_used);
  }
  auto cpu = download_image(backend, current);
  if (!cpu) {
    return std::unexpected(cpu.error());
  }
  return ProcessingResult{.image = std::move(*cpu), .backend_used = backend_used};
}

[[nodiscard]] auto run_cpu_pipeline(Image image, const PipelineOptions& options) -> Result<ProcessingResult> {
  auto result = apply_image_pipeline(std::move(image), options);
  if (!result) {
    return std::unexpected(result.error());
  }
  return ProcessingResult{.image = std::move(*result), .backend_used = ProcessingBackend::cpu};
}

} // namespace

auto kernel_entry_name(const Kernel kernel) noexcept -> const char* {
  switch (kernel) {
#define SCANNER_GPU_KERNEL(name, entry)                                                                      \
  case Kernel::name:                                                                                         \
    return #entry;
#include "kernel_manifest.def"

#undef SCANNER_GPU_KERNEL
  case Kernel::count:
    break;
  }
  return "";
}
} // namespace scanner::core::gpu

namespace scanner::core {

namespace {

[[nodiscard]] auto create_requested_backend(const ProcessingBackend backend)
  -> Result<std::unique_ptr<gpu::Backend>> {
  switch (backend) {
#if SCANNER_GPU_SUPPORTS_METAL
  case ProcessingBackend::metal:
#if SCANNER_HAVE_METAL
    return gpu::create_metal_backend();
#else
    return std::unexpected(
      make_error(SCANNER_STATUS_NOT_SUPPORTED, SCANNER_DIAGNOSTIC_GPU_METAL_NOT_COMPILED));
#endif
#endif
#if SCANNER_GPU_SUPPORTS_VULKAN
  case ProcessingBackend::vulkan:
#if SCANNER_HAVE_VULKAN
    return gpu::create_vulkan_backend();
#else
    return std::unexpected(
      make_error(SCANNER_STATUS_NOT_SUPPORTED, SCANNER_DIAGNOSTIC_GPU_VULKAN_NOT_COMPILED));
#endif
#endif
  case ProcessingBackend::automatic:
  case ProcessingBackend::cpu:
    break;
  }
  return std::unexpected(make_error(SCANNER_STATUS_INTERNAL, SCANNER_DIAGNOSTIC_INTERNAL_INVARIANT));
}

// Default selection policy is deliberately separate from platform support and build inclusion.
// The policy file defines the platform preference order; runtime availability determines whether
// an entry can be selected.
[[nodiscard]] auto automatic_accelerated_backend() noexcept -> std::optional<ProcessingBackend> {
  for (const auto backend : kDefaultGpuBackendPreference) {
    if (processing_backend_info(backend).available) {
      return backend;
    }
  }
  return std::nullopt;
}

[[nodiscard]] auto specific_backend_info(const ProcessingBackend backend) noexcept -> ProcessingBackendInfo {
  switch (backend) {
#if SCANNER_GPU_SUPPORTS_METAL
  case ProcessingBackend::metal:
#if SCANNER_HAVE_METAL
    return ProcessingBackendInfo{.compiled = true, .available = gpu::metal_backend_available()};
#else
    return ProcessingBackendInfo{};
#endif
#endif
#if SCANNER_GPU_SUPPORTS_VULKAN
  case ProcessingBackend::vulkan:
#if SCANNER_HAVE_VULKAN
    return ProcessingBackendInfo{.compiled = true, .available = gpu::vulkan_backend_available()};
#else
    return ProcessingBackendInfo{};
#endif
#endif
  case ProcessingBackend::automatic:
  case ProcessingBackend::cpu:
    break;
  }
  return ProcessingBackendInfo{};
}

} // namespace

auto processing_backend_info(const ProcessingBackend backend) noexcept -> ProcessingBackendInfo {
  if (backend == ProcessingBackend::cpu) {
    return ProcessingBackendInfo{.compiled = true, .available = true};
  }
  if (backend != ProcessingBackend::automatic) {
    return specific_backend_info(backend);
  }
  ProcessingBackendInfo result{};
  for (const auto candidate : kSupportedProcessingBackends) {
    if (candidate == ProcessingBackend::automatic || candidate == ProcessingBackend::cpu) {
      continue;
    }
    const auto [compiled, available] = specific_backend_info(candidate);
    result.compiled = result.compiled || compiled;
    result.available = result.available || available;
  }
  return result;
}

auto processing_backend_name(const ProcessingBackend backend) noexcept -> std::string_view {
  switch (backend) {
  case ProcessingBackend::automatic:
    return "auto";
  case ProcessingBackend::cpu:
    return "cpu";
#if SCANNER_GPU_SUPPORTS_METAL
  case ProcessingBackend::metal:
    return "metal";
#endif
#if SCANNER_GPU_SUPPORTS_VULKAN
  case ProcessingBackend::vulkan:
    return "vulkan";
#endif
  }
  return "unknown";
}

auto apply_image_pipeline_with_backend(Image image,
                                       const PipelineOptions& options,
                                       const ProcessingBackend requested) -> Result<ProcessingResult> {
  if (!is_supported_processing_backend(requested)) {
    return std::unexpected(make_allowed_values_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                                     SCANNER_DIAGNOSTIC_UNKNOWN_PROCESSING_BACKEND,
                                                     static_cast<std::int64_t>(std::to_underlying(requested)),
                                                     supported_processing_backend_ids()));
  }
  if (requested == ProcessingBackend::cpu) {
    return gpu::run_cpu_pipeline(std::move(image), options);
  }

  std::optional<ProcessingBackend> selected;
  if (requested == ProcessingBackend::automatic) {
    selected = automatic_accelerated_backend();
    if (!selected.has_value()) {
      return gpu::run_cpu_pipeline(std::move(image), options);
    }
  } else {
    if (const auto [compiled, available] = processing_backend_info(requested); !compiled || !available) {
      if (auto unavailable = create_requested_backend(requested); !unavailable) {
        return std::unexpected(unavailable.error());
      }
    }
    selected = requested;
  }

  if (image.format == PixelFormat::binary1) {
    if (requested == ProcessingBackend::automatic) {
      return gpu::run_cpu_pipeline(std::move(image), options);
    }
    return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                            SCANNER_DIAGNOSTIC_GPU_BINARY_INPUT_UNSUPPORTED,
                                            image.width,
                                            image.height,
                                            1,
                                            1));
  }

  auto validation = gpu::validate_gpu_request(image, options);
  if (!validation) {
    if (requested == ProcessingBackend::automatic &&
        validation.error().status == SCANNER_STATUS_NOT_SUPPORTED) {
      return gpu::run_cpu_pipeline(std::move(image), options);
    }
    return std::unexpected(validation.error());
  }

  auto backend_result = create_requested_backend(*selected);
  if (!backend_result) {
    return std::unexpected(backend_result.error());
  }

  auto result = gpu::run_gpu_pipeline(**backend_result, std::move(image), options, *validation, *selected);
  if (!result) {
    return std::unexpected(result.error());
  }
  return result;
}

} // namespace scanner::core
