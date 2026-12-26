#include "scanner/core/image_pipeline.hpp"
#include "scanner/core/detail/background_normalization.hpp"
#include "scanner/core/detail/image_math.hpp"
#include "scanner/core/detail/numeric.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/image.hpp"
#include "scanner/core/scan_options.hpp"
#include "scanner/core/types.hpp"
#include "scanner/scanner_diagnostics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <iterator>
#include <lcms2.h>
#include <limits>
#include <span>
#include <utility>
#include <vector>

namespace scanner::core {
namespace {

using Byte = std::byte;

struct PixelPosition {
  std::uint32_t x{};
  std::uint32_t y{};
};

struct GridPosition {
  float x{};
  float y{};
};

using detail::kBackgroundNormalizationMinReference;
using detail::kBackgroundNormalizationTarget;
using detail::kBackgroundRefineFillConfidence;
using detail::kGrainReductionRange;

[[nodiscard]] auto u8(const Byte b) noexcept -> std::uint8_t {
  return std::to_integer<std::uint8_t>(b);
}

[[nodiscard]] auto b8(std::uint8_t v) noexcept -> Byte {
  return static_cast<Byte>(v);
}

[[nodiscard]] auto read_u16(const std::span<const Byte> bytes) noexcept -> std::uint16_t {
  return static_cast<std::uint16_t>(
    static_cast<std::uint32_t>(u8(detail::precondition_at(bytes, 0))) |
    (static_cast<std::uint32_t>(u8(detail::precondition_at(bytes, 1))) << detail::kBitsPerByte));
}

void write_u16(const std::span<Byte> bytes, const std::uint16_t value) noexcept {
  detail::precondition_at(bytes, 0) =
    b8(static_cast<std::uint8_t>(static_cast<std::uint32_t>(value) & detail::kByteMask));
  detail::precondition_at(bytes, 1) = b8(static_cast<std::uint8_t>(
    (static_cast<std::uint32_t>(value) >> detail::kBitsPerByte) & detail::kByteMask));
}

[[nodiscard]] auto clamp_u8(const double value) noexcept -> std::uint8_t {
  if (!(value > 0.0)) {
    return 0;
  }
  if (value >= detail::kU8MaxReal) {
    return static_cast<std::uint8_t>(detail::kU8Max);
  }
  return static_cast<std::uint8_t>(std::lround(value));
}

[[nodiscard]] auto clamp_u16(const double value) noexcept -> std::uint16_t {
  if (!(value > 0.0)) {
    return 0;
  }
  if (value >= detail::kU16MaxReal) {
    return static_cast<std::uint16_t>(detail::kU16Max);
  }
  return static_cast<std::uint16_t>(std::lround(value));
}

[[nodiscard]] auto sample_to_unit(const std::span<const Byte> row,
                                  const std::size_t index,
                                  const PixelFormat format) noexcept -> double {
  switch (format) {
  case PixelFormat::gray8:
  case PixelFormat::rgb8:
    return detail::precondition_at(std::span<const double>(detail::kUnitU8Samples),
                                   u8(detail::precondition_at(row, index)));
  case PixelFormat::gray16:
  case PixelFormat::rgb16:
    return static_cast<double>(read_u16(row.subspan(index * detail::kBytesPerU16, detail::kBytesPerU16))) /
           detail::kU16MaxReal;
  case PixelFormat::binary1:
    return 0.0;
  }
  return 0.0;
}

void unit_to_sample(const std::span<Byte> row,
                    const std::size_t index,
                    const PixelFormat format,
                    const double value) noexcept {
  switch (format) {
  case PixelFormat::gray8:
  case PixelFormat::rgb8:
    detail::precondition_at(row, index) = b8(clamp_u8(value * detail::kU8MaxReal));
    break;
  case PixelFormat::gray16:
  case PixelFormat::rgb16: {
    const auto v = clamp_u16(value * detail::kU16MaxReal);
    write_u16(row.subspan(index * detail::kBytesPerU16, detail::kBytesPerU16), v);
    break;
  }
  case PixelFormat::binary1:
    break;
  }
}

using Lut8 = std::array<std::uint8_t, detail::kU8ValueCount>;
using Lut16 = std::vector<std::uint16_t>;

void map_uniform_lut8(Image& image, const Lut8& lut) {
  for (std::uint32_t y = 0; y < image.height; ++y) {
    const auto row = image.row(y);
    for (std::size_t sample = 0; sample < row.size(); ++sample) {
      detail::precondition_at(row, sample) = b8(lut.at(u8(detail::precondition_at(row, sample))));
    }
  }
}

void map_uniform_lut16(Image& image, const Lut16& lut) {
  const std::size_t sample_count = static_cast<std::size_t>(image.width) * channels(image.format);
  for (std::uint32_t y = 0; y < image.height; ++y) {
    const auto row = image.row(y);
    for (std::size_t sample = 0; sample < sample_count; ++sample) {
      const auto bytes = row.subspan(sample * detail::kBytesPerU16, detail::kBytesPerU16);
      write_u16(bytes, lut.at(read_u16(bytes)));
    }
  }
}

void map_channel_lut8(Image& image, const std::array<Lut8, 3>& lut, const std::uint32_t channel_count) {
  for (std::uint32_t y = 0; y < image.height; ++y) {
    const auto row = image.row(y);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const std::size_t base = static_cast<std::size_t>(x) * channel_count;
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        auto& sample = detail::precondition_at(row, base + c);
        sample = b8(lut.at(c).at(u8(sample)));
      }
    }
  }
}

void map_channel_lut16(Image& image, const std::array<Lut16, 3>& lut, const std::uint32_t channel_count) {
  for (std::uint32_t y = 0; y < image.height; ++y) {
    const auto row = image.row(y);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const std::size_t base = static_cast<std::size_t>(x) * channel_count;
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        const auto bytes = row.subspan((base + c) * detail::kBytesPerU16, detail::kBytesPerU16);
        write_u16(bytes, lut.at(c).at(read_u16(bytes)));
      }
    }
  }
}

[[nodiscard]] auto is_rgb(const PixelFormat format) noexcept -> bool {
  return format == PixelFormat::rgb8 || format == PixelFormat::rgb16;
}

[[nodiscard]] auto tone_for_channel(const std::array<ChannelTone, 3>& tones,
                                    const bool rgb,
                                    const std::uint32_t channel) noexcept -> const ChannelTone& {
  if (!rgb || channel == 0U) {
    return tones.front();
  }
  return channel == 1U ? std::get<1>(tones) : tones.back();
}

[[nodiscard]] auto is_16(const PixelFormat format) noexcept -> bool {
  return format == PixelFormat::gray16 || format == PixelFormat::rgb16;
}

[[nodiscard]] auto normalized_sample(const std::span<const Byte> row,
                                     const std::size_t index,
                                     const PixelFormat format) noexcept -> std::uint32_t {
  if (format == PixelFormat::gray8 || format == PixelFormat::rgb8) {
    return u8(detail::precondition_at(row, index));
  }
  return read_u16(row.subspan(index * detail::kBytesPerU16, detail::kBytesPerU16));
}

[[nodiscard]] constexpr auto ordered_dither_threshold(const PixelPosition position) -> double {
  constexpr std::array<std::array<std::uint8_t, 4>, 4> kOrdered{
    {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}},
  };
  const auto row = position.y & detail::kOrderedDitherMask;
  const auto column = position.x & detail::kOrderedDitherMask;
  return (static_cast<double>(kOrdered.at(row).at(column)) + detail::kOrderedDitherOffset) /
         detail::kOrderedDitherLevels;
}

/**
 * @brief Supplies the original three-row neighborhood while a filter overwrites rows in place.
 * @details Two row buffers preserve the previous and current source rows; the next source row is
 * still unmodified until the current output row is written. Memory is O(row bytes), independent
 * of image height.
 */
class RowNeighborhood3 {
public:
  explicit RowNeighborhood3(Image& image)
    : image_(&image), previous_(image.stride()), center_(image.stride()) {}

  void begin(const std::uint32_t y) noexcept {
    const auto source_row = std::as_const(*image_).row(y);
    std::ranges::copy(source_row, center_.begin());
    y_ = y;
  }

  [[nodiscard]] auto center() const noexcept -> std::span<const Byte> { return center_; }

  struct Rows {
    std::array<std::span<const Byte>, 3> spans{};
    std::size_t count{};
  };

  [[nodiscard]] auto rows() const noexcept -> Rows {
    Rows result{};
    if (y_ == 0U) {
      detail::precondition_at(std::span<std::span<const Byte>>(result.spans), 0) = center_;
      if (image_->height > 1U) {
        detail::precondition_at(std::span<std::span<const Byte>>(result.spans), 1) =
          std::as_const(*image_).row(1U);
      }
      result.count = image_->height > 1U ? 2U : 1U;
      return result;
    }
    detail::precondition_at(std::span<std::span<const Byte>>(result.spans), 0) = previous_;
    detail::precondition_at(std::span<std::span<const Byte>>(result.spans), 1) = center_;
    if (y_ + 1U < image_->height) {
      detail::precondition_at(std::span<std::span<const Byte>>(result.spans), 2) =
        std::as_const(*image_).row(y_ + 1U);
      result.count = 3U;
    } else {
      result.count = 2U;
    }
    return result;
  }

  void advance() noexcept { std::swap(previous_, center_); }

private:
  Image* image_;
  std::vector<Byte> previous_;
  std::vector<Byte> center_;
  std::uint32_t y_{};
};

[[nodiscard]] auto median_of_nine_raw(const std::uint32_t p0,
                                      const std::uint32_t p1,
                                      const std::uint32_t p2,
                                      const std::uint32_t p3,
                                      const std::uint32_t p4,
                                      const std::uint32_t p5,
                                      const std::uint32_t p6,
                                      const std::uint32_t p7,
                                      const std::uint32_t p8) noexcept -> std::uint32_t {
  auto v0 = p0;
  auto v1 = p1;
  auto v2 = p2;
  auto v3 = p3;
  auto v4 = p4;
  auto v5 = p5;
  auto v6 = p6;
  auto v7 = p7;
  auto v8 = p8;
  const auto compare_swap = [](std::uint32_t& lhs, std::uint32_t& rhs) noexcept -> void {
    if (lhs > rhs) {
      std::swap(lhs, rhs);
    }
  };
  compare_swap(v1, v2);
  compare_swap(v4, v5);
  compare_swap(v7, v8);
  compare_swap(v0, v1);
  compare_swap(v3, v4);
  compare_swap(v6, v7);
  compare_swap(v1, v2);
  compare_swap(v4, v5);
  compare_swap(v7, v8);
  compare_swap(v0, v3);
  compare_swap(v5, v8);
  compare_swap(v4, v7);
  compare_swap(v3, v6);
  compare_swap(v1, v4);
  compare_swap(v2, v5);
  compare_swap(v4, v7);
  compare_swap(v4, v2);
  compare_swap(v6, v4);
  compare_swap(v4, v2);
  return v4;
}

[[nodiscard]] auto
median_of_raw_window(const std::array<std::uint32_t, detail::kNeighborhoodWindowSize>& window,
                     const std::size_t count) noexcept -> std::uint32_t {
  if (count == window.size()) {
    const auto& [p0, p1, p2, p3, p4, p5, p6, p7, p8] = window;
    return median_of_nine_raw(p0, p1, p2, p3, p4, p5, p6, p7, p8);
  }
  std::array<std::uint32_t, detail::kNeighborhoodWindowSize> sorted{};
  std::copy_n(window.begin(), count, sorted.begin());
  const auto view = std::span(sorted).first(count);
  std::ranges::sort(view);
  return detail::precondition_at(std::span<const std::uint32_t>(sorted), count / 2U);
}

template <PixelFormat Format> [[nodiscard]] constexpr auto median_channel_count() noexcept -> std::uint32_t {
  return Format == PixelFormat::rgb8 || Format == PixelFormat::rgb16 ? 3U : 1U;
}

template <PixelFormat Format>
[[nodiscard]] auto raw_sample_to_unit(const std::uint32_t raw) noexcept -> double {
  if constexpr (Format == PixelFormat::gray8 || Format == PixelFormat::rgb8) {
    return detail::precondition_at(std::span<const double>(detail::kUnitU8Samples), raw);
  } else {
    return static_cast<double>(raw) / detail::kU16MaxReal;
  }
}

template <PixelFormat Format>
[[nodiscard]] auto median_raw_sample(const std::span<const Byte> row, const std::size_t index) noexcept
  -> std::uint32_t {
  if constexpr (Format == PixelFormat::gray8 || Format == PixelFormat::rgb8) {
    return u8(detail::precondition_at(row, index));
  } else {
    return read_u16(row.subspan(index * detail::kBytesPerU16, detail::kBytesPerU16));
  }
}

enum class MedianFilterMode : std::uint8_t { descreen, dust_removal };

struct MedianRawPair {
  std::uint32_t center{};
  std::uint32_t median{};
};

struct MedianBlend {
  double strength{};
  double threshold{};
};

struct PixelCoordinate {
  std::uint32_t x{};
  std::uint32_t channel{};
};

template <PixelFormat Format, MedianFilterMode Mode>
void write_median_result(const std::span<Byte> output_row,
                         const std::size_t index,
                         const MedianRawPair raw,
                         const MedianBlend blend) noexcept {
  const double center = raw_sample_to_unit<Format>(raw.center);
  const double median = raw_sample_to_unit<Format>(raw.median);
  const bool apply_filter = Mode == MedianFilterMode::descreen || std::abs(center - median) > blend.threshold;
  const double output = apply_filter ? center + (blend.strength * (median - center)) : center;
  if constexpr (Format == PixelFormat::gray8 || Format == PixelFormat::rgb8) {
    detail::precondition_at(output_row, index) = b8(clamp_u8(output * detail::kU8MaxReal));
  } else {
    write_u16(output_row.subspan(index * detail::kBytesPerU16, detail::kBytesPerU16),
              clamp_u16(output * detail::kU16MaxReal));
  }
}

