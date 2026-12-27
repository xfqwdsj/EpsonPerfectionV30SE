#include "scanner/core/detail/image_math.hpp"
#include "scanner/core/detail/numeric.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/image.hpp"
#include "scanner/core/image_pipeline.hpp"
#include "scanner/scanner_diagnostics.h"

#include <csetjmp>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <ios>
#include <limits>
#include <ostream>
#include <png.h>
#include <pngconf.h>
#include <span>
#include <string>
#include <vector>

namespace scanner::core {
namespace {

[[nodiscard]] auto to_u8(const std::byte b) noexcept -> std::uint8_t {
  return std::to_integer<std::uint8_t>(b);
}

struct PngStreamContext {
  std::ostream* output{};
  bool ok{true};
};

// libpng's png_rw_ptr callback requires non-const png_struct and png_byte pointers.
// ReSharper disable once CppParameterMayBeConstPtrOrRef
void png_write_callback(
  png_struct* const png, // NOLINT(misc-const-correctness)
                         // ReSharper disable once CppParameterMayBeConstPtrOrRef
  png_byte* const data,  // NOLINT(misc-const-correctness,readability-non-const-parameter)
  const png_size_t length) {
  auto* const context = static_cast<PngStreamContext*>(png_get_io_ptr(png));
  if (context == nullptr || context->output == nullptr) {
    png_error(png, "scanner PNG output stream is null");
    return;
  }
  // libpng exposes unsigned bytes while std::ostream writes char bytes.
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
  const auto* const output_bytes = reinterpret_cast<const char*>(data);
  context->output->write(output_bytes, static_cast<std::streamsize>(length));
  if (!*context->output) {
    context->ok = false;
    png_error(png, "scanner PNG output stream write failed");
  }
}

// libpng's png_flush_ptr callback requires a non-const png_struct pointer.
// ReSharper disable once CppParameterMayBeConstPtrOrRef
void png_flush_callback(png_struct* const png) { // NOLINT(misc-const-correctness)
  if (const auto* const context = static_cast<const PngStreamContext*>(png_get_io_ptr(png));
      context != nullptr && context->output != nullptr) {
    context->output->flush();
  }
}

struct PngWriteHandle {
  png_structp png{};
  png_infop info{};

  PngWriteHandle() = default;
  PngWriteHandle(const PngWriteHandle&) = delete;
  auto operator=(const PngWriteHandle&) -> PngWriteHandle& = delete;
  PngWriteHandle(PngWriteHandle&&) = delete;
  auto operator=(PngWriteHandle&&) -> PngWriteHandle& = delete;

