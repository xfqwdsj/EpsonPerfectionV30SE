#include "test_c_api_support.hpp"
#include "test_cases.hpp"

#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "scanner/scanner_transport_support.h"
#include "test_support.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

using namespace scanner_test;

void test_c_api_image_processing() {
  constexpr std::array<std::uint8_t, 12> postprocess_input{
    100,
    200,
    50,
    10,
    20,
    30,
    250,
    250,
    250,
    0,
    0,
    0,
  };
  scanner_image_view input_view{};
  input_view.width = 2;
  input_view.height = 2;
  input_view.bit_depth = 8;
  input_view.channels = 3;
  input_view.row_stride = 6;
  input_view.pixel_format[0] = SCANNER_PIXEL_FORMAT_RGB8;
  input_view.pixels = postprocess_input.data();
  input_view.pixels_size = postprocess_input.size();
  scanner_postprocess_options postprocess{};
  EXPECT_EQ(result_status(scanner_postprocess_options_default(nullptr)), SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(result_status(scanner_postprocess_options_default(&postprocess)), SCANNER_STATUS_OK);
  EXPECT_EQ(postprocess.crop_enabled, 1U);
  EXPECT_EQ(postprocess.scale_mode, static_cast<std::uint32_t>(SCANNER_SCALE_FILL));
  EXPECT_EQ(postprocess.output_color_mode, static_cast<std::uint32_t>(SCANNER_OUTPUT_COLOR_PRESERVE));
  EXPECT_EQ(postprocess.gamma, 1.0);
  EXPECT_EQ(postprocess.unsharp_radius, 1.0);
  const scanner_defaults* defaults = scanner_defaults_get();
  EXPECT_TRUE(defaults != nullptr);
  if (defaults != nullptr) {
    EXPECT_EQ(defaults->scan.color_mode, SCANNER_COLOR_RGB);
    EXPECT_EQ(defaults->scan.bit_depth, 8U);
    EXPECT_EQ(defaults->scan.x_dpi, 300U);
    EXPECT_EQ(defaults->scan.y_dpi, 300U);
    EXPECT_EQ(defaults->scan.width, 2480U);
    EXPECT_EQ(defaults->scan.height, 3508U);
    EXPECT_EQ(defaults->scan.left, 0U);
    EXPECT_EQ(defaults->scan.top, 0U);
    EXPECT_EQ(defaults->scan.block_lines, 2U);
    EXPECT_EQ(defaults->scan.flags, static_cast<std::uint32_t>(SCANNER_SCAN_FLAG_NONE));
    EXPECT_EQ(defaults->output_target, SCANNER_OUTPUT_TARGET_SOURCE);
    EXPECT_EQ(defaults->custom_output_width, 0U);
    EXPECT_EQ(defaults->custom_output_height, 0U);
    EXPECT_EQ(defaults->processing_backend, SCANNER_PROCESSING_BACKEND_AUTO);
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
    EXPECT_EQ(defaults->transport_backend, SCANNER_TRANSPORT_BACKEND_USBSCAN);
#elif SCANNER_TRANSPORT_SUPPORTS_LIBUSB
    EXPECT_EQ(defaults->transport_backend, SCANNER_TRANSPORT_BACKEND_LIBUSB);
#else
    EXPECT_EQ(defaults->transport_backend, SCANNER_TRANSPORT_BACKEND_MOCK);
#endif
    EXPECT_EQ(defaults->remember_history, 1U);
    EXPECT_EQ(defaults->postprocess.crop_enabled, 1U);
    EXPECT_EQ(defaults->postprocess.scale_mode, static_cast<std::uint32_t>(SCANNER_SCALE_FILL));
    EXPECT_EQ(defaults->postprocess.output_color_mode, static_cast<std::uint32_t>(SCANNER_OUTPUT_COLOR_RGB));
    const auto scan_paper_id = c_string_view(std::span<const char>(defaults->scan_paper.id));
    const auto target_paper_id = c_string_view(std::span<const char>(defaults->target_paper.id));
    EXPECT_EQ(scan_paper_id, std::string_view("builtin.a4"));
    EXPECT_EQ(target_paper_id, std::string_view("builtin.a4"));
    EXPECT_TRUE(std::abs(defaults->scan_paper.width_inches - 8.267716535433071) < 1.0e-9);
    EXPECT_TRUE(std::abs(defaults->scan_paper.height_inches - 11.692913385826772) < 1.0e-9);
  }
  size_t builtin_paper_count = 0;
  const scanner_paper_defaults* builtin_papers = scanner_builtin_papers_get(&builtin_paper_count);
  EXPECT_TRUE(builtin_papers != nullptr);
  EXPECT_EQ(builtin_paper_count, std::size_t{3});
  if (builtin_papers != nullptr && builtin_paper_count == 3) {
    const std::span paper_span(builtin_papers, builtin_paper_count);
    EXPECT_EQ(c_string_view(std::span<const char>(test_at(paper_span, 0).id)),
              std::string_view("builtin.a4"));
    EXPECT_EQ(c_string_view(std::span<const char>(test_at(paper_span, 1).id)),
              std::string_view("builtin.letter"));
    EXPECT_EQ(c_string_view(std::span<const char>(test_at(paper_span, 2).id)),
              std::string_view("builtin.photo4x6"));
  }
  EXPECT_EQ(postprocess.background_normalization.enabled, 0U);
  EXPECT_EQ(postprocess.background_normalization.strength, 1.0);
  EXPECT_EQ(postprocess.background_normalization.scale, 1.0);
  EXPECT_EQ(postprocess.background_normalization.smoothing, 0.55);
  EXPECT_EQ(postprocess.background_normalization.ink_protection, 0.5);
  EXPECT_EQ(postprocess.background_normalization.color_tolerance, 0.5);
  postprocess.output_color_mode = SCANNER_OUTPUT_COLOR_GRAYSCALE;
  postprocess.crop_enabled = 0;
  scanner_image_view processed_view{};
  std::size_t processed_required = 0;
  EXPECT_EQ(result_status(scanner_image_process(
              &input_view, &postprocess, &processed_view, nullptr, 0, &processed_required)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(processed_required, std::size_t{4});
  EXPECT_EQ(processed_view.width, 2U);
  EXPECT_EQ(processed_view.height, 2U);
  EXPECT_EQ(processed_view.bit_depth, 8U);
  EXPECT_EQ(processed_view.channels, 1U);
  std::array<std::uint8_t, 4> processed_pixels{};
  EXPECT_EQ(result_status(scanner_image_process(&input_view,
                                                &postprocess,
                                                &processed_view,
                                                processed_pixels.data(),
                                                processed_pixels.size(),
                                                &processed_required)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(processed_view.pixels, processed_pixels.data());
  EXPECT_EQ(processed_view.pixels_size, std::size_t{4});
  EXPECT_EQ(processed_pixels.at(0), std::uint8_t{151});
  EXPECT_EQ(processed_pixels.at(1), std::uint8_t{20});
  EXPECT_EQ(processed_pixels.at(2), std::uint8_t{250});
  EXPECT_EQ(processed_pixels.at(3), std::uint8_t{0});

  auto binary_process_options = postprocess;
  binary_process_options.output_color_mode = SCANNER_OUTPUT_COLOR_BINARY;
  binary_process_options.ordered_dither = 1;
  scanner_image_view binary_view{};
  std::size_t binary_required = 0;
  EXPECT_EQ(result_status(scanner_image_process(
              &input_view, &binary_process_options, &binary_view, nullptr, 0, &binary_required)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(binary_required, std::size_t{2});
  EXPECT_EQ(binary_view.width, 2U);
  EXPECT_EQ(binary_view.height, 2U);
  EXPECT_EQ(binary_view.bit_depth, 1U);
  EXPECT_EQ(binary_view.channels, 1U);
  EXPECT_EQ(binary_view.row_stride, 1U);
  EXPECT_EQ(binary_view.pixel_format[0], std::uint32_t{SCANNER_PIXEL_FORMAT_BINARY1});
  std::array<std::uint8_t, 2> binary_pixels{};
  EXPECT_EQ(result_status(scanner_image_process(&input_view,
                                                &binary_process_options,
                                                &binary_view,
                                                binary_pixels.data(),
                                                binary_pixels.size(),
                                                &binary_required)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(binary_view.pixels_size, std::size_t{2});

  auto normalized_options = postprocess;
  normalized_options.background_normalization.enabled = 1;
  normalized_options.background_normalization.strength = 1.0;
  scanner_image_view normalized_view{};
  std::size_t normalized_required = 0;
  EXPECT_EQ(result_status(scanner_image_process(
              &input_view, &normalized_options, &normalized_view, nullptr, 0, &normalized_required)),
            SCANNER_STATUS_OK);
  std::array<std::uint8_t, 4> normalized_pixels{};
  EXPECT_EQ(result_status(scanner_image_process(&input_view,
                                                &normalized_options,
                                                &normalized_view,
                                                normalized_pixels.data(),
                                                normalized_pixels.size(),
                                                &normalized_required)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(normalized_view.pixels_size, std::size_t{4});

  auto invalid_normalization = postprocess;
  invalid_normalization.background_normalization.enabled = 1;
  invalid_normalization.background_normalization.strength = 1.5;
  std::array<std::uint8_t, 4> untouched_pixels{};
  EXPECT_EQ(result_status(scanner_image_process(&input_view,
                                                &invalid_normalization,
                                                &normalized_view,
                                                untouched_pixels.data(),
                                                untouched_pixels.size(),
                                                &normalized_required)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_TRUE(
    std::ranges::all_of(untouched_pixels, [](const std::uint8_t value) -> bool { return value == 0; }));

  int backend_available = -1;
  EXPECT_EQ(result_status(
              scanner_image_processing_backend_available(SCANNER_PROCESSING_BACKEND_CPU, &backend_available)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(backend_available, 1);
  EXPECT_EQ(result_status(scanner_image_processing_backend_available(SCANNER_PROCESSING_BACKEND_AUTO,
                                                                     &backend_available)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(result_status(scanner_image_processing_backend_available(SCANNER_PROCESSING_BACKEND_METAL,
                                                                     &backend_available)),
            SCANNER_STATUS_OK);
  const bool metal_backend_available = backend_available != 0;
  EXPECT_EQ(
    result_status(scanner_image_processing_backend_available(SCANNER_PROCESSING_BACKEND_CPU, nullptr)),
    SCANNER_STATUS_INVALID_ARGUMENT);

  scanner_processing_backend used_backend = SCANNER_PROCESSING_BACKEND_METAL;
  std::size_t backend_required = 0;
  EXPECT_EQ(result_status(scanner_image_process_with_backend(&input_view,
                                                             &postprocess,
                                                             &processed_view,
                                                             nullptr,
                                                             0,
                                                             &backend_required,
                                                             SCANNER_PROCESSING_BACKEND_CPU,
                                                             &used_backend)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(backend_required, std::size_t{4});
  EXPECT_EQ(used_backend, SCANNER_PROCESSING_BACKEND_AUTO);
  EXPECT_EQ(processed_view.width, 2U);
  EXPECT_EQ(processed_view.height, 2U);
  EXPECT_EQ(processed_view.pixels, nullptr);

  std::array<std::uint8_t, 4> backend_pixels{};
  used_backend = SCANNER_PROCESSING_BACKEND_AUTO;
  EXPECT_EQ(result_status(scanner_image_process_with_backend(&input_view,
                                                             &postprocess,
                                                             &processed_view,
                                                             backend_pixels.data(),
                                                             backend_pixels.size(),
                                                             &backend_required,
                                                             SCANNER_PROCESSING_BACKEND_CPU,
                                                             &used_backend)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(used_backend, SCANNER_PROCESSING_BACKEND_CPU);
  EXPECT_EQ(backend_pixels, processed_pixels);
  EXPECT_EQ(processed_view.pixels, backend_pixels.data());

  used_backend = SCANNER_PROCESSING_BACKEND_CPU;
  const auto metal_process =
    result_status(scanner_image_process_with_backend(&input_view,
                                                     &postprocess,
                                                     &processed_view,
                                                     backend_pixels.data(),
                                                     backend_pixels.size(),
                                                     &backend_required,
                                                     SCANNER_PROCESSING_BACKEND_METAL,
                                                     &used_backend));
  if (metal_backend_available) {
    EXPECT_EQ(metal_process, SCANNER_STATUS_OK);
    EXPECT_EQ(used_backend, SCANNER_PROCESSING_BACKEND_METAL);
    EXPECT_EQ(backend_pixels, processed_pixels);
  } else {
    EXPECT_EQ(metal_process, SCANNER_STATUS_NOT_SUPPORTED);
    EXPECT_EQ(used_backend, SCANNER_PROCESSING_BACKEND_AUTO);
    EXPECT_EQ(processed_view.width, 0U);
  }

  used_backend = SCANNER_PROCESSING_BACKEND_AUTO;
  EXPECT_EQ(result_status(scanner_image_process_with_backend(&input_view,
                                                             &postprocess,
                                                             &processed_view,
                                                             backend_pixels.data(),
                                                             backend_pixels.size(),
                                                             &backend_required,
                                                             SCANNER_PROCESSING_BACKEND_AUTO,
                                                             &used_backend)),
            SCANNER_STATUS_OK);
  EXPECT_EQ(used_backend,
            metal_backend_available ? SCANNER_PROCESSING_BACKEND_METAL : SCANNER_PROCESSING_BACKEND_CPU);
  EXPECT_EQ(backend_pixels, processed_pixels);

  std::array<std::uint8_t, 4> sentinel_pixels{0xAA, 0xBB, 0xCC, 0xDD};
  used_backend = SCANNER_PROCESSING_BACKEND_CPU;
  EXPECT_EQ(result_status(scanner_image_process_with_backend(&input_view,
                                                             &postprocess,
                                                             &processed_view,
                                                             sentinel_pixels.data(),
                                                             1,
                                                             &backend_required,
                                                             SCANNER_PROCESSING_BACKEND_CPU,
                                                             &used_backend)),
            SCANNER_STATUS_BUFFER_TOO_SMALL);
  EXPECT_EQ(backend_required, std::size_t{4});
  EXPECT_EQ(used_backend, SCANNER_PROCESSING_BACKEND_AUTO);
  EXPECT_EQ(processed_view.width, 0U);
  EXPECT_EQ(sentinel_pixels, (std::array<std::uint8_t, 4>{0xAA, 0xBB, 0xCC, 0xDD}));

  EXPECT_EQ(result_status(scanner_image_process_with_backend(&input_view,
                                                             &postprocess,
                                                             &processed_view,
                                                             nullptr,
                                                             1,
                                                             &backend_required,
                                                             SCANNER_PROCESSING_BACKEND_CPU,
                                                             &used_backend)),
            SCANNER_STATUS_BUFFER_TOO_SMALL);
  EXPECT_EQ(result_status(scanner_image_process_with_backend(&input_view,
                                                             &postprocess,
                                                             nullptr,
                                                             nullptr,
                                                             0,
                                                             &backend_required,
                                                             SCANNER_PROCESSING_BACKEND_CPU,
                                                             &used_backend)),
            SCANNER_STATUS_INVALID_ARGUMENT);

  postprocess.output_color_mode = 99;
  EXPECT_EQ(result_status(scanner_image_process(
              &input_view, &postprocess, &processed_view, nullptr, 0, &processed_required)),
            SCANNER_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(result_status(
              scanner_image_process(nullptr, &postprocess, &processed_view, nullptr, 0, &processed_required)),
            SCANNER_STATUS_INVALID_ARGUMENT);
}