template <PixelFormat Format, MedianFilterMode Mode>
void apply_median_window_pixel(const Image& image,
                               const std::span<const Byte> center_row,
                               const std::span<Byte> output_row,
                               const std::array<std::span<const Byte>, 3>& neighbor_spans,
                               const std::size_t neighbor_count,
                               const PixelCoordinate coordinate,
                               const MedianBlend blend) {
  constexpr std::uint32_t channel_count = median_channel_count<Format>();
  const auto source_x0 = coordinate.x == 0U ? 0U : coordinate.x - 1U;
  const auto source_x1 = std::min(image.width - 1U, coordinate.x + 1U);
  std::array<std::uint32_t, detail::kNeighborhoodWindowSize> window{};
  std::size_t window_count = 0;
  for (std::size_t row_index = 0; row_index < neighbor_count; ++row_index) {
    const auto source_row = neighbor_spans.at(row_index);
    for (auto xx = source_x0; xx <= source_x1; ++xx) {
      window.at(window_count++) = median_raw_sample<Format>(
        source_row, (static_cast<std::size_t>(xx) * channel_count) + coordinate.channel);
    }
  }
  const std::size_t index = (static_cast<std::size_t>(coordinate.x) * channel_count) + coordinate.channel;
  const auto center_raw = median_raw_sample<Format>(center_row, index);
  const auto median_raw = median_of_raw_window(window, window_count);
  write_median_result<Format, Mode>(
    output_row, index, MedianRawPair{.center = center_raw, .median = median_raw}, blend);
}

template <PixelFormat Format, MedianFilterMode Mode>
void apply_median_filter_typed(Image& image, const MedianBlend blend) {
  constexpr std::uint32_t channel_count = median_channel_count<Format>();
  RowNeighborhood3 neighborhood(image);
  for (std::uint32_t y = 0; y < image.height; ++y) {
    neighborhood.begin(y);
    const auto output_row = image.row(y);
    const auto center_row = neighborhood.center();
    if (const auto [spans, count] = neighborhood.rows(); count == 3U && image.width >= 3U) {
      const auto row_above = spans.at(0);
      const auto row_middle = spans.at(1);
      const auto row_below = spans.at(2);
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        apply_median_window_pixel<Format, Mode>(
          image, center_row, output_row, spans, count, PixelCoordinate{.x = 0U, .channel = c}, blend);
        apply_median_window_pixel<Format, Mode>(image,
                                                center_row,
                                                output_row,
                                                spans,
                                                count,
                                                PixelCoordinate{.x = image.width - 1U, .channel = c},
                                                blend);
      }
      for (std::uint32_t x = 1; x + 1U < image.width; ++x) {
        const std::size_t left = static_cast<std::size_t>(x - 1U) * channel_count;
        const std::size_t middle = static_cast<std::size_t>(x) * channel_count;
        const std::size_t right = static_cast<std::size_t>(x + 1U) * channel_count;
        for (std::uint32_t c = 0; c < channel_count; ++c) {
          const auto median_raw = median_of_nine_raw(median_raw_sample<Format>(row_above, left + c),
                                                     median_raw_sample<Format>(row_above, middle + c),
                                                     median_raw_sample<Format>(row_above, right + c),
                                                     median_raw_sample<Format>(row_middle, left + c),
                                                     median_raw_sample<Format>(row_middle, middle + c),
                                                     median_raw_sample<Format>(row_middle, right + c),
                                                     median_raw_sample<Format>(row_below, left + c),
                                                     median_raw_sample<Format>(row_below, middle + c),
                                                     median_raw_sample<Format>(row_below, right + c));
          const std::size_t index = middle + c;
          write_median_result<Format, Mode>(
            output_row,
            index,
            MedianRawPair{.center = median_raw_sample<Format>(row_middle, index), .median = median_raw},
            blend);
        }
      }
    } else {
      for (std::uint32_t x = 0; x < image.width; ++x) {
        for (std::uint32_t c = 0; c < channel_count; ++c) {
          apply_median_window_pixel<Format, Mode>(
            image, center_row, output_row, spans, count, PixelCoordinate{.x = x, .channel = c}, blend);
        }
      }
    }
    neighborhood.advance();
  }
}

template <MedianFilterMode Mode> void apply_median_filter(Image& image, const MedianBlend blend) {
  switch (image.format) {
  case PixelFormat::gray8:
    apply_median_filter_typed<PixelFormat::gray8, Mode>(image, blend);
    break;
  case PixelFormat::rgb8:
    apply_median_filter_typed<PixelFormat::rgb8, Mode>(image, blend);
    break;
  case PixelFormat::gray16:
    apply_median_filter_typed<PixelFormat::gray16, Mode>(image, blend);
    break;
  case PixelFormat::rgb16:
    apply_median_filter_typed<PixelFormat::rgb16, Mode>(image, blend);
    break;
  case PixelFormat::binary1:
    break;
  }
}

template <PixelFormat Format>
[[nodiscard]] auto load_unit_sample(const std::span<const Byte> row, const std::size_t index) noexcept
  -> double {
  if constexpr (Format == PixelFormat::gray8 || Format == PixelFormat::rgb8) {
    return raw_sample_to_unit<Format>(u8(detail::precondition_at(row, index)));
  } else {
    return raw_sample_to_unit<Format>(
      read_u16(row.subspan(index * detail::kBytesPerU16, detail::kBytesPerU16)));
  }
}

template <PixelFormat Format>
void store_unit_sample(const std::span<Byte> row, const std::size_t index, const double value) noexcept {
  if constexpr (Format == PixelFormat::gray8 || Format == PixelFormat::rgb8) {
    detail::precondition_at(row, index) = b8(clamp_u8(value * detail::kU8MaxReal));
  } else {
    write_u16(row.subspan(index * detail::kBytesPerU16, detail::kBytesPerU16),
              clamp_u16(value * detail::kU16MaxReal));
  }
}

struct UnsharpParameters {
  double amount{};
  std::size_t half_extent{};
};

constexpr std::size_t kUnsharpKernelRadiusOne = 7U;
constexpr std::size_t kUnsharpKernelRadiusOnePointTwo = 9U;

template <PixelFormat Format, std::size_t FixedKernelSize>
void unsharp_horizontal_blur(const Image& image,
                             const std::uint32_t source_y,
                             const std::span<const double> kernel,
                             const UnsharpParameters parameters,
                             const std::span<double> output) {
  constexpr std::uint32_t channel_count = median_channel_count<Format>();
  const std::size_t width = image.width;
  const std::size_t kernel_size = FixedKernelSize == 0U ? kernel.size() : FixedKernelSize;
  const auto source_row = std::as_const(image).row(source_y);
  for (std::size_t x = 0; x < width; ++x) {
    for (std::size_t c = 0; c < channel_count; ++c) {
      double sum = 0.0;
      if (x >= parameters.half_extent && x + parameters.half_extent < width) {
        const std::size_t source_base = ((x - parameters.half_extent) * channel_count) + c;
        for (std::size_t k = 0; k < kernel_size; ++k) {
          sum += detail::precondition_at(kernel, k) *
                 load_unit_sample<Format>(source_row, source_base + (k * channel_count));
        }
      } else {
        for (std::size_t k = 0; k < kernel_size; ++k) {
          const auto source_x =
            std::clamp<std::ptrdiff_t>(static_cast<std::ptrdiff_t>(x) + static_cast<std::ptrdiff_t>(k) -
                                         static_cast<std::ptrdiff_t>(parameters.half_extent),
                                       0,
                                       static_cast<std::ptrdiff_t>(width) - 1);
          sum +=
            detail::precondition_at(kernel, k) *
            load_unit_sample<Format>(source_row, (static_cast<std::size_t>(source_x) * channel_count) + c);
        }
      }
      detail::precondition_at(output, (x * channel_count) + c) = sum;
    }
  }
}

template <PixelFormat Format, std::size_t FixedKernelSize>
void apply_unsharp_mask_typed(Image& image,
                              const UnsharpParameters parameters,
                              const std::span<const double> kernel) {
  constexpr std::uint32_t channel_count = median_channel_count<Format>();
  constexpr std::size_t kMaxUnsharpKernelSize =
    (static_cast<std::size_t>(detail::kUnsharpRadiusMax) * 6U) + 1U;
  const std::size_t kernel_size = FixedKernelSize == 0U ? kernel.size() : FixedKernelSize;
  const std::size_t width = image.width;
  const std::size_t height = image.height;
  const std::size_t row_samples = width * channel_count;
  std::vector<double> blurred_rows(kernel_size * row_samples);
  const auto blurred_view = std::span<const double>(blurred_rows);

  for (std::size_t i = 0; i < kernel_size; ++i) {
    const auto source_y = std::clamp<std::ptrdiff_t>(static_cast<std::ptrdiff_t>(i) -
                                                       static_cast<std::ptrdiff_t>(parameters.half_extent),
                                                     0,
                                                     static_cast<std::ptrdiff_t>(height) - 1);
    unsharp_horizontal_blur<Format, FixedKernelSize>(
      image,
      static_cast<std::uint32_t>(source_y),
      kernel,
      parameters,
      std::span(blurred_rows).subspan(i * row_samples, row_samples));
  }

  std::array<std::span<const double>, kMaxUnsharpKernelSize> ordered_rows{};
  std::size_t head = 0;
  for (std::uint32_t y = 0; y < image.height; ++y) {
    for (std::size_t k = 0; k < kernel_size; ++k) {
      std::size_t slot = head + k;
      if (slot >= kernel_size) {
        slot -= kernel_size;
      }
      ordered_rows.at(k) = blurred_view.subspan(slot * row_samples, row_samples);
    }
    const auto row = image.row(y);
    const auto source_row = std::as_const(image).row(y);
    for (std::size_t sample = 0; sample < row_samples; ++sample) {
      double blurred = 0.0;
      for (std::size_t k = 0; k < kernel_size; ++k) {
        blurred += detail::precondition_at(kernel, k) * detail::precondition_at(ordered_rows.at(k), sample);
      }
      const double center = load_unit_sample<Format>(source_row, sample);
      store_unit_sample<Format>(
        row, sample, std::clamp(center + (parameters.amount * (center - blurred)), 0.0, 1.0));
    }
    if (y + 1U < image.height) {
      const std::size_t new_slot = head;
      if (++head == kernel_size) {
        head = 0;
      }
      const auto source_y = std::clamp<std::ptrdiff_t>(static_cast<std::ptrdiff_t>(y) + 1 +
                                                         static_cast<std::ptrdiff_t>(parameters.half_extent),
                                                       0,
                                                       static_cast<std::ptrdiff_t>(height) - 1);
      unsharp_horizontal_blur<Format, FixedKernelSize>(
        image,
        static_cast<std::uint32_t>(source_y),
        kernel,
        parameters,
        std::span(blurred_rows).subspan(new_slot * row_samples, row_samples));
    }
  }
}

struct GrainAccumulator {
  double weighted_sum{};
  double weight_total{};
};

void accumulate_grain_neighbor(const double neighbor,
                               const double center,
                               GrainAccumulator& accumulator) noexcept {
  const double difference = (neighbor - center) / kGrainReductionRange;
  const double weight = 1.0 / (1.0 + (difference * difference));
  accumulator.weighted_sum += weight * neighbor;
  accumulator.weight_total += weight;
}

struct GrainNeighborhood {
  std::span<const Byte> center;
  std::array<std::span<const Byte>, 3> rows{};
  std::size_t row_count{};
};

struct GrainTarget {
  std::span<Byte> output_row;
  std::uint32_t width{};
};

template <PixelFormat Format>
void apply_grain_edge_pixel(const GrainTarget target,
                            const GrainNeighborhood& neighborhood,
                            const PixelCoordinate coordinate,
                            const double strength) {
  constexpr std::uint32_t channel_count = median_channel_count<Format>();
  const auto source_x0 = coordinate.x == 0U ? 0U : coordinate.x - 1U;
  const auto source_x1 = std::min(target.width - 1U, coordinate.x + 1U);
  const std::size_t center_index =
    (static_cast<std::size_t>(coordinate.x) * channel_count) + coordinate.channel;
  const double center = load_unit_sample<Format>(neighborhood.center, center_index);
  GrainAccumulator accumulator{};
  for (std::size_t row_index = 0; row_index < neighborhood.row_count; ++row_index) {
    const auto source_row = neighborhood.rows.at(row_index);
    for (auto xx = source_x0; xx <= source_x1; ++xx) {
      accumulate_grain_neighbor(
        load_unit_sample<Format>(source_row,
                                 (static_cast<std::size_t>(xx) * channel_count) + coordinate.channel),
        center,
        accumulator);
    }
  }
  const double filtered = accumulator.weighted_sum / accumulator.weight_total;
  store_unit_sample<Format>(target.output_row, center_index, center + (strength * (filtered - center)));
}

template <PixelFormat Format>
void apply_grain_interior_pixel(const GrainTarget target,
                                const GrainNeighborhood& neighborhood,
                                const PixelCoordinate coordinate,
                                const double strength) {
  constexpr std::uint32_t channel_count = median_channel_count<Format>();
  const std::size_t left = static_cast<std::size_t>(coordinate.x - 1U) * channel_count;
  const std::size_t middle = static_cast<std::size_t>(coordinate.x) * channel_count;
  const std::size_t right = static_cast<std::size_t>(coordinate.x + 1U) * channel_count;
  const auto row_above = neighborhood.rows.at(0);
  const auto row_middle = neighborhood.rows.at(1);
  const auto row_below = neighborhood.rows.at(2);
  const double center = load_unit_sample<Format>(neighborhood.center, middle + coordinate.channel);
  GrainAccumulator accumulator{};
  accumulate_grain_neighbor(
    load_unit_sample<Format>(row_above, left + coordinate.channel), center, accumulator);
  accumulate_grain_neighbor(
    load_unit_sample<Format>(row_above, middle + coordinate.channel), center, accumulator);
  accumulate_grain_neighbor(
    load_unit_sample<Format>(row_above, right + coordinate.channel), center, accumulator);
  accumulate_grain_neighbor(
    load_unit_sample<Format>(row_middle, left + coordinate.channel), center, accumulator);
  accumulate_grain_neighbor(
    load_unit_sample<Format>(row_middle, middle + coordinate.channel), center, accumulator);
  accumulate_grain_neighbor(
    load_unit_sample<Format>(row_middle, right + coordinate.channel), center, accumulator);
  accumulate_grain_neighbor(
    load_unit_sample<Format>(row_below, left + coordinate.channel), center, accumulator);
  accumulate_grain_neighbor(
    load_unit_sample<Format>(row_below, middle + coordinate.channel), center, accumulator);
  accumulate_grain_neighbor(
    load_unit_sample<Format>(row_below, right + coordinate.channel), center, accumulator);
  const double filtered = accumulator.weighted_sum / accumulator.weight_total;
  store_unit_sample<Format>(
    target.output_row, middle + coordinate.channel, center + (strength * (filtered - center)));
}