  ~PngWriteHandle() noexcept {
    if (png != nullptr) {
      png_destroy_write_struct(&png, info != nullptr ? &info : nullptr);
    }
  }
};

[[nodiscard]] auto write_png_payload(png_struct* const png,
                                     png_info* const info,
                                     const std::uint32_t width,
                                     const std::uint32_t height,
                                     const int bit_depth,
                                     const int color_type,
                                     const std::span<const std::byte> icc_profile,
                                     png_byte** const rows,
                                     std::ostream& output) -> bool {
  PngStreamContext context{.output = &output, .ok = true};
  // libpng's C API reports errors through longjmp; all non-trivial objects are prepared by the caller.
  // NOLINTNEXTLINE(cert-err52-cpp,modernize-avoid-setjmp-longjmp): libpng requires setjmp/longjmp.
  if (setjmp(png_jmpbuf(png)) != 0) {
    return false;
  }
  png_set_write_fn(png, &context, png_write_callback, png_flush_callback);
  png_set_IHDR(png,
               info,
               width,
               height,
               bit_depth,
               color_type,
               PNG_INTERLACE_NONE,
               PNG_COMPRESSION_TYPE_DEFAULT,
               PNG_FILTER_TYPE_DEFAULT);
  if (!icc_profile.empty()) {
    // libpng accepts unsigned-byte profiles while our buffer uses std::byte.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const auto* const profile_bytes = reinterpret_cast<png_const_bytep>(icc_profile.data());
    png_set_iCCP(png, info, "scanner-core", 0, profile_bytes, static_cast<png_uint_32>(icc_profile.size()));
  }
  png_write_info(png, info);
  png_write_image(png, rows);
  png_write_end(png, info);
  return context.ok && static_cast<bool>(output);
}

[[nodiscard]] auto lower_extension(const std::filesystem::path& path) -> std::string {
  std::string ext = path.extension().string();
  for (char& c : ext) {
    if (c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }
  return ext;
}

} // namespace

auto output_format_from_path(const std::filesystem::path& path) -> Result<OutputFormat> {
  const std::string ext = lower_extension(path);
  if (ext == ".png") {
    return OutputFormat::png;
  }
  if (ext == ".ppm") {
    return OutputFormat::ppm;
  }
  if (ext == ".pgm") {
    return OutputFormat::pgm;
  }
  return std::unexpected(
    make_error(SCANNER_STATUS_NOT_SUPPORTED, SCANNER_DIAGNOSTIC_UNSUPPORTED_OUTPUT_EXTENSION));
}

auto encode_pnm(const Image& image, std::ostream& output, const OutputFormat format) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (format == OutputFormat::png) {
    return std::unexpected(
      make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_CODEC_FORMAT_INVALID));
  }
  if (format == OutputFormat::ppm && image.format != PixelFormat::rgb8 &&
      image.format != PixelFormat::rgb16) {
    return std::unexpected(make_error(SCANNER_STATUS_IMAGE, SCANNER_DIAGNOSTIC_PNM_REQUIRES_RGB));
  }
  if (format == OutputFormat::pgm &&
      (image.format == PixelFormat::rgb8 || image.format == PixelFormat::rgb16)) {
    return std::unexpected(make_error(SCANNER_STATUS_IMAGE, SCANNER_DIAGNOSTIC_PNM_REQUIRES_GRAY_OR_BINARY));
  }

  const bool is_ppm = format == OutputFormat::ppm;
  const bool sixteen = image.format == PixelFormat::gray16 || image.format == PixelFormat::rgb16;
  output << (is_ppm ? "P6\n" : "P5\n") << image.width << ' ' << image.height << '\n'
         << (sixteen ? detail::kU16Max : detail::kU8Max) << '\n';
  if (!output) {
    return std::unexpected(make_error(SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_PNM_HEADER_WRITE_FAILED));
  }

  for (std::uint32_t y = 0; y < image.height; ++y) {
    const auto row = image.row(y);
    if (image.format == PixelFormat::binary1) {
      std::vector<char> bytes(image.width);
      auto byte_output = bytes.begin();
      for (std::uint32_t x = 0; x < image.width; ++x) {
        const auto packed =
          static_cast<std::uint32_t>(to_u8(detail::precondition_at(row, x / detail::kBitsPerByte)));
        const bool set =
          ((packed >> (detail::kPackedBitIndexMask - (x & detail::kPackedBitIndexMask))) & 1U) != 0;
        *byte_output++ = set ? static_cast<char>(detail::kU8Max) : static_cast<char>(0);
      }
      output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    } else if (sixteen) {
      std::vector<char> bytes(row.size());
      auto byte_output = bytes.begin();
      auto source_byte = row.begin();
      while (source_byte != row.end()) {
        const auto low = *source_byte++;
        const auto high = *source_byte++;
        *byte_output++ = static_cast<char>(to_u8(high));
        *byte_output++ = static_cast<char>(to_u8(low));
      }
      output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    } else {
      // std::ostream writes char bytes.
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
      const auto* const row_bytes = reinterpret_cast<const char*>(row.data());
      output.write(row_bytes, static_cast<std::streamsize>(row.size()));
    }
    if (!output) {
      return std::unexpected(make_error(SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_PNM_PIXELS_WRITE_FAILED));
    }
  }
  return {};
}

