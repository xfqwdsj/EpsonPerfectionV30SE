#include "test_cases.hpp"
#include "test_support.hpp"

#include "scanner/core/detail/background_normalization.hpp"
#include "scanner/core/detail/image_math.hpp"
#include "scanner/core/detail/numeric.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

using namespace scanner_test;

void test_boundary_arithmetic_helpers() {
  using scanner::core::detail::background_chroma_limit;
  using scanner::core::detail::background_luma_ratio;
  using scanner::core::detail::background_tile_size;
  using scanner::core::detail::ceil_div_u32;
  using scanner::core::detail::checked_add_size;
  using scanner::core::detail::checked_gpu_element_count;
  using scanner::core::detail::clamped_tile_coordinate;
  using scanner::core::detail::clamped_tile_index;
  using scanner::core::detail::saturating_add_u32;

  constexpr auto kMax32 = std::numeric_limits<std::uint32_t>::max();
  EXPECT_EQ(ceil_div_u32(kMax32, 8U), 536'870'912U);
  EXPECT_EQ(ceil_div_u32(kMax32, kMax32), 1U);
  EXPECT_EQ(saturating_add_u32(kMax32 - 2U, 8U), kMax32);
  EXPECT_EQ(saturating_add_u32(kMax32, 1U), kMax32);

  EXPECT_EQ(clamped_tile_index(16'777'220.0F, 16'777'220U), 16'777'219U);
  EXPECT_EQ(clamped_tile_index(16'777'220.0F, 16'777'219U), 16'777'218U);
  EXPECT_EQ(clamped_tile_index(-1.0F, 5U), 0U);
  EXPECT_EQ(clamped_tile_index(std::numeric_limits<float>::quiet_NaN(), 5U), 0U);
  EXPECT_EQ(clamped_tile_coordinate(std::numeric_limits<float>::quiet_NaN(), 5U), 0.0F);
  EXPECT_EQ(background_tile_size(640U, 480U, 1.0), 8U);
  EXPECT_EQ(background_tile_size(4096U, 4096U, 1.0), 64U);
  EXPECT_EQ(background_tile_size(640U, 480U, 2.0), 16U);
  EXPECT_EQ(background_tile_size(4096U, 4096U, 2.0), 128U);
  EXPECT_EQ(background_luma_ratio(0.5F), scanner::core::detail::kBackgroundLumaRatio);
  EXPECT_TRUE(background_luma_ratio(1.0F) < background_luma_ratio(0.5F));
  EXPECT_TRUE(background_luma_ratio(0.0F) > background_luma_ratio(0.5F));
  EXPECT_EQ(background_chroma_limit(0.5F), scanner::core::detail::kBackgroundChromaLimit);
  EXPECT_TRUE(background_chroma_limit(1.0F) > background_chroma_limit(0.5F));
  EXPECT_TRUE(background_chroma_limit(0.0F) < background_chroma_limit(0.5F));

  constexpr auto wide_error_buffer = checked_add_size(static_cast<std::size_t>(kMax32), 2U);
  if constexpr (sizeof(std::size_t) > sizeof(std::uint32_t)) {
    EXPECT_TRUE(wide_error_buffer.has_value());
    if (wide_error_buffer) {
      EXPECT_EQ(*wide_error_buffer, std::size_t{4'294'967'297ULL});
    }
  } else {
    EXPECT_FALSE(wide_error_buffer.has_value());
  }
  EXPECT_FALSE(checked_add_size(std::numeric_limits<std::size_t>::max(), 1U).has_value());

  constexpr auto exact_gpu_limit = checked_gpu_element_count(1'431'655'765ULL, 3U);
  EXPECT_TRUE(exact_gpu_limit.has_value());
  if (exact_gpu_limit) {
    EXPECT_EQ(*exact_gpu_limit, static_cast<std::uint64_t>(kMax32));
  }
  EXPECT_FALSE(checked_gpu_element_count(1'431'655'766ULL, 3U).has_value());
}

void test_background_tile_refinement_contract() {
  using scanner::core::detail::BackgroundTileSample;
  using scanner::core::detail::refine_background_tiles;

  constexpr std::uint32_t kColumns = 8U;
  constexpr std::uint32_t kRows = 5U;
  constexpr std::size_t kCount = static_cast<std::size_t>(kColumns) * kRows;
  std::array<BackgroundTileSample, kCount> noisy{};
  for (std::uint32_t y = 0; y < kRows; ++y) {
    for (std::uint32_t x = 0; x < kColumns; ++x) {
      const float delta = ((x + y) & 1U) == 0U ? 0.018F : -0.018F;
      noisy.at((static_cast<std::size_t>(y) * kColumns) + x) = BackgroundTileSample{
        .red = 0.74F + delta,
        .green = 0.74F + (delta * 0.9F),
        .blue = 0.74F + (delta * 0.8F),
        .weight = 1.0F,
      };
    }
  }
  std::array<BackgroundTileSample, kCount> refined_noise{};
  refine_background_tiles(noisy, refined_noise, kColumns, kRows, 1.0F);

  const auto horizontal_variation = [](const std::array<BackgroundTileSample, kCount>& tiles) -> double {
    double sum = 0.0;
    for (std::uint32_t y = 0; y < kRows; ++y) {
      for (std::uint32_t x = 1; x < kColumns; ++x) {
        const auto& left = tiles.at((static_cast<std::size_t>(y) * kColumns) + x - 1U);
        const auto& right = tiles.at((static_cast<std::size_t>(y) * kColumns) + x);
        sum += std::abs(left.red - right.red);
      }
    }
    return sum;
  };
  const double noise_before = horizontal_variation(noisy);
  const double noise_after = horizontal_variation(refined_noise);
  EXPECT_TRUE(noise_after < noise_before * 0.55);
  bool weights_preserved = true;
  for (std::size_t i = 0; i < kCount; ++i) {
    weights_preserved = weights_preserved && (refined_noise.at(i).weight == noisy.at(i).weight);
  }
  EXPECT_TRUE(weights_preserved);

  std::array<BackgroundTileSample, kCount> edge_tiles{};
  for (std::uint32_t y = 0; y < kRows; ++y) {
    for (std::uint32_t x = 0; x < kColumns; ++x) {
      const bool light_side = x < (kColumns / 2U);
      edge_tiles.at((static_cast<std::size_t>(y) * kColumns) + x) = BackgroundTileSample{
        .red = light_side ? 0.78F : 0.46F,
        .green = light_side ? 0.76F : 0.44F,
        .blue = light_side ? 0.68F : 0.38F,
        .weight = 1.0F,
      };
    }
  }
  std::array<BackgroundTileSample, kCount> refined_edge{};
  refine_background_tiles(edge_tiles, refined_edge, kColumns, kRows, 1.0F);
  const float edge_before = edge_tiles.at(3).red - edge_tiles.at(4).red;
  const float edge_after = refined_edge.at(3).red - refined_edge.at(4).red;
  EXPECT_TRUE(edge_after > edge_before * 0.60F);

  auto missing_center = edge_tiles;
  missing_center.at((2U * kColumns) + 1U).weight = 0.0F;
  std::array<BackgroundTileSample, kCount> filled_center{};
  refine_background_tiles(missing_center, filled_center, kColumns, kRows, 1.0F);
  EXPECT_EQ(filled_center.at((2U * kColumns) + 1U).weight, 0.0F);
  EXPECT_TRUE(std::abs(filled_center.at((2U * kColumns) + 1U).red - 0.78F) < 0.01F);
}

void test_little_endian_decoders() {
  const std::array bytes16{make_byte(0x34), make_byte(0x12)};
  EXPECT_EQ(scanner::core::detail::load_u16_le(std::span(bytes16)), std::uint16_t{0x1234});

  const std::array bytes32{
    make_byte(0x78),
    make_byte(0x56),
    make_byte(0x34),
    make_byte(0x12),
  };
  EXPECT_EQ(scanner::core::detail::load_u32_le(std::span(bytes32)), 0x12345678U);
}