template <PixelFormat Format> void apply_grain_reduction_typed(Image& image, const double strength) {
  constexpr std::uint32_t channel_count = median_channel_count<Format>();
  RowNeighborhood3 row_buffer(image);
  for (std::uint32_t y = 0; y < image.height; ++y) {
    row_buffer.begin(y);
    const GrainTarget target{.output_row = image.row(y), .width = image.width};
    const auto center_row = row_buffer.center();
    const auto [spans, count] = row_buffer.rows();
    const GrainNeighborhood neighborhood{
      .center = center_row,
      .rows = spans,
      .row_count = count,
    };
    if (neighborhood.row_count == 3U && image.width >= 3U) {
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        apply_grain_edge_pixel<Format>(
          target, neighborhood, PixelCoordinate{.x = 0U, .channel = c}, strength);
        apply_grain_edge_pixel<Format>(
          target, neighborhood, PixelCoordinate{.x = image.width - 1U, .channel = c}, strength);
      }
      for (std::uint32_t x = 1; x + 1U < image.width; ++x) {
        for (std::uint32_t c = 0; c < channel_count; ++c) {
          apply_grain_interior_pixel<Format>(
            target, neighborhood, PixelCoordinate{.x = x, .channel = c}, strength);
        }
      }
    } else {
      for (std::uint32_t x = 0; x < image.width; ++x) {
        for (std::uint32_t c = 0; c < channel_count; ++c) {
          apply_grain_edge_pixel<Format>(
            target, neighborhood, PixelCoordinate{.x = x, .channel = c}, strength);
        }
      }
    }
    row_buffer.advance();
  }
}

template <PixelFormat Format>
void apply_color_adjustments_typed(Image& image, const ColorAdjustments& adjustments) {
  constexpr std::uint32_t channel_count = median_channel_count<Format>();
  const double brightness = adjustments.brightness * detail::kColorBrightnessScale;
  const double contrast = 1.0 + adjustments.contrast;
  if constexpr (channel_count == 1U) {
    if (is_16(image.format)) {
      Lut16 lut(detail::kU16ValueCount);
      for (std::size_t i = 0; i < lut.size(); ++i) {
        double value = (static_cast<double>(i) / detail::kU16MaxReal) + brightness;
        value = ((value - detail::kHalf) * contrast) + detail::kHalf;
        lut.at(i) = clamp_u16(std::clamp(value, 0.0, 1.0) * detail::kU16MaxReal);
      }
      map_uniform_lut16(image, lut);
    } else {
      Lut8 lut{};
      for (std::size_t i = 0; i < lut.size(); ++i) {
        double value = (static_cast<double>(i) / detail::kU8MaxReal) + brightness;
        value = ((value - detail::kHalf) * contrast) + detail::kHalf;
        lut.at(i) = clamp_u8(std::clamp(value, 0.0, 1.0) * detail::kU8MaxReal);
      }
      map_uniform_lut8(image, lut);
    }
    return;
  }
  const double saturation = 1.0 + adjustments.saturation;
  for (std::uint32_t y = 0; y < image.height; ++y) {
    const auto row = image.row(y);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const std::size_t base = static_cast<std::size_t>(x) * 3U;
      const double red = load_unit_sample<Format>(row, base);
      const double green = load_unit_sample<Format>(row, base + 1U);
      const double blue = load_unit_sample<Format>(row, base + 2U);
      const double luma = (detail::kRec709LumaRed * red) + (detail::kRec709LumaGreen * green) +
                          (detail::kRec709LumaBlue * blue);
      const std::array values{red, green, blue};
      for (std::size_t c = 0; c < 3U; ++c) {
        double value = values.at(c) + brightness;
        value = ((value - detail::kHalf) * contrast) + detail::kHalf;
        value = luma + ((value - luma) * saturation) +
                (adjustments.color_balance.at(c) * detail::kColorBalanceScale);
        store_unit_sample<Format>(row, base + c, std::clamp(value, 0.0, 1.0));
      }
    }
  }
}

struct BackgroundTileGrid {
  std::uint32_t tile_size{};
  std::uint32_t columns{};
  std::uint32_t rows{};
};

struct BackgroundTileCoordinate {
  std::uint32_t x{};
  std::uint32_t y{};
};

template <PixelFormat Format>
void estimate_background_tile(const Image& image,
                              detail::BackgroundTileSample& tile,
                              const BackgroundTileGrid grid,
                              const BackgroundTileCoordinate coordinate) {
  constexpr std::uint32_t channel_count = median_channel_count<Format>();
  const std::uint32_t y0 = coordinate.y * grid.tile_size;
  const std::uint32_t y1 = std::min(image.height, detail::saturating_add_u32(y0, grid.tile_size));
  const std::uint32_t x0 = coordinate.x * grid.tile_size;
  const std::uint32_t x1 = std::min(image.width, detail::saturating_add_u32(x0, grid.tile_size));
  float max_luma = 0.0F;
  for (std::uint32_t y = y0; y < y1; ++y) {
    const auto row = std::as_const(image).row(y);
    for (std::uint32_t x = x0; x < x1; ++x) {
      const std::size_t base = static_cast<std::size_t>(x) * channel_count;
      const auto red = static_cast<float>(load_unit_sample<Format>(row, base));
      const auto green =
        channel_count > 1U ? static_cast<float>(load_unit_sample<Format>(row, base + 1U)) : red;
      const auto blue =
        channel_count > 2U ? static_cast<float>(load_unit_sample<Format>(row, base + 2U)) : red;
      const float luma = (detail::kRec709LumaRedF * red) + (detail::kRec709LumaGreenF * green) +
                         (detail::kRec709LumaBlueF * blue);
      max_luma = std::max(max_luma, luma);
    }
  }
  if (!(max_luma > 0.0F)) {
    return;
  }
  const float threshold = detail::kBackgroundTileSelectionFraction * max_luma;
  float sum_red = 0.0F;
  float sum_green = 0.0F;
  float sum_blue = 0.0F;
  std::size_t selected = 0;
  for (std::uint32_t y = y0; y < y1; ++y) {
    const auto row = std::as_const(image).row(y);
    for (std::uint32_t x = x0; x < x1; ++x) {
      const std::size_t base = static_cast<std::size_t>(x) * channel_count;
      const auto red = static_cast<float>(load_unit_sample<Format>(row, base));
      const auto green =
        channel_count > 1U ? static_cast<float>(load_unit_sample<Format>(row, base + 1U)) : red;
      const auto blue =
        channel_count > 2U ? static_cast<float>(load_unit_sample<Format>(row, base + 2U)) : red;
      if (const float luma = (detail::kRec709LumaRedF * red) + (detail::kRec709LumaGreenF * green) +
                             (detail::kRec709LumaBlueF * blue);
          luma >= threshold) {
        sum_red += red;
        sum_green += green;
        sum_blue += blue;
        ++selected;
      }
    }
  }
  if (selected == 0) {
    return;
  }
  const float inverse = 1.0F / static_cast<float>(selected);
  const float selected_fraction = static_cast<float>(selected) / static_cast<float>((x1 - x0) * (y1 - y0));
  tile.red = sum_red * inverse;
  tile.green = channel_count > 1U ? sum_green * inverse : tile.red;
  tile.blue = channel_count > 2U ? sum_blue * inverse : tile.red;
  tile.weight = std::min(1.0F, selected_fraction / detail::kBackgroundSelectedFractionReference);
}

template <PixelFormat Format>
void estimate_background_tiles(const Image& image,
                               const std::span<detail::BackgroundTileSample> tiles,
                               const BackgroundTileGrid grid) {
  for (std::uint32_t tile_y = 0; tile_y < grid.rows; ++tile_y) {
    for (std::uint32_t tile_x = 0; tile_x < grid.columns; ++tile_x) {
      auto& tile = detail::precondition_at(tiles, (static_cast<std::size_t>(tile_y) * grid.columns) + tile_x);
      estimate_background_tile<Format>(image, tile, grid, BackgroundTileCoordinate{.x = tile_x, .y = tile_y});
    }
  }
}

constexpr auto kMatteSupportRadius = static_cast<std::uint32_t>(detail::kBackgroundSupportRadius);
constexpr std::size_t kMatteSupportWindowSize = (static_cast<std::size_t>(kMatteSupportRadius) * 2U) + 1U;
using BackgroundSeedRows = std::array<std::vector<std::uint8_t>, kMatteSupportWindowSize>;

struct BackgroundMatteShape {
  std::uint32_t width{};
  std::uint32_t height{};
};

struct BackgroundSupportBuffers {
  std::span<std::uint8_t> combined;
  std::span<std::uint8_t> support;
};

template <PixelFormat Format>
[[nodiscard]] auto
sample_background_bilinear(const std::span<const detail::BackgroundTileSample> background_view,
                           const BackgroundTileGrid grid,
                           const GridPosition position) noexcept -> std::array<float, 3> {
  constexpr std::uint32_t channel_count = median_channel_count<Format>();
  const float clamped_x = detail::clamped_tile_coordinate(position.x, grid.columns);
  const float clamped_y = detail::clamped_tile_coordinate(position.y, grid.rows);
  const auto x0 = detail::clamped_tile_index(position.x, grid.columns);
  const auto y0 = detail::clamped_tile_index(position.y, grid.rows);
  const auto x1 = std::min(x0 + 1U, grid.columns - 1U);
  const auto y1 = std::min(y0 + 1U, grid.rows - 1U);
  const float fx = clamped_x - static_cast<float>(x0);
  const float fy = clamped_y - static_cast<float>(y0);
  const auto row0 = background_view.subspan(static_cast<std::size_t>(y0) * grid.columns, grid.columns);
  const auto row1 = background_view.subspan(static_cast<std::size_t>(y1) * grid.columns, grid.columns);
  const auto& sample00 = detail::precondition_at(row0, x0);
  const auto& sample01 = detail::precondition_at(row0, x1);
  const auto& sample10 = detail::precondition_at(row1, x0);
  const auto& sample11 = detail::precondition_at(row1, x1);
  const auto component = [](const detail::BackgroundTileSample& sample,
                            const std::uint32_t channel) noexcept -> float {
    if (channel == 0U) {
      return sample.red;
    }
    if (channel == 1U) {
      return sample.green;
    }
    return sample.blue;
  };
  std::array<float, 3> result{};
  for (std::uint32_t c = 0; c < channel_count; ++c) {
    const float top = (component(sample00, c) * (1.0F - fx)) + (component(sample01, c) * fx);
    const float bottom = (component(sample10, c) * (1.0F - fx)) + (component(sample11, c) * fx);
    detail::precondition_at(std::span<float>(result), c) = (top * (1.0F - fy)) + (bottom * fy);
  }
  return result;
}

template <PixelFormat Format>
void normalized_background_pixel(const std::span<const detail::BackgroundTileSample> background_view,
                                 const std::span<const Byte> row,
                                 const std::uint32_t x,
                                 const BackgroundTileGrid grid,
                                 const GridPosition position,
                                 std::array<float, 3>& normalized) {
  constexpr std::uint32_t channel_count = median_channel_count<Format>();
  const auto background = sample_background_bilinear<Format>(background_view, grid, position);
  const std::size_t base = static_cast<std::size_t>(x) * channel_count;
  for (std::uint32_t c = 0; c < channel_count; ++c) {
    const float background_value = std::max(background.at(c), 0.05F);
    const float gain = std::clamp(kBackgroundNormalizationTarget / background_value, 1.0F, 4.0F);
    normalized.at(c) =
      std::clamp(static_cast<float>(load_unit_sample<Format>(row, base + c)) * gain, 0.0F, 1.0F);
  }
}

template <PixelFormat Format>
void fill_background_seed_row(const Image& image,
                              const std::span<const detail::BackgroundTileSample> background_view,
                              const std::uint32_t y,
                              const BackgroundTileGrid grid,
                              const float strong_seed_density,
                              const std::span<std::uint8_t> seed_row,
                              const std::span<float> normalized_row) {
  constexpr std::uint32_t channel_count = median_channel_count<Format>();
  const auto row = std::as_const(image).row(y);
  const float grid_y =
    ((static_cast<float>(y) + 0.5F) * static_cast<float>(grid.rows) / static_cast<float>(image.height)) -
    0.5F;
  for (std::uint32_t x = 0; x < image.width; ++x) {
    const float grid_x =
      ((static_cast<float>(x) + 0.5F) * static_cast<float>(grid.columns) / static_cast<float>(image.width)) -
      0.5F;
    std::array<float, 3> normalized{};
    normalized_background_pixel<Format>(
      background_view, row, x, grid, GridPosition{.x = grid_x, .y = grid_y}, normalized);
    float minimum = normalized.front();
    for (const float value : std::span(normalized).first(channel_count)) {
      minimum = std::min(minimum, value);
    }
    detail::precondition_at(seed_row, x) =
      (1.0F - minimum > strong_seed_density) ? std::uint8_t{1} : std::uint8_t{0};
    const std::size_t base = static_cast<std::size_t>(x) * channel_count;
    for (std::uint32_t c = 0; c < channel_count; ++c) {
      detail::precondition_at(normalized_row, base + c) = normalized.at(c);
    }
  }
}