auto encode_png(const Image& image, std::ostream& output, const std::span<const std::byte> icc_profile)
  -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  if (image.width > static_cast<std::uint32_t>(std::numeric_limits<int>::max()) ||
      image.height > static_cast<std::uint32_t>(std::numeric_limits<int>::max())) {
    return std::unexpected(
      make_error(SCANNER_STATUS_IMAGE, SCANNER_DIAGNOSTIC_PNG_DIMENSIONS_LIMIT_EXCEEDED));
  }
  if (icc_profile.size() > static_cast<std::size_t>(std::numeric_limits<png_uint_32>::max())) {
    return std::unexpected(
      make_error(SCANNER_STATUS_INVALID_ARGUMENT, SCANNER_DIAGNOSTIC_ICC_PROFILE_TOO_LARGE));
  }

  int color_type = PNG_COLOR_TYPE_GRAY;
  int bit_depth = static_cast<int>(detail::kEightBitDepth);
  switch (image.format) {
  case PixelFormat::gray8:
    color_type = PNG_COLOR_TYPE_GRAY;
    bit_depth = static_cast<int>(detail::kEightBitDepth);
    break;
  case PixelFormat::gray16:
    color_type = PNG_COLOR_TYPE_GRAY;
    bit_depth = static_cast<int>(detail::kSixteenBitDepth);
    break;
  case PixelFormat::rgb8:
    color_type = PNG_COLOR_TYPE_RGB;
    bit_depth = static_cast<int>(detail::kEightBitDepth);
    break;
  case PixelFormat::rgb16:
    color_type = PNG_COLOR_TYPE_RGB;
    bit_depth = static_cast<int>(detail::kSixteenBitDepth);
    break;
  case PixelFormat::binary1:
    color_type = PNG_COLOR_TYPE_GRAY;
    bit_depth = 1;
    break;
  }

  PngWriteHandle handle;
  handle.png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  if (handle.png == nullptr) {
    return std::unexpected(
      make_error(SCANNER_STATUS_OUT_OF_MEMORY, SCANNER_DIAGNOSTIC_PNG_ALLOCATION_FAILED));
  }
  handle.info = png_create_info_struct(handle.png);
  if (handle.info == nullptr) {
    return std::unexpected(
      make_error(SCANNER_STATUS_OUT_OF_MEMORY, SCANNER_DIAGNOSTIC_PNG_ALLOCATION_FAILED));
  }

  std::vector<png_bytep> rows(image.height);
  // converted_rows owns the buffers referenced by rows; it must outlive write_png_payload.
  // ReSharper disable once CppTooWideScope
  std::vector<std::vector<png_byte>> converted_rows;
  if (image.format == PixelFormat::gray16 || image.format == PixelFormat::rgb16) {
    converted_rows.resize(image.height);
    for (std::uint32_t y = 0; y < image.height; ++y) {
      const auto source = image.row(y);
      auto& converted = converted_rows.at(y);
      converted.resize(source.size());
      auto destination = converted.begin();
      auto source_byte = source.begin();
      while (source_byte != source.end()) {
        const auto low = *source_byte++;
        const auto high = *source_byte++;
        *destination++ = to_u8(high);
        *destination++ = to_u8(low);
      }
      rows.at(y) = converted.data();
    }
  } else {
    for (std::uint32_t y = 0; y < image.height; ++y) {
      // libpng requires writable png_bytep rows even though it only reads pixels.
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      auto* const mutable_row = const_cast<std::byte*>(image.row(y).data());
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
      rows.at(y) = reinterpret_cast<png_bytep>(mutable_row);
    }
  }

  if (!write_png_payload(handle.png,
                         handle.info,
                         image.width,
                         image.height,
                         bit_depth,
                         color_type,
                         icc_profile,
                         rows.data(),
                         output)) {
    return std::unexpected(make_error(SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_PNG_ENCODE_FAILED));
  }
  return {};
}

auto write_image(const std::filesystem::path& path,
                 const Image& image,
                 const OutputFormat format,
                 const std::span<const std::byte> icc_profile) -> Result<void> {
  if (auto valid = image.validate(); !valid) {
    return std::unexpected(valid.error());
  }
  std::ofstream output(path, std::ios::binary);
  if (!output) {
    return std::unexpected(
      make_path_error(SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_OUTPUT_FILE_OPEN_FAILED, path.string()));
  }

  Result<void> result;
  if (format == OutputFormat::png) {
    result = encode_png(image, output, icc_profile);
  } else {
    result = encode_pnm(image, output, format);
  }
  if (!result) {
    return result;
  }
  output.flush();
  if (!output) {
    return std::unexpected(
      make_path_error(SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_OUTPUT_FILE_FLUSH_FAILED, path.string()));
  }
  return {};
}

} // namespace scanner::core