void build_background_support_row(const std::uint32_t y,
                                  const BackgroundMatteShape shape,
                                  const BackgroundSeedRows& seed_rows,
                                  const BackgroundSupportBuffers& buffers) {
  std::ranges::fill(buffers.combined, std::uint8_t{0});
  const std::uint32_t first_seed_y = y > kMatteSupportRadius ? y - kMatteSupportRadius : 0U;
  const std::uint32_t last_seed_y =
    std::min(shape.height - 1U, detail::saturating_add_u32(y, kMatteSupportRadius));
  for (std::uint32_t seed_y = first_seed_y; seed_y <= last_seed_y; ++seed_y) {
    const auto& seed_row = seed_rows.at(seed_y % kMatteSupportWindowSize);
    for (std::size_t x = 0; x < shape.width; ++x) {
      detail::precondition_at(buffers.combined, x) =
        static_cast<std::uint8_t>(detail::precondition_at(buffers.combined, x) | seed_row.at(x));
    }
  }

  std::size_t active_seeds = 0;
  const std::size_t initial_window =
    std::min(static_cast<std::size_t>(shape.width), static_cast<std::size_t>(kMatteSupportRadius) + 1U);
  for (std::size_t x = 0; x < initial_window; ++x) {
    active_seeds += detail::precondition_at(buffers.combined, x) != 0U ? 1U : 0U;
  }
  for (std::size_t x = 0; x < shape.width; ++x) {
    detail::precondition_at(buffers.support, x) = active_seeds != 0U ? std::uint8_t{1} : std::uint8_t{0};
    if (x >= kMatteSupportRadius) {
      active_seeds -= detail::precondition_at(buffers.combined, x - kMatteSupportRadius) != 0U ? 1U : 0U;
    }
    if (const std::size_t next_x = x + kMatteSupportRadius + 1U; next_x < shape.width) {
      active_seeds += detail::precondition_at(buffers.combined, next_x) != 0U ? 1U : 0U;
    }
  }
}

template <PixelFormat Format>
void apply_background_matte_typed(Image& image,
                                  const std::span<const detail::BackgroundTileSample> background_view,
                                  const BackgroundTileGrid grid,
                                  const BackgroundNormalizationOptions& options) {
  constexpr std::uint32_t channel_count = median_channel_count<Format>();
  const float strong_seed_density =
    detail::background_strong_seed_density(static_cast<float>(options.ink_protection));
  const float near_density_low =
    detail::background_near_density_low(static_cast<float>(options.ink_protection));
  const float near_density_high =
    detail::background_near_density_high(static_cast<float>(options.ink_protection));
  const float far_density_low =
    detail::background_far_density_low(static_cast<float>(options.ink_protection));
  const float far_density_high =
    detail::background_far_density_high(static_cast<float>(options.ink_protection));

  const BackgroundMatteShape shape{.width = image.width, .height = image.height};
  const std::size_t width = shape.width;
  BackgroundSeedRows seed_rows{};
  for (auto& seed_row : seed_rows) {
    seed_row.assign(width, std::uint8_t{0});
  }
  std::vector combined_seed_row(width, std::uint8_t{0});
  std::vector support_row(width, std::uint8_t{0});
  const std::size_t normalized_row_samples = width * channel_count;
  std::vector<float> normalized_rows(kMatteSupportWindowSize * normalized_row_samples);

  const auto normalized_row_for = [&](const std::uint32_t y) -> std::span<float> {
    return std::span(normalized_rows)
      .subspan((y % kMatteSupportWindowSize) * normalized_row_samples, normalized_row_samples);
  };

  const std::uint32_t initial_seed_rows = std::min(shape.height, kMatteSupportRadius + 1U);
  for (std::uint32_t y = 0; y < initial_seed_rows; ++y) {
    fill_background_seed_row<Format>(image,
                                     background_view,
                                     y,
                                     grid,
                                     strong_seed_density,
                                     seed_rows.at(y % kMatteSupportWindowSize),
                                     normalized_row_for(y));
  }

  const auto strength_float = static_cast<float>(options.strength);
  for (std::uint32_t y = 0; y < shape.height; ++y) {
    build_background_support_row(
      y, shape, seed_rows, BackgroundSupportBuffers{.combined = combined_seed_row, .support = support_row});
    const auto row = image.row(y);
    const auto normalized_row =
      std::span<const float>(normalized_rows)
        .subspan((y % kMatteSupportWindowSize) * normalized_row_samples, normalized_row_samples);
    for (std::uint32_t x = 0; x < shape.width; ++x) {
      const std::size_t base = static_cast<std::size_t>(x) * channel_count;
      float minimum = detail::precondition_at(normalized_row, base);
      for (std::uint32_t c = 1; c < channel_count; ++c) {
        minimum = std::min(minimum, detail::precondition_at(normalized_row, base + c));
      }
      const float density = 1.0F - minimum;
      const bool supported = support_row.at(x) != std::uint8_t{0};
      const float alpha = supported
                            ? detail::background_smoothstep(near_density_low, near_density_high, density)
                            : detail::background_smoothstep(far_density_low, far_density_high, density);
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        const std::size_t index = base + c;
        const auto original = static_cast<float>(load_unit_sample<Format>(row, index));
        const float matte = 1.0F - (alpha * (1.0F - detail::precondition_at(normalized_row, index)));
        const float blended = original + (strength_float * (matte - original));
        store_unit_sample<Format>(row, index, std::clamp(blended, 0.0F, 1.0F));
      }
    }

    if (const std::uint32_t new_seed_y = detail::saturating_add_u32(y, kMatteSupportRadius + 1U);
        new_seed_y < shape.height) {
      fill_background_seed_row<Format>(image,
                                       background_view,
                                       new_seed_y,
                                       grid,
                                       strong_seed_density,
                                       seed_rows.at(new_seed_y % kMatteSupportWindowSize),
                                       normalized_row_for(new_seed_y));
    }
  }
}

template <PixelFormat Format>
void apply_shading_map_typed(Image& image,
                             const std::span<const double> column_dark,
                             const std::span<const double> column_gain,
                             const double strength) {
  constexpr std::uint32_t channel_count = median_channel_count<Format>();
  constexpr bool sixteen = Format == PixelFormat::gray16 || Format == PixelFormat::rgb16;
  for (std::uint32_t y = 0; y < image.height; ++y) {
    const auto row = image.row(y);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const std::size_t base = static_cast<std::size_t>(x) * channel_count;
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        const std::size_t index = base + c;
        if constexpr (sixteen) {
          const auto bytes = row.subspan(index * detail::kBytesPerU16, detail::kBytesPerU16);
          const auto raw16 = static_cast<double>(read_u16(bytes));
          const double corrected = (raw16 - detail::precondition_at(column_dark, index)) *
                                   detail::precondition_at(column_gain, index);
          const double blended = raw16 + (strength * (corrected - raw16));
          write_u16(bytes, clamp_u16(blended));
        } else {
          const double raw16 =
            static_cast<double>(u8(detail::precondition_at(row, index))) * detail::kU8ToU16Scale;
          const double corrected = (raw16 - detail::precondition_at(column_dark, index)) *
                                   detail::precondition_at(column_gain, index);
          const double blended = raw16 + (strength * (corrected - raw16));
          const auto quantized = clamp_u16(blended);
          detail::precondition_at(row, index) =
            b8(static_cast<std::uint8_t>(static_cast<std::uint32_t>(quantized) >> detail::kBitsPerByte));
        }
      }
    }
  }
}

template <PixelFormat Format> void apply_color_matrix_typed(Image& image, const ColorMatrix& matrix) {
  for (std::uint32_t y = 0; y < image.height; ++y) {
    const auto row = image.row(y);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const std::size_t base = static_cast<std::size_t>(x) * 3U;
      const std::array values{
        load_unit_sample<Format>(row, base),
        load_unit_sample<Format>(row, base + 1U),
        load_unit_sample<Format>(row, base + 2U),
      };
      for (std::size_t output_channel = 0; output_channel < 3U; ++output_channel) {
        double output = 0.0;
        for (std::size_t input_channel = 0; input_channel < 3U; ++input_channel) {
          output += matrix.coefficients.at((output_channel * 3U) + input_channel) * values.at(input_channel);
        }
        store_unit_sample<Format>(row, base + output_channel, std::clamp(output, 0.0, 1.0));
      }
    }
  }
}

void fill_white(Image& image) noexcept {
  const auto channel_count = channels(image.format);
  if (image.format == PixelFormat::gray8 || image.format == PixelFormat::rgb8) {
    std::ranges::fill(image.pixels, b8(static_cast<std::uint8_t>(detail::kU8Max)));
    return;
  }
  if (image.format == PixelFormat::gray16 || image.format == PixelFormat::rgb16) {
    for (std::uint32_t y = 0; y < image.height; ++y) {
      auto const row = image.row(y);
      for (std::uint32_t x = 0; x < image.width; ++x) {
        for (std::uint32_t c = 0; c < channel_count; ++c) {
          const std::size_t index = (static_cast<std::size_t>(x) * channel_count) + c;
          write_u16(row.subspan(index * detail::kBytesPerU16, detail::kBytesPerU16),
                    static_cast<std::uint16_t>(detail::kU16Max));
        }
      }
    }
  }
}

[[nodiscard]] auto cropped_size(const std::uint32_t width,
                                const std::uint32_t height,
                                const NormalizedCrop& crop) -> Result<ImageSize> {
  if (width == 0 || height == 0) {
    return std::unexpected(make_image_error(
      SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_SOURCE_DIMENSIONS_INVALID, width, height, 0, 0));
  }
  if (!std::isfinite(crop.left) || !std::isfinite(crop.top) || !std::isfinite(crop.width) ||
      !std::isfinite(crop.height) || crop.left < 0.0 || crop.top < 0.0 || crop.width <= 0.0 ||
      crop.height <= 0.0 || crop.left + crop.width > 1.0 + detail::kCropBoundsEpsilon ||
      crop.top + crop.height > 1.0 + detail::kCropBoundsEpsilon) {
    return std::unexpected(
      make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_NORMALIZED_CROP_INVALID));
  }
  const auto x0 =
    std::clamp<std::int64_t>(static_cast<std::int64_t>(std::llround(crop.left * static_cast<double>(width))),
                             std::int64_t{0},
                             static_cast<std::int64_t>(width) - 1);
  const auto y0 =
    std::clamp<std::int64_t>(static_cast<std::int64_t>(std::llround(crop.top * static_cast<double>(height))),
                             std::int64_t{0},
                             static_cast<std::int64_t>(height) - 1);
  const auto x1 = std::clamp<std::int64_t>(
    static_cast<std::int64_t>(std::llround((crop.left + crop.width) * static_cast<double>(width))),
    x0 + 1,
    static_cast<std::int64_t>(width));
  const auto y1 = std::clamp<std::int64_t>(
    static_cast<std::int64_t>(std::llround((crop.top + crop.height) * static_cast<double>(height))),
    y0 + 1,
    static_cast<std::int64_t>(height));
  return ImageSize{
    .width = static_cast<std::uint32_t>(x1 - x0),
    .height = static_cast<std::uint32_t>(y1 - y0),
  };
}

[[nodiscard]] auto sample_column(const std::uint32_t x,
                                 const std::uint32_t source_width,
                                 const std::uint32_t target_width) noexcept -> std::uint32_t {
  if (source_width == target_width) {
    return x;
  }
  const auto mapped = static_cast<std::uint64_t>(x) * target_width / source_width;
  return static_cast<std::uint32_t>(std::min<std::uint64_t>(mapped, target_width - 1U));
}

} // namespace

auto apply_calibration(Image& image,
                       const std::span<const std::uint16_t> dark,
                       const std::span<const std::uint16_t> white) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (image.format == PixelFormat::binary1) {
    return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                            SCANNER_DIAGNOSTIC_CALIBRATION_REQUIRES_GRAY_OR_RGB,
                                            image.width,
                                            image.height,
                                            channels(image.format),
                                            0));
  }
  const auto channel_count = channels(image.format);
  if (dark.size() < channel_count || white.size() < channel_count) {
    return std::unexpected(make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                           SCANNER_DIAGNOSTIC_CALIBRATION_VECTORS_INCOMPLETE,
                                           channel_count,
                                           std::min(dark.size(), white.size())));
  }
  auto white_validation = white.begin();
  auto dark_validation = dark.begin();
  for (std::uint8_t channel = 0; channel < channel_count; ++channel, ++white_validation, ++dark_validation) {
    if (*white_validation <= *dark_validation) {
      return std::unexpected(make_range_error(
        SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_CALIBRATION_LEVELS_INVALID, *white_validation));
    }
  }
  for (std::uint32_t y = 0; y < image.height; ++y) {
    auto const row = image.row(y);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      auto dark_sample = dark.begin();
      auto white_sample = white.begin();
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        const std::size_t index = (static_cast<std::size_t>(x) * channel_count) + c;
        const double d = *dark_sample++;
        const double w = *white_sample++;
        const double range = w - d;
        const double raw = normalized_sample(row, index, image.format);
        unit_to_sample(row, index, image.format, (raw - d) / range);
      }
    }
  }
  return {};
}

auto apply_shading_map(Image& image, const ShadingMap& shading, const double strength) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (image.format == PixelFormat::binary1) {
    return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                            SCANNER_DIAGNOSTIC_CALIBRATION_REQUIRES_GRAY_OR_RGB,
                                            image.width,
                                            image.height,
                                            channels(image.format),
                                            0));
  }
  if (!std::isfinite(strength) || strength < 0.0 || strength > 1.0) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_CALIBRATION_STRENGTH_INVALID,
                                            strength,
                                            0.0,
                                            1.0,
                                            true));
  }
  const auto channel_count = channels(image.format);
  if (shading.width == 0 || shading.channels != channel_count) {
    return std::unexpected(make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                           SCANNER_DIAGNOSTIC_SHADING_DIMENSIONS_MISMATCH,
                                           channel_count,
                                           shading.channels));
  }
  if (const auto expected = static_cast<std::size_t>(shading.width) * channel_count;
      shading.dark.size() != expected || shading.gain.size() != expected) {
    return std::unexpected(
      make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                      SCANNER_DIAGNOSTIC_SHADING_ARRAYS_MISMATCH,
                      expected,
                      shading.dark.size() == expected ? shading.gain.size() : shading.dark.size()));
  }
  if (strength == 0.0) {
    return {};
  }

  const std::size_t row_samples = static_cast<std::size_t>(image.width) * channel_count;
  std::vector<double> column_dark(row_samples);
  std::vector<double> column_gain(row_samples);
  for (std::uint32_t x = 0; x < image.width; ++x) {
    const auto map_x = sample_column(x, image.width, shading.width);
    const auto map_base = static_cast<std::size_t>(map_x) * channel_count;
    for (std::uint32_t c = 0; c < channel_count; ++c) {
      const std::size_t index = (static_cast<std::size_t>(x) * channel_count) + c;
      column_dark.at(index) = shading.dark.at(map_base + c);
      column_gain.at(index) = shading.gain.at(map_base + c);
    }
  }

  switch (image.format) {
  case PixelFormat::gray8:
    apply_shading_map_typed<PixelFormat::gray8>(image, column_dark, column_gain, strength);
    break;
  case PixelFormat::rgb8:
    apply_shading_map_typed<PixelFormat::rgb8>(image, column_dark, column_gain, strength);
    break;
  case PixelFormat::gray16:
    apply_shading_map_typed<PixelFormat::gray16>(image, column_dark, column_gain, strength);
    break;
  case PixelFormat::rgb16:
    apply_shading_map_typed<PixelFormat::rgb16>(image, column_dark, column_gain, strength);
    break;
  case PixelFormat::binary1:
    break;
  }
  return {};
}

auto validate_background_normalization_options(const BackgroundNormalizationOptions& options)
  -> Result<void> {
  if (!std::isfinite(options.strength) || options.strength < 0.0 || options.strength > 1.0) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_STRENGTH_INVALID,
                                            options.strength,
                                            0.0,
                                            1.0,
                                            true));
  }
  if (!std::isfinite(options.scale) || options.scale < detail::kBackgroundTileScaleMin ||
      options.scale > detail::kBackgroundTileScaleMax) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_SCALE_INVALID,
                                            options.scale,
                                            detail::kBackgroundTileScaleMin,
                                            detail::kBackgroundTileScaleMax,
                                            true));
  }
  if (!std::isfinite(options.smoothing) || options.smoothing < 0.0 || options.smoothing > 1.0) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_SMOOTHING_INVALID,
                                            options.smoothing,
                                            0.0,
                                            1.0,
                                            true));
  }
  if (!std::isfinite(options.ink_protection) || options.ink_protection < 0.0 ||
      options.ink_protection > 1.0) {
    return std::unexpected(
      make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                       SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_INK_PROTECTION_INVALID,
                       options.ink_protection,
                       0.0,
                       1.0,
                       true));
  }
  if (!std::isfinite(options.color_tolerance) || options.color_tolerance < 0.0 ||
      options.color_tolerance > 1.0) {
    return std::unexpected(
      make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                       SCANNER_DIAGNOSTIC_BACKGROUND_NORMALIZATION_COLOR_TOLERANCE_INVALID,
                       options.color_tolerance,
                       0.0,
                       1.0,
                       true));
  }
  return {};
}

namespace {

using detail::background_chroma;
using detail::background_kernel_weight;
using detail::background_luma;
using detail::BackgroundTileSample;

} // namespace

// Tile estimation, neighbor filling, edge-preserving refinement, and matte application form one
// staged operation on the same background field.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
auto apply_background_normalization(Image& image, const BackgroundNormalizationOptions& options)
  -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (auto valid = validate_background_normalization_options(options); !valid) {
    return std::unexpected(valid.error());
  }
  if (!options.enabled || options.strength == 0.0 || image.format == PixelFormat::binary1) {
    return {};
  }

  const std::uint32_t tile_size = detail::background_tile_size(image.width, image.height, options.scale);
  const std::uint32_t tile_columns = detail::ceil_div_u32(image.width, tile_size);
  const std::uint32_t tile_rows = detail::ceil_div_u32(image.height, tile_size);
  const BackgroundTileGrid tile_grid{.tile_size = tile_size, .columns = tile_columns, .rows = tile_rows};
  std::vector<BackgroundTileSample> tiles(static_cast<std::size_t>(tile_columns) * tile_rows);

  switch (image.format) {
  case PixelFormat::gray8:
    estimate_background_tiles<PixelFormat::gray8>(image, tiles, tile_grid);
    break;
  case PixelFormat::rgb8:
    estimate_background_tiles<PixelFormat::rgb8>(image, tiles, tile_grid);
    break;
  case PixelFormat::gray16:
    estimate_background_tiles<PixelFormat::gray16>(image, tiles, tile_grid);
    break;
  case PixelFormat::rgb16:
    estimate_background_tiles<PixelFormat::rgb16>(image, tiles, tile_grid);
    break;
  case PixelFormat::binary1:
    return {};
  }

  float total_weight = 0.0F;
  float weighted_luma = 0.0F;
  for (const auto& tile : tiles) {
    if (tile.weight > 0.0F) {
      total_weight += tile.weight;
      weighted_luma += background_luma(tile) * tile.weight;
    }
  }
  float reference_luma = 0.0F;
  if (total_weight > 0.0F) {
    const float mean_luma = weighted_luma / total_weight;
    float selected_weight = 0.0F;
    float selected_luma = 0.0F;
    for (const auto& tile : tiles) {
      if (tile.weight > 0.0F && background_luma(tile) >= mean_luma) {
        selected_weight += tile.weight;
        selected_luma += background_luma(tile) * tile.weight;
      }
    }
    reference_luma = selected_weight > 0.0F ? selected_luma / selected_weight : mean_luma;
  }

  const float luma_ratio = detail::background_luma_ratio(static_cast<float>(options.color_tolerance));
  const float chroma_limit = detail::background_chroma_limit(static_cast<float>(options.color_tolerance));
  std::vector<BackgroundTileSample> background(tiles.size());
  for (std::uint32_t tile_y = 0; tile_y < tile_rows; ++tile_y) {
    for (std::uint32_t tile_x = 0; tile_x < tile_columns; ++tile_x) {
      constexpr std::int32_t kRadius = 3;
      auto& [red, green, blue, weight] =
        background.at((static_cast<std::size_t>(tile_y) * tile_columns) + tile_x);
      if (!(reference_luma > kBackgroundNormalizationMinReference)) {
        continue;
      }
      const auto is_valid_tile = [&](const std::uint32_t x, const std::uint32_t y) -> bool {
        const BackgroundTileSample& sample = tiles.at((static_cast<std::size_t>(y) * tile_columns) + x);
        return sample.weight > detail::kBackgroundSampleWeightFloor &&
               background_luma(sample) >= luma_ratio * reference_luma &&
               background_chroma(sample) <= chroma_limit;
      };

      if (is_valid_tile(tile_x, tile_y)) {
        const auto& [sample_red, sample_green, sample_blue, sample_weight] =
          tiles.at((static_cast<std::size_t>(tile_y) * tile_columns) + tile_x);
        red = sample_red;
        green = sample_green;
        blue = sample_blue;
        weight = sample_weight;
        continue;
      }

      float sum_red = 0.0F;
      float sum_green = 0.0F;
      float sum_blue = 0.0F;
      float sum_weight = 0.0F;
      for (std::int32_t dy = -kRadius; dy <= kRadius; ++dy) {
        const std::int32_t y = static_cast<std::int32_t>(tile_y) + dy;
        if (y < 0 || std::cmp_greater_equal(y, tile_rows)) {
          continue;
        }
        for (std::int32_t dx = -kRadius; dx <= kRadius; ++dx) {
          const std::int32_t x = static_cast<std::int32_t>(tile_x) + dx;
          if (x < 0 || std::cmp_greater_equal(x, tile_columns)) {
            continue;
          }
          if (!is_valid_tile(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y))) {
            continue;
          }
          const auto& [sample_red, sample_green, sample_blue, sample_weight] =
            tiles.at((static_cast<std::size_t>(y) * tile_columns) + static_cast<std::size_t>(x));
          const float spatial_weight = background_kernel_weight(dx) * background_kernel_weight(dy);
          const float final_weight = sample_weight * spatial_weight;
          sum_red += sample_red * final_weight;
          sum_green += sample_green * final_weight;
          sum_blue += sample_blue * final_weight;
          sum_weight += final_weight;
        }
      }
      if (sum_weight > detail::kBackgroundSumWeightFloor) {
        const float inverse = 1.0F / sum_weight;
        red = sum_red * inverse;
        green = sum_green * inverse;
        blue = sum_blue * inverse;
        weight = kBackgroundRefineFillConfidence;
      }
    }
  }

  std::vector<BackgroundTileSample> refined_background(background.size());
  detail::refine_background_tiles(std::span<const BackgroundTileSample>(background),
                                  std::span(refined_background),
                                  tile_columns,
                                  tile_rows,
                                  static_cast<float>(options.smoothing));

  const std::span<const BackgroundTileSample> background_view(refined_background);
  switch (image.format) {
  case PixelFormat::gray8:
    apply_background_matte_typed<PixelFormat::gray8>(image, background_view, tile_grid, options);
    break;
  case PixelFormat::rgb8:
    apply_background_matte_typed<PixelFormat::rgb8>(image, background_view, tile_grid, options);
    break;
  case PixelFormat::gray16:
    apply_background_matte_typed<PixelFormat::gray16>(image, background_view, tile_grid, options);
    break;
  case PixelFormat::rgb16:
    apply_background_matte_typed<PixelFormat::rgb16>(image, background_view, tile_grid, options);
    break;
  case PixelFormat::binary1:
    break;
  }
  return {};
}

auto apply_background_normalization(Image& image, const double strength) -> Result<void> {
  return apply_background_normalization(image,
                                        BackgroundNormalizationOptions{
                                          .enabled = strength > 0.0,
                                          .strength = strength,
                                        });
}

auto pipeline_output_size(const std::uint32_t source_width,
                          const std::uint32_t source_height,
                          const GeometryOptions& geometry) -> Result<ImageSize> {
  auto cropped = cropped_size(source_width, source_height, geometry.crop);
  if (!cropped) {
    return std::unexpected(cropped.error());
  }
  if (geometry.output_width == 0 && geometry.output_height == 0) {
    return *cropped;
  }
  if (geometry.output_width == 0 || geometry.output_height == 0) {
    return std::unexpected(make_image_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_OUTPUT_DIMENSIONS_INVALID,
                                            geometry.output_width,
                                            geometry.output_height,
                                            0,
                                            0));
  }
  if (geometry.scale_mode == ScaleMode::none) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_SCALE_MODE_INVALID_FOR_RESIZE,
                                            static_cast<double>(geometry.scale_mode)));
  }
  return ImageSize{.width = geometry.output_width, .height = geometry.output_height};
}

auto apply_crop(Image& image, const NormalizedCrop& crop) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  auto cropped_dims = cropped_size(image.width, image.height, crop);
  if (!cropped_dims) {
    return std::unexpected(cropped_dims.error());
  }
  const auto x0 = std::clamp<std::int64_t>(
    static_cast<std::int64_t>(std::llround(crop.left * static_cast<double>(image.width))),
    std::int64_t{0},
    static_cast<std::int64_t>(image.width) - 1);
  const auto y0 = std::clamp<std::int64_t>(
    static_cast<std::int64_t>(std::llround(crop.top * static_cast<double>(image.height))),
    std::int64_t{0},
    static_cast<std::int64_t>(image.height) - 1);
  if (cropped_dims->width == image.width && cropped_dims->height == image.height && x0 == 0 && y0 == 0) {
    return {};
  }

  const auto old_stride = image.stride();
  const auto new_stride =
    image.format == PixelFormat::binary1
      ? (static_cast<std::size_t>(cropped_dims->width) + detail::kPackedBitIndexMask) / detail::kBitsPerByte
      : static_cast<std::size_t>(cropped_dims->width) * bytes_per_pixel(image.format);
  if (image.format == PixelFormat::binary1) {
    const auto source_x0 = static_cast<std::uint32_t>(x0);
    std::vector<Byte> source_row(old_stride);
    const auto pixels_view = std::span(image.pixels);
    for (std::uint32_t y = 0; y < cropped_dims->height; ++y) {
      const std::size_t source_row_offset = (static_cast<std::size_t>(y0) + y) * old_stride;
      std::memcpy(source_row.data(), pixels_view.subspan(source_row_offset, old_stride).data(), old_stride);
      const std::size_t destination_row_offset = static_cast<std::size_t>(y) * new_stride;
      std::fill_n(pixels_view.subspan(destination_row_offset, new_stride).begin(),
                  static_cast<std::ptrdiff_t>(new_stride),
                  Byte{0});
      const auto source_span = std::span<const Byte>(source_row);
      const auto destination_row = pixels_view.subspan(destination_row_offset, new_stride);
      for (std::uint32_t bit = 0; bit < cropped_dims->width; ++bit) {
        const std::uint32_t source_x = source_x0 + bit;
        const auto source_byte =
          u8(detail::precondition_at(source_span, static_cast<std::size_t>(source_x / detail::kBitsPerByte)));
        const bool set =
          (source_byte & static_cast<std::uint8_t>(detail::kPackedBitHighMask >>
                                                   (source_x & detail::kPackedBitIndexMask))) != 0;
        if (set) {
          auto& destination =
            detail::precondition_at(destination_row, static_cast<std::size_t>(bit / detail::kBitsPerByte));
          destination = static_cast<Byte>(
            u8(destination) |
            static_cast<std::uint8_t>(detail::kPackedBitHighMask >> (bit & detail::kPackedBitIndexMask)));
        }
      }
    }
  } else {
    const auto source_offset = static_cast<std::size_t>(x0) * bytes_per_pixel(image.format);
    for (std::uint32_t y = 0; y < cropped_dims->height; ++y) {
      const std::size_t source_position = ((static_cast<std::size_t>(y0) + y) * old_stride) + source_offset;
      const std::size_t destination_position = static_cast<std::size_t>(y) * new_stride;
      const auto destination_bytes = std::span(image.pixels).subspan(destination_position, new_stride);
      const auto source_bytes = std::span<const Byte>(image.pixels).subspan(source_position, new_stride);
      std::memmove(destination_bytes.data(), source_bytes.data(), new_stride);
    }
  }
  image.pixels.resize(new_stride * cropped_dims->height);
  image.width = cropped_dims->width;
  image.height = cropped_dims->height;
  return {};
}

auto apply_resize(Image& image,
                  const std::uint32_t output_width,
                  const std::uint32_t output_height,
                  const ScaleMode mode) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (output_width == 0 && output_height == 0) {
    return {};
  }
  if (output_width == 0 || output_height == 0) {
    return std::unexpected(make_image_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_OUTPUT_DIMENSIONS_INVALID,
                                            output_width,
                                            output_height,
                                            channels(image.format),
                                            0));
  }
  if (mode == ScaleMode::none) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_SCALE_MODE_INVALID_FOR_RESIZE,
                                            static_cast<double>(mode)));
  }
  if (image.format == PixelFormat::binary1) {
    return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                            SCANNER_DIAGNOSTIC_BINARY_RESIZE_UNSUPPORTED,
                                            image.width,
                                            image.height,
                                            1,
                                            1));
  }
  auto output = make_image(output_width, output_height, image.format);
  if (!output) {
    return std::unexpected(output.error());
  }
  if (mode == ScaleMode::fit) {
    fill_white(*output);
  }
  const auto channel_count = channels(image.format);
  const auto sample_bilinear = [&](const double source_x, const double source_y) -> std::array<double, 3> {
    const double clamped_x = std::clamp(source_x, 0.0, static_cast<double>(image.width - 1U));
    const double clamped_y = std::clamp(source_y, 0.0, static_cast<double>(image.height - 1U));
    const auto x0 = static_cast<std::uint32_t>(std::floor(clamped_x));
    const auto y0 = static_cast<std::uint32_t>(std::floor(clamped_y));
    const auto x1 = std::min(x0 + 1U, image.width - 1U);
    const auto y1 = std::min(y0 + 1U, image.height - 1U);
    const double fx = clamped_x - static_cast<double>(x0);
    const double fy = clamped_y - static_cast<double>(y0);
    const auto row_y0 = std::as_const(image).row(y0);
    const auto row_y1 = std::as_const(image).row(y1);
    const std::size_t x0_index = static_cast<std::size_t>(x0) * channel_count;
    const std::size_t x1_index = static_cast<std::size_t>(x1) * channel_count;
    std::array<double, 3> values{};
    for (std::uint32_t c = 0; c < channel_count; ++c) {
      const double top = (sample_to_unit(row_y0, x0_index + c, image.format) * (1.0 - fx)) +
                         (sample_to_unit(row_y0, x1_index + c, image.format) * fx);
      const double bottom = (sample_to_unit(row_y1, x0_index + c, image.format) * (1.0 - fx)) +
                            (sample_to_unit(row_y1, x1_index + c, image.format) * fx);
      values.at(c) = (top * (1.0 - fy)) + (bottom * fy);
    }
    return values;
  };

  std::uint32_t content_width = output_width;
  std::uint32_t content_height = output_height;
  std::uint32_t offset_x = 0;
  std::uint32_t offset_y = 0;
  double visible_width = image.width;
  double visible_height = image.height;
  double origin_x = 0.0;
  double origin_y = 0.0;
  if (mode == ScaleMode::fit) {
    const double scale = std::min(static_cast<double>(output_width) / static_cast<double>(image.width),
                                  static_cast<double>(output_height) / static_cast<double>(image.height));
    content_width = std::clamp<std::uint32_t>(
      static_cast<std::uint32_t>(std::max(1L, std::lround(image.width * scale))), 1U, output_width);
    content_height = std::clamp<std::uint32_t>(
      static_cast<std::uint32_t>(std::max(1L, std::lround(image.height * scale))), 1U, output_height);
    offset_x = (output_width - content_width) / 2U;
    offset_y = (output_height - content_height) / 2U;
  } else if (mode == ScaleMode::fill) {
    const double source_aspect = static_cast<double>(image.width) / static_cast<double>(image.height);
    if (const double output_aspect = static_cast<double>(output_width) / static_cast<double>(output_height);
        source_aspect > output_aspect) {
      visible_width = static_cast<double>(image.height) * output_aspect;
    } else {
      visible_height = static_cast<double>(image.width) / output_aspect;
    }
    origin_x = (static_cast<double>(image.width) - visible_width) * detail::kHalf;
    origin_y = (static_cast<double>(image.height) - visible_height) * detail::kHalf;
  }

  for (std::uint32_t y = 0; y < output_height; ++y) {
    auto const row = output->row(y);
    for (std::uint32_t x = 0; x < output_width; ++x) {
      if (mode == ScaleMode::fit &&
          (x < offset_x || x >= offset_x + content_width || y < offset_y || y >= offset_y + content_height)) {
        continue;
      }
      double source_x = 0.0;
      double source_y = 0.0;
      if (mode == ScaleMode::fit) {
        source_x = ((static_cast<double>(x - offset_x) + detail::kHalf) * static_cast<double>(image.width) /
                    static_cast<double>(content_width)) -
                   detail::kHalf;
        source_y = ((static_cast<double>(y - offset_y) + detail::kHalf) * static_cast<double>(image.height) /
                    static_cast<double>(content_height)) -
                   detail::kHalf;
      } else if (mode == ScaleMode::fill) {
        source_x =
          origin_x +
          ((static_cast<double>(x) + detail::kHalf) * visible_width / static_cast<double>(output_width)) -
          detail::kHalf;
        source_y =
          origin_y +
          ((static_cast<double>(y) + detail::kHalf) * visible_height / static_cast<double>(output_height)) -
          detail::kHalf;
      } else {
        source_x = ((static_cast<double>(x) + detail::kHalf) * static_cast<double>(image.width) /
                    static_cast<double>(output_width)) -
                   detail::kHalf;
        source_y = ((static_cast<double>(y) + detail::kHalf) * static_cast<double>(image.height) /
                    static_cast<double>(output_height)) -
                   detail::kHalf;
      }
      const auto values = sample_bilinear(source_x, source_y);
      const std::size_t base = static_cast<std::size_t>(x) * channel_count;
      for (std::uint32_t c = 0; c < channel_count; ++c) {
        unit_to_sample(row, base + c, image.format, std::clamp(values.at(c), 0.0, 1.0));
      }
    }
  }
  image = std::move(*output);
  return {};
}

auto apply_color_matrix(Image& image, const ColorMatrix& matrix) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!is_rgb(image.format)) {
    return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                            SCANNER_DIAGNOSTIC_COLOR_MATRIX_REQUIRES_RGB,
                                            image.width,
                                            image.height,
                                            channels(image.format),
                                            0));
  }
  if (image.format == PixelFormat::rgb16) {
    apply_color_matrix_typed<PixelFormat::rgb16>(image, matrix);
  } else {
    apply_color_matrix_typed<PixelFormat::rgb8>(image, matrix);
  }
  return {};
}

auto apply_gamma(Image& image, const double gamma) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!(gamma > 0.0) || !std::isfinite(gamma)) {
    return std::unexpected(
      make_range_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_GAMMA_INVALID, gamma));
  }
  if (image.format == PixelFormat::binary1 || gamma == 1.0) {
    return {};
  }

  const double exponent = 1.0 / gamma;
  if (is_16(image.format)) {
    std::array<std::uint16_t, detail::kU16ValueCount> lut{};
    for (std::size_t i = 0; i < lut.size(); ++i) {
      lut.at(i) =
        clamp_u16(std::pow(static_cast<double>(i) / detail::kU16MaxReal, exponent) * detail::kU16MaxReal);
    }
    for (std::uint32_t y = 0; y < image.height; ++y) {
      const auto row = image.row(y);
      const std::size_t sample_count = static_cast<std::size_t>(image.width) * channels(image.format);
      for (std::size_t sample = 0; sample < sample_count; ++sample) {
        const auto bytes = row.subspan(sample * detail::kBytesPerU16, detail::kBytesPerU16);
        write_u16(bytes, lut.at(read_u16(bytes)));
      }
    }
  } else {
    std::array<std::uint8_t, detail::kU8ValueCount> lut{};
    for (std::size_t i = 0; i < lut.size(); ++i) {
      lut.at(i) =
        clamp_u8(std::pow(static_cast<double>(i) / detail::kU8MaxReal, exponent) * detail::kU8MaxReal);
    }
    for (std::uint32_t y = 0; y < image.height; ++y) {
      const auto row = image.row(y);
      for (std::size_t sample = 0; sample < row.size(); ++sample) {
        detail::precondition_at(row, sample) = b8(lut.at(u8(detail::precondition_at(row, sample))));
      }
    }
  }
  return {};
}

auto apply_unsharp_mask(Image& image, const double amount, const double radius) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!std::isfinite(amount) || amount < 0.0) {
    return std::unexpected(make_range_error(
      SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_UNSHARP_AMOUNT_INVALID, amount, 0.0, 0.0, false));
  }
  if (!std::isfinite(radius) || !(radius > 0.0) || radius > detail::kUnsharpRadiusMax) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_UNSHARP_RADIUS_INVALID,
                                            radius,
                                            0.0,
                                            detail::kUnsharpRadiusMax,
                                            true));
  }
  if (amount == 0.0 || image.format == PixelFormat::binary1) {
    return {};
  }

  const auto half_extent = static_cast<std::size_t>(std::ceil(3.0 * radius));
  const std::size_t kernel_size = (half_extent * 2U) + 1U;
  std::vector<double> kernel(kernel_size);
  const double inverse_two_sigma_squared = 1.0 / (2.0 * radius * radius);
  double kernel_sum = 0.0;
  for (std::size_t i = 0; i < kernel_size; ++i) {
    const auto offset =
      static_cast<double>(static_cast<std::ptrdiff_t>(i) - static_cast<std::ptrdiff_t>(half_extent));
    kernel.at(i) = std::exp(-(offset * offset) * inverse_two_sigma_squared);
    kernel_sum += kernel.at(i);
  }
  for (auto& weight : kernel) {
    weight /= kernel_sum;
  }

  const UnsharpParameters parameters{.amount = amount, .half_extent = half_extent};
  const auto run = [&]<PixelFormat Format> -> void {
    if (kernel_size == kUnsharpKernelRadiusOne) {
      apply_unsharp_mask_typed<Format, kUnsharpKernelRadiusOne>(image, parameters, kernel);
    } else if (kernel_size == kUnsharpKernelRadiusOnePointTwo) {
      apply_unsharp_mask_typed<Format, kUnsharpKernelRadiusOnePointTwo>(image, parameters, kernel);
    } else {
      apply_unsharp_mask_typed<Format, 0U>(image, parameters, kernel);
    }
  };
  switch (image.format) {
  case PixelFormat::gray8:
    run.operator()<PixelFormat::gray8>();
    break;
  case PixelFormat::rgb8:
    run.operator()<PixelFormat::rgb8>();
    break;
  case PixelFormat::gray16:
    run.operator()<PixelFormat::gray16>();
    break;
  case PixelFormat::rgb16:
    run.operator()<PixelFormat::rgb16>();
    break;
  case PixelFormat::binary1:
    break;
  }
  return {};
}

auto apply_icc_profile(Image& image, const std::span<const std::byte> profile, const int rendering_intent)
  -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (profile.empty()) {
    return {};
  }
  if (!is_rgb(image.format)) {
    return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                            SCANNER_DIAGNOSTIC_ICC_TRANSFORM_REQUIRES_RGB,
                                            image.width,
                                            image.height,
                                            channels(image.format),
                                            0));
  }
  if (profile.size() > static_cast<std::size_t>(std::numeric_limits<cmsUInt32Number>::max())) {
    return std::unexpected(make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                           SCANNER_DIAGNOSTIC_ICC_PROFILE_TOO_LARGE,
                                           std::numeric_limits<cmsUInt32Number>::max(),
                                           profile.size()));
  }
  auto* const source = cmsCreate_sRGBProfile();
  auto* const target = cmsOpenProfileFromMem(profile.data(), static_cast<cmsUInt32Number>(profile.size()));
  if (source == nullptr || target == nullptr) {
    if (source != nullptr) {
      cmsCloseProfile(source);
    }
    if (target != nullptr) {
      cmsCloseProfile(target);
    }
    return std::unexpected(make_error(SCANNER_STATUS_IMAGE, SCANNER_DIAGNOSTIC_LCMS_PROFILE_OPEN_FAILED));
  }

  const bool sixteen = image.format == PixelFormat::rgb16;
  const auto pixel_count = static_cast<std::size_t>(image.width) * image.height;
  const cmsUInt32Number pixel_type = sixteen ? TYPE_RGB_16 : TYPE_RGB_8;
  auto* const transform = cmsCreateTransform(source,
                                             pixel_type,
                                             target,
                                             pixel_type,
                                             static_cast<cmsUInt32Number>(rendering_intent),
                                             cmsFLAGS_NOOPTIMIZE);
  if (transform == nullptr) {
    cmsCloseProfile(source);
    cmsCloseProfile(target);
    return std::unexpected(make_error(SCANNER_STATUS_IMAGE, SCANNER_DIAGNOSTIC_LCMS_TRANSFORM_FAILED));
  }

  constexpr std::size_t kChunkPixels = 16'384U;
  const std::span pixel_bytes(image.pixels);
  if (sixteen) {
    std::vector<std::uint16_t> input(kChunkPixels * 3U);
    std::vector<std::uint16_t> output(kChunkPixels * 3U);
    for (std::size_t offset = 0; offset < pixel_count; offset += kChunkPixels) {
      const auto chunk_pixels = std::min(kChunkPixels, pixel_count - offset);
      const auto sample_count = chunk_pixels * 3U;
      for (std::size_t i = 0; i < sample_count; ++i) {
        input.at(i) =
          read_u16(pixel_bytes.subspan(((offset * 3U) + i) * detail::kBytesPerU16, detail::kBytesPerU16));
      }
      cmsDoTransform(transform, input.data(), output.data(), static_cast<cmsUInt32Number>(chunk_pixels));
      for (std::size_t i = 0; i < sample_count; ++i) {
        write_u16(pixel_bytes.subspan(((offset * 3U) + i) * detail::kBytesPerU16, detail::kBytesPerU16),
                  output.at(i));
      }
    }
  } else {
    std::vector<std::uint8_t> input(kChunkPixels * 3U);
    std::vector<std::uint8_t> output(kChunkPixels * 3U);
    for (std::size_t offset = 0; offset < pixel_count; offset += kChunkPixels) {
      const auto chunk_pixels = std::min(kChunkPixels, pixel_count - offset);
      const auto sample_count = chunk_pixels * 3U;
      for (std::size_t i = 0; i < sample_count; ++i) {
        input.at(i) = u8(detail::precondition_at(pixel_bytes, (offset * 3U) + i));
      }
      cmsDoTransform(transform, input.data(), output.data(), static_cast<cmsUInt32Number>(chunk_pixels));
      for (std::size_t i = 0; i < sample_count; ++i) {
        detail::precondition_at(pixel_bytes, (offset * 3U) + i) = b8(output.at(i));
      }
    }
  }

  cmsDeleteTransform(transform);
  cmsCloseProfile(source);
  cmsCloseProfile(target);
  return {};
}

auto apply_tone_levels(Image& image, const std::array<ChannelTone, 3>& tones) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (image.format == PixelFormat::binary1) {
    return {};
  }
  for (const auto& [shadow_input, highlight_input, shadow_output, highlight_output, gamma] : tones) {
    if (!std::isfinite(shadow_input) || !std::isfinite(highlight_input) || !std::isfinite(shadow_output) ||
        !std::isfinite(highlight_output) || !std::isfinite(gamma) || shadow_input < 0.0 ||
        highlight_input > 1.0 || highlight_input <= shadow_input || shadow_output < 0.0 ||
        highlight_output > 1.0 || highlight_output <= shadow_output || !(gamma > 0.0)) {
      return std::unexpected(
        make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_TONE_LEVELS_INVALID));
    }
  }
  const auto is_identity = [](const ChannelTone& channel) -> bool {
    return channel.shadow_input == 0.0 && channel.highlight_input == 1.0 && channel.shadow_output == 0.0 &&
           channel.highlight_output == 1.0 && channel.gamma == 1.0;
  };
  if (is_identity(tones.front()) && is_identity(std::get<1>(tones)) && is_identity(tones.back())) {
    return {};
  }

  const auto channel_count = channels(image.format);
  const bool rgb = is_rgb(image.format);
  if (is_16(image.format)) {
    std::array<Lut16, 3> lut{};
    for (std::uint32_t c = 0; c < channel_count; ++c) {
      const auto& [shadow_input, highlight_input, shadow_output, highlight_output, gamma] =
        tone_for_channel(tones, rgb, c);
      auto& channel_lut = lut.at(c);
      channel_lut.resize(detail::kU16ValueCount);
      for (std::size_t i = 0; i < channel_lut.size(); ++i) {
        const double value = static_cast<double>(i) / detail::kU16MaxReal;
        double normalized = (value - shadow_input) / (highlight_input - shadow_input);
        normalized = std::clamp(normalized, 0.0, 1.0);
        if (gamma != 1.0) {
          normalized = std::pow(normalized, 1.0 / gamma);
        }
        const double output = shadow_output + (normalized * (highlight_output - shadow_output));
        channel_lut.at(i) = clamp_u16(std::clamp(output, 0.0, 1.0) * detail::kU16MaxReal);
      }
    }
    map_channel_lut16(image, lut, channel_count);
  } else {
    std::array<Lut8, 3> lut{};
    for (std::uint32_t c = 0; c < channel_count; ++c) {
      const auto& [shadow_input, highlight_input, shadow_output, highlight_output, gamma] =
        tone_for_channel(tones, rgb, c);
      auto& channel_lut = lut.at(c);
      for (std::size_t i = 0; i < channel_lut.size(); ++i) {
        const double value = static_cast<double>(i) / detail::kU8MaxReal;
        double normalized = (value - shadow_input) / (highlight_input - shadow_input);
        normalized = std::clamp(normalized, 0.0, 1.0);
        if (gamma != 1.0) {
          normalized = std::pow(normalized, 1.0 / gamma);
        }
        const double output = shadow_output + (normalized * (highlight_output - shadow_output));
        channel_lut.at(i) = clamp_u8(std::clamp(output, 0.0, 1.0) * detail::kU8MaxReal);
      }
    }
    map_channel_lut8(image, lut, channel_count);
  }
  return {};
}

auto apply_color_adjustments(Image& image, const ColorAdjustments& adjustments) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (image.format == PixelFormat::binary1) {
    return {};
  }
  const auto in_range = [](const double value) -> bool {
    return std::isfinite(value) && value >= -1.0 && value <= 1.0;
  };
  if (!in_range(adjustments.brightness) || !in_range(adjustments.contrast) ||
      !in_range(adjustments.saturation) || !std::ranges::all_of(adjustments.color_balance, in_range)) {
    return std::unexpected(
      make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_COLOR_ADJUSTMENTS_INVALID));
  }
  if (adjustments.brightness == 0.0 && adjustments.contrast == 0.0 && adjustments.saturation == 0.0 &&
      adjustments.color_balance == std::array{0.0, 0.0, 0.0}) {
    return {};
  }
  switch (image.format) {
  case PixelFormat::gray8:
    apply_color_adjustments_typed<PixelFormat::gray8>(image, adjustments);
    break;
  case PixelFormat::rgb8:
    apply_color_adjustments_typed<PixelFormat::rgb8>(image, adjustments);
    break;
  case PixelFormat::gray16:
    apply_color_adjustments_typed<PixelFormat::gray16>(image, adjustments);
    break;
  case PixelFormat::rgb16:
    apply_color_adjustments_typed<PixelFormat::rgb16>(image, adjustments);
    break;
  case PixelFormat::binary1:
    break;
  }
  return {};
}

auto apply_descreen(Image& image, const double strength) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!std::isfinite(strength) || strength < 0.0 || strength > 1.0) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_DESCREEN_STRENGTH_INVALID,
                                            strength,
                                            0.0,
                                            1.0,
                                            true));
  }
  if (strength == 0.0 || image.format == PixelFormat::binary1) {
    return {};
  }
  apply_median_filter<MedianFilterMode::descreen>(image, MedianBlend{.strength = strength});
  return {};
}

auto apply_grain_reduction(Image& image, const double strength) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!std::isfinite(strength) || strength < 0.0 || strength > 1.0) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_GRAIN_REDUCTION_STRENGTH_INVALID,
                                            strength,
                                            0.0,
                                            1.0,
                                            true));
  }
  if (strength == 0.0) {
    return {};
  }
  switch (image.format) {
  case PixelFormat::gray8:
    apply_grain_reduction_typed<PixelFormat::gray8>(image, strength);
    break;
  case PixelFormat::rgb8:
    apply_grain_reduction_typed<PixelFormat::rgb8>(image, strength);
    break;
  case PixelFormat::gray16:
    apply_grain_reduction_typed<PixelFormat::gray16>(image, strength);
    break;
  case PixelFormat::rgb16:
    apply_grain_reduction_typed<PixelFormat::rgb16>(image, strength);
    break;
  case PixelFormat::binary1:
    break;
  }
  return {};
}

auto apply_dust_removal(Image& image, const double strength) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!std::isfinite(strength) || strength < 0.0 || strength > 1.0) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_DUST_REMOVAL_STRENGTH_INVALID,
                                            strength,
                                            0.0,
                                            1.0,
                                            true));
  }
  if (strength == 0.0 || image.format == PixelFormat::binary1) {
    return {};
  }
  const double threshold = 0.18 - (0.12 * strength);
  apply_median_filter<MedianFilterMode::dust_removal>(
    image, MedianBlend{.strength = strength, .threshold = threshold});
  return {};
}

auto apply_backlight_correction(Image& image, const double strength) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!std::isfinite(strength) || strength < 0.0 || strength > 1.0) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_BACKLIGHT_CORRECTION_STRENGTH_INVALID,
                                            strength,
                                            0.0,
                                            1.0,
                                            true));
  }
  if (strength == 0.0 || image.format == PixelFormat::binary1) {
    return {};
  }
  const std::size_t total_pixels = static_cast<std::size_t>(image.width) * image.height;
  const std::size_t step = std::max<std::size_t>(1, total_pixels / 65536U);
  double sum = 0.0;
  std::size_t count = 0;
  for (std::size_t pixel = 0; pixel < total_pixels; pixel += step) {
    const auto y = static_cast<std::uint32_t>(pixel / image.width);
    const auto x = static_cast<std::uint32_t>(pixel % image.width);
    const auto row = image.row(y);
    if (is_rgb(image.format)) {
      const std::size_t base = static_cast<std::size_t>(x) * 3U;
      sum += (detail::kRec709LumaRed * sample_to_unit(row, base, image.format)) +
             (detail::kRec709LumaGreen * sample_to_unit(row, base + 1, image.format)) +
             (detail::kRec709LumaBlue * sample_to_unit(row, base + 2, image.format));
    } else {
      sum += sample_to_unit(row, x, image.format);
    }
    ++count;
  }
  if (count == 0) {
    return {};
  }
  const double mean = sum / static_cast<double>(count);
  if (!(mean > 0.0) || mean >= detail::kBacklightCorrectionMeanLimit) {
    return {};
  }
  const double exponent = std::clamp(
    std::log(detail::kBacklightCorrectionMeanLimit) / std::log(mean), detail::kBacklightExponentMin, 1.0);
  if (is_16(image.format)) {
    Lut16 lut(detail::kU16ValueCount);
    for (std::size_t i = 0; i < lut.size(); ++i) {
      const double value = static_cast<double>(i) / detail::kU16MaxReal;
      const double corrected = std::pow(std::max(value, 1.0e-6), exponent);
      lut.at(i) = clamp_u16((value + (strength * (corrected - value))) * detail::kU16MaxReal);
    }
    map_uniform_lut16(image, lut);
  } else {
    Lut8 lut{};
    for (std::size_t i = 0; i < lut.size(); ++i) {
      const double value = static_cast<double>(i) / detail::kU8MaxReal;
      const double corrected = std::pow(std::max(value, 1.0e-6), exponent);
      lut.at(i) = clamp_u8((value + (strength * (corrected - value))) * detail::kU8MaxReal);
    }
    map_uniform_lut8(image, lut);
  }
  return {};
}

auto apply_auto_exposure(Image& image, const double strength) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!std::isfinite(strength) || strength < 0.0 || strength > 1.0) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_AUTO_EXPOSURE_STRENGTH_INVALID,
                                            strength,
                                            0.0,
                                            1.0,
                                            true));
  }
  if (strength == 0.0 || image.format == PixelFormat::binary1) {
    return {};
  }
  const std::size_t total_pixels = static_cast<std::size_t>(image.width) * image.height;
  const std::size_t step = std::max<std::size_t>(1, total_pixels / 65536U);
  std::vector<double> samples;
  samples.reserve(std::min<std::size_t>(total_pixels, detail::kAutoExposureSampleLimit));
  for (std::size_t pixel = 0; pixel < total_pixels; pixel += step) {
    const auto y = static_cast<std::uint32_t>(pixel / image.width);
    const auto x = static_cast<std::uint32_t>(pixel % image.width);
    const auto row = image.row(y);
    if (is_rgb(image.format)) {
      const std::size_t base = static_cast<std::size_t>(x) * 3U;
      samples.push_back((detail::kRec709LumaRed * sample_to_unit(row, base, image.format)) +
                        (detail::kRec709LumaGreen * sample_to_unit(row, base + 1, image.format)) +
                        (detail::kRec709LumaBlue * sample_to_unit(row, base + 2, image.format)));
    } else {
      samples.push_back(sample_to_unit(row, x, image.format));
    }
  }
  if (samples.size() < 2) {
    return {};
  }
  std::ranges::sort(samples);
  const double low = samples.at(samples.size() / 100U);
  const double high = samples.at(samples.size() - 1U - (samples.size() / 100U));
  if (!(high - low > detail::kAutoExposureMinRange)) {
    return {};
  }
  const double scale = 1.0 / (high - low);
  if (is_16(image.format)) {
    Lut16 lut(detail::kU16ValueCount);
    for (std::size_t i = 0; i < lut.size(); ++i) {
      const double original = static_cast<double>(i) / detail::kU16MaxReal;
      const double stretched = std::clamp((original - low) * scale, 0.0, 1.0);
      lut.at(i) = clamp_u16((original + (strength * (stretched - original))) * detail::kU16MaxReal);
    }
    map_uniform_lut16(image, lut);
  } else {
    Lut8 lut{};
    for (std::size_t i = 0; i < lut.size(); ++i) {
      const double original = static_cast<double>(i) / detail::kU8MaxReal;
      const double stretched = std::clamp((original - low) * scale, 0.0, 1.0);
      lut.at(i) = clamp_u8((original + (strength * (stretched - original))) * detail::kU8MaxReal);
    }
    map_uniform_lut8(image, lut);
  }
  return {};
}

auto apply_color_restoration(Image& image, const double strength) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!std::isfinite(strength) || strength < 0.0 || strength > 1.0) {
    return std::unexpected(make_range_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                            SCANNER_DIAGNOSTIC_COLOR_RESTORATION_STRENGTH_INVALID,
                                            strength,
                                            0.0,
                                            1.0,
                                            true));
  }
  if (strength == 0.0 || !is_rgb(image.format)) {
    return {};
  }
  const std::size_t total_pixels = static_cast<std::size_t>(image.width) * image.height;
  const std::size_t step = std::max<std::size_t>(1, total_pixels / 65536U);
  std::array<double, 3> sums{};
  std::size_t count = 0;
  for (std::size_t pixel = 0; pixel < total_pixels; pixel += step) {
    const auto y = static_cast<std::uint32_t>(pixel / image.width);
    const auto x = static_cast<std::uint32_t>(pixel % image.width);
    const auto row = image.row(y);
    const std::size_t base = static_cast<std::size_t>(x) * 3U;
    const std::array values{
      sample_to_unit(row, base, image.format),
      sample_to_unit(row, base + 1, image.format),
      sample_to_unit(row, base + 2, image.format),
    };
    if (const double luma = (detail::kRec709LumaRed * std::get<0>(values)) +
                            (detail::kRec709LumaGreen * std::get<1>(values)) +
                            (detail::kRec709LumaBlue * std::get<2>(values));
        luma > detail::kColorRestorationLumaThreshold) {
      for (std::size_t channel = 0; channel < values.size(); ++channel) {
        sums.at(channel) += values.at(channel);
      }
      ++count;
    }
  }
  if (count == 0) {
    return {};
  }
  const double target = (sums.front() + std::get<1>(sums) + sums.back()) / (3.0 * static_cast<double>(count));
  std::array<double, 3> gains{};
  for (std::size_t c = 0; c < 3; ++c) {
    const double mean = sums.at(c) / static_cast<double>(count);
    gains.at(c) =
      mean > detail::kUnitValueFloor
        ? std::clamp(target / mean, detail::kColorRestorationGainMin, detail::kColorRestorationGainMax)
        : 1.0;
  }
  if (image.format == PixelFormat::rgb16) {
    std::array<Lut16, 3> lut{};
    for (std::size_t c = 0; c < 3; ++c) {
      const double gain = 1.0 + (strength * (gains.at(c) - 1.0));
      auto& channel_lut = lut.at(c);
      channel_lut.resize(detail::kU16ValueCount);
      for (std::size_t i = 0; i < channel_lut.size(); ++i) {
        const double value = static_cast<double>(i) / detail::kU16MaxReal;
        channel_lut.at(i) = clamp_u16(std::clamp(value * gain, 0.0, 1.0) * detail::kU16MaxReal);
      }
    }
    map_channel_lut16(image, lut, 3U);
  } else {
    std::array<Lut8, 3> lut{};
    for (std::size_t c = 0; c < 3; ++c) {
      const double gain = 1.0 + (strength * (gains.at(c) - 1.0));
      auto& channel_lut = lut.at(c);
      for (std::size_t i = 0; i < channel_lut.size(); ++i) {
        const double value = static_cast<double>(i) / detail::kU8MaxReal;
        channel_lut.at(i) = clamp_u8(std::clamp(value * gain, 0.0, 1.0) * detail::kU8MaxReal);
      }
    }
    map_channel_lut8(image, lut, 3U);
  }
  return {};
}

auto apply_auto_document_enhancement(Image& image, const double strength) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (!std::isfinite(strength) || strength < 0.0 || strength > 1.0) {
    return std::unexpected(make_range_error(
      SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_ADE_STRENGTH_INVALID, strength, 0.0, 1.0, true));
  }
  if (strength == 0.0) {
    return {};
  }
  if (const auto exposure = apply_auto_exposure(image, strength); !exposure) {
    return exposure;
  }
  return apply_color_restoration(image, strength);
}

auto convert_to_grayscale(Image& image) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (image.format == PixelFormat::gray8 || image.format == PixelFormat::gray16) {
    return {};
  }
  if (image.format == PixelFormat::binary1) {
    return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                            SCANNER_DIAGNOSTIC_BINARY_ALREADY_SINGLE_CHANNEL,
                                            image.width,
                                            image.height,
                                            1,
                                            1));
  }
  if (!is_rgb(image.format)) {
    return std::unexpected(make_image_error(SCANNER_STATUS_NOT_SUPPORTED,
                                            SCANNER_DIAGNOSTIC_GRAYSCALE_CONVERSION_REQUIRES_RGB,
                                            image.width,
                                            image.height,
                                            channels(image.format),
                                            0));
  }
  const bool sixteen = image.format == PixelFormat::rgb16;
  const auto output_format = sixteen ? PixelFormat::gray16 : PixelFormat::gray8;
  auto output = make_image(image.width, image.height, output_format);
  if (!output) {
    return std::unexpected(output.error());
  }
  for (std::uint32_t y = 0; y < image.height; ++y) {
    const auto source_row = image.row(y);
    auto const destination_row = output->row(y);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      const std::size_t base = static_cast<std::size_t>(x) * 3U;
      if (sixteen) {
        const auto r = read_u16(source_row.subspan(base * detail::kBytesPerU16, detail::kBytesPerU16));
        const auto g = read_u16(source_row.subspan((base + 1U) * detail::kBytesPerU16, detail::kBytesPerU16));
        const auto b = read_u16(source_row.subspan((base + 2U) * detail::kBytesPerU16, detail::kBytesPerU16));
        const auto weighted = ((detail::kFixedLumaRedWeight * static_cast<std::uint32_t>(r)) +
                               (detail::kFixedLumaGreenWeight * static_cast<std::uint32_t>(g)) +
                               (detail::kFixedLumaBlueWeight * static_cast<std::uint32_t>(b))) >>
                              detail::kFixedLumaShift;
        const auto destination_offset = static_cast<std::size_t>(x) * detail::kBytesPerU16;
        write_u16(destination_row.subspan(destination_offset, detail::kBytesPerU16),
                  static_cast<std::uint16_t>(weighted));
      } else {
        const auto r = static_cast<std::uint32_t>(u8(detail::precondition_at(source_row, base)));
        const auto g = static_cast<std::uint32_t>(u8(detail::precondition_at(source_row, base + 1U)));
        const auto b = static_cast<std::uint32_t>(u8(detail::precondition_at(source_row, base + 2U)));
        detail::precondition_at(destination_row, x) = b8(
          static_cast<std::uint8_t>(((detail::kFixedLumaRedWeight * r) + (detail::kFixedLumaGreenWeight * g) +
                                     (detail::kFixedLumaBlueWeight * b)) >>
                                    detail::kFixedLumaShift));
      }
    }
  }
  image = std::move(*output);
  return {};
}

auto convert_to_binary(Image& image, const bool ordered) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (image.format == PixelFormat::binary1) {
    return {};
  }

  auto binary = make_image(image.width, image.height, PixelFormat::binary1);
  if (!binary) {
    return std::unexpected(binary.error());
  }

  const auto channel_count = channels(image.format);
  const auto sample_unit = [](const double v) -> double { return std::clamp(v, 0.0, 1.0); };
  const bool rgb = is_rgb(image.format);
  const auto error_count = detail::checked_add_size(static_cast<std::size_t>(image.width), 2U);
  if (!error_count) {
    return std::unexpected(make_image_error(SCANNER_STATUS_IMAGE,
                                            SCANNER_DIAGNOSTIC_IMAGE_SIZE_OVERFLOW,
                                            image.width,
                                            image.height,
                                            channel_count,
                                            0));
  }
  std::vector errors(*error_count, 0.0);
  std::vector next_errors(*error_count, 0.0);

  for (std::uint32_t y = 0; y < image.height; ++y) {
    auto const src_row = image.row(y);
    auto const dst_row = binary->row(y);
    if (ordered) {
      std::ranges::fill(errors, 0.0);
    }
    std::ranges::fill(next_errors, 0.0);
    auto errors_read = std::next(errors.begin());
    auto errors_write = std::next(errors.begin(), 2);
    auto next_left = next_errors.begin();
    auto next_center = std::next(next_errors.begin());
    auto next_right = std::next(next_errors.begin(), 2);
    for (std::uint32_t x = 0; x < image.width; ++x) {
      double value = 0.0;
      if (rgb) {
        const std::size_t base = static_cast<std::size_t>(x) * 3;
        value = (detail::kRec709LumaRed * sample_to_unit(src_row, base, image.format)) +
                (detail::kRec709LumaGreen * sample_to_unit(src_row, base + 1, image.format)) +
                (detail::kRec709LumaBlue * sample_to_unit(src_row, base + 2, image.format));
      } else {
        value = sample_to_unit(src_row, static_cast<std::size_t>(x) * channel_count, image.format);
      }
      value = sample_unit(value + (ordered ? 0.0 : *errors_read));
      double threshold = detail::kBinaryThreshold;
      if (ordered) {
        threshold = ordered_dither_threshold(PixelPosition{.x = x, .y = y});
      }
      const bool bit = value >= threshold;
      if (bit) {
        auto& destination = detail::precondition_at(dst_row, x / detail::kBitsPerByte);
        destination =
          static_cast<Byte>(u8(destination) | static_cast<std::uint8_t>(detail::kPackedBitHighMask >>
                                                                        (x & detail::kPackedBitIndexMask)));
      }
      if (!ordered) {
        const double quantized = bit ? 1.0 : 0.0;
        const double error = value - quantized;
        *errors_write += error * detail::kFloydSteinbergRight;
        *next_left += error * detail::kFloydSteinbergDownLeft;
        *next_center += error * detail::kFloydSteinbergDown;
        *next_right += error * detail::kFloydSteinbergDownRight;
      }
      ++errors_read;
      ++errors_write;
      ++next_left;
      ++next_center;
      ++next_right;
    }
    if (!ordered) {
      errors = next_errors;
    }
  }
  image = std::move(*binary);
  return {};
}

namespace {

[[nodiscard]] auto apply_geometry_pipeline_stage(Image& image, const PipelineOptions& options)
  -> Result<void> {
  if (auto output_size = pipeline_output_size(image.width, image.height, options.geometry); !output_size) {
    return std::unexpected(output_size.error());
  }
  if (const auto crop_result = apply_crop(image, options.geometry.crop); !crop_result) {
    return std::unexpected(crop_result.error());
  }
  if (options.geometry.output_width != 0 || options.geometry.output_height != 0) {
    if (const auto resize_result = apply_resize(
          image, options.geometry.output_width, options.geometry.output_height, options.geometry.scale_mode);
        !resize_result) {
      return std::unexpected(resize_result.error());
    }
  }
  return {};
}

[[nodiscard]] auto apply_color_pipeline_stage(Image& image, const PipelineOptions& options) -> Result<void> {
  if (options.color_matrix) {
    if (const auto result = apply_color_matrix(image, *options.color_matrix); !result) {
      return std::unexpected(result.error());
    }
  }
  if (!options.icc_profile.empty()) {
    if (const auto result = apply_icc_profile(image, options.icc_profile, options.icc_rendering_intent);
        !result) {
      return std::unexpected(result.error());
    }
  }
  return {};
}

[[nodiscard]] auto apply_enhancement_pipeline_stage(Image& image, const PipelineOptions& options)
  -> Result<void> {
  if (const auto result = apply_background_normalization(image, options.enhancement.background_normalization);
      !result) {
    return std::unexpected(result.error());
  }
  if (options.enhancement.auto_exposure != 0.0) {
    if (const auto result = apply_auto_exposure(image, options.enhancement.auto_exposure); !result) {
      return std::unexpected(result.error());
    }
  }
  if (options.enhancement.backlight_correction != 0.0) {
    if (const auto result = apply_backlight_correction(image, options.enhancement.backlight_correction);
        !result) {
      return std::unexpected(result.error());
    }
  }
  if (options.enhancement.color_restoration != 0.0) {
    if (const auto result = apply_color_restoration(image, options.enhancement.color_restoration); !result) {
      return std::unexpected(result.error());
    }
  }
  if (options.enhancement.ade != 0.0) {
    if (const auto result = apply_auto_document_enhancement(image, options.enhancement.ade); !result) {
      return std::unexpected(result.error());
    }
  }
  if (options.enhancement.descreen != 0.0) {
    if (const auto result = apply_descreen(image, options.enhancement.descreen); !result) {
      return std::unexpected(result.error());
    }
  }
  if (options.enhancement.dust_removal != 0.0) {
    if (const auto result = apply_dust_removal(image, options.enhancement.dust_removal); !result) {
      return std::unexpected(result.error());
    }
  }
  if (options.enhancement.grain_reduction != 0.0) {
    if (const auto result = apply_grain_reduction(image, options.enhancement.grain_reduction); !result) {
      return std::unexpected(result.error());
    }
  }
  return {};
}

[[nodiscard]] auto apply_tonal_pipeline_stage(Image& image, const PipelineOptions& options) -> Result<void> {
  if (const auto gamma_result = apply_gamma(image, options.gamma); !gamma_result) {
    return std::unexpected(gamma_result.error());
  }
  if (const auto tone_result = apply_tone_levels(image, options.tone); !tone_result) {
    return std::unexpected(tone_result.error());
  }
  if (const auto color_result = apply_color_adjustments(image, options.color_adjustments); !color_result) {
    return std::unexpected(color_result.error());
  }
  if (const auto sharpen_result = apply_unsharp_mask(image, options.unsharp_amount, options.unsharp_radius);
      !sharpen_result) {
    return std::unexpected(sharpen_result.error());
  }
  if (options.output_color_mode == ColorMode::grayscale) {
    if (const auto gray_result = convert_to_grayscale(image); !gray_result) {
      return std::unexpected(gray_result.error());
    }
  }
  if (options.output_color_mode == ColorMode::binary) {
    if (const auto binary_result = convert_to_binary(image, options.ordered_dither); !binary_result) {
      return std::unexpected(binary_result.error());
    }
  }
  return {};
}

} // namespace

auto apply_image_pipeline(Image image, const PipelineOptions& options) -> Result<Image> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (options.dark_levels.has_value() != options.white_levels.has_value()) {
    return std::unexpected(
      make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_DARK_WHITE_LEVELS_PAIR_REQUIRED));
  }
  if (options.dark_levels) {
    if (const auto result = apply_calibration(image, *options.dark_levels, *options.white_levels); !result) {
      return std::unexpected(result.error());
    }
  }
  if (options.calibration_enabled && options.shading_map) {
    if (const auto result = apply_shading_map(image, *options.shading_map, options.calibration_strength);
        !result) {
      return std::unexpected(result.error());
    }
  }
  if (const auto result = apply_geometry_pipeline_stage(image, options); !result) {
    return std::unexpected(result.error());
  }
  if (const auto result = apply_color_pipeline_stage(image, options); !result) {
    return std::unexpected(result.error());
  }
  if (const auto result = apply_enhancement_pipeline_stage(image, options); !result) {
    return std::unexpected(result.error());
  }
  if (const auto result = apply_tonal_pipeline_stage(image, options); !result) {
    return std::unexpected(result.error());
  }
  return image;
}

} // namespace scanner::core
