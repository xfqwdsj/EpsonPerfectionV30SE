#include "scanner/core/scan_options.hpp"
#include "scanner/core/types.hpp"
#include "scanner/scanner_diagnostics.h"
#include "test_cases.hpp"
#include "test_fixtures.hpp"
#include "test_support.hpp"

#include "native_profile.hpp"
#include "scanner/core/sha256.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <ranges>
#include <span>
#include <string>
#include <vector>

using namespace scanner_test;

using scanner::core::BitDepth;
using scanner::core::ColorMode;
using scanner::core::ScanOptions;
using scanner::core::detail::NativeStep;

namespace {

auto is_plan_command(const std::vector<Byte>& write, const std::uint8_t prefix, const std::uint8_t code)
  -> bool {
  return write.size() == 2 && get_u8(write.at(0)) == prefix && get_u8(write.at(1)) == code;
}

auto bytes_equal(const std::vector<Byte>& actual, const std::initializer_list<std::uint8_t> expected)
  -> bool {
  if (actual.size() != expected.size()) {
    return false;
  }
  std::size_t index = 0;
  for (const auto value : expected) {
    if (get_u8(actual.at(index)) != value) {
      return false;
    }
    ++index;
  }
  return true;
}

auto plan_command_count(const std::vector<NativeStep>& plan, std::uint8_t prefix, std::uint8_t code)
  -> std::size_t {
  return static_cast<std::size_t>(std::ranges::count_if(plan, [prefix, code](const NativeStep& step) -> bool {
    return is_plan_command(step.write, prefix, code);
  }));
}

auto plan_payloads_after(const std::vector<NativeStep>& plan, const std::uint8_t code)
  -> std::vector<std::vector<Byte>> {
  std::vector<std::vector<Byte>> payloads;
  for (std::size_t i = 0; i + 1 < plan.size(); ++i) {
    if (is_plan_command(plan.at(i).write, 0x1E, code)) {
      payloads.push_back(plan.at(i + 1).write);
    }
  }
  return payloads;
}

struct TableUpload {
  std::vector<Byte> header;
  std::vector<Byte> payload;
};

auto plan_table_uploads(const std::vector<NativeStep>& plan) -> std::vector<TableUpload> {
  std::vector<TableUpload> uploads;
  for (std::size_t i = 0; i + 2 < plan.size(); ++i) {
    if (is_plan_command(plan.at(i).write, 0x1E, 0x84)) {
      uploads.push_back(TableUpload{.header = plan.at(i + 1).write, .payload = plan.at(i + 2).write});
    }
  }
  return uploads;
}

auto plan_e47_totals(const std::vector<NativeStep>& plan) -> std::vector<std::size_t> {
  std::vector<std::size_t> totals;
  for (const auto& [write, reads] : plan) {
    if (!is_plan_command(write, 0x1E, 0x47)) {
      continue;
    }
    std::size_t total = 0;
    for (const auto& read : reads) {
      total += read.size;
    }
    totals.push_back(total);
  }
  return totals;
}

auto plan_last_image_chunk_sizes(const std::vector<NativeStep>& plan) -> std::vector<std::size_t> {
  for (const auto& [write, reads] : std::views::reverse(plan)) {
    if (!is_plan_command(write, 0x1E, 0x47)) {
      continue;
    }
    std::vector<std::size_t> sizes;
    sizes.reserve(reads.size());
    for (const auto& read : reads) {
      sizes.push_back(read.size);
    }
    return sizes;
  }
  return {};
}

struct RangeEnds {
  std::uint16_t start{};
  std::uint16_t end{};
};

} // namespace

// Sequential golden-plan assertions share one fixture.
// NOLINTNEXTLINE(readability-function-cognitive-complexity,readability-function-size)
void test_windows_official_plan_details() {
  ScanOptions defaults;
  defaults.bit_depth = BitDepth::sixteen;
  defaults.width = 64;
  defaults.height = 64;
  auto plan = scanner::core::detail::build_scan_plan(defaults);
  EXPECT_OK(plan);
  if (!plan) {
    return;
  }

  const auto e41 = plan_payloads_after(*plan, 0x41);
  EXPECT_EQ(e41.size(), std::size_t{5});
  if (e41.size() == 5) {
    EXPECT_EQ(read_le16(std::span(e41.at(1)).subspan(0, 2)), std::uint16_t{77});
    EXPECT_EQ(read_le16(std::span(e41.at(1)).subspan(2, 2)), std::uint16_t{589});
    EXPECT_EQ(read_le32(std::span(e41.at(1)).subspan(4, 4)), 16U);
    EXPECT_EQ(read_le16(std::span(e41.at(1)).subspan(18, 2)), std::uint16_t{16});
    EXPECT_EQ(read_le32(std::span(e41.at(2)).subspan(4, 4)), 64U);
    EXPECT_EQ(read_le32(std::span(e41.at(3)).subspan(4, 4)), 64U);
    EXPECT_EQ(read_le32(std::span(e41.at(4)).subspan(4, 4)), 76U);
    EXPECT_EQ(read_le16(std::span(e41.at(4)).subspan(18, 2)), std::uint16_t{28});
  }

  const auto e01 = plan_payloads_after(*plan, 0x01);
  EXPECT_EQ(e01.size(), std::size_t{3});
  if (e01.size() == 3) {
    EXPECT_EQ(read_le32(std::span(e01.at(1))), 772U);
    EXPECT_EQ(get_u8(e01.at(1).at(6)), std::uint8_t{0x3F});
    EXPECT_EQ(get_u8(e01.at(1).at(8)), std::uint8_t{0x3F});
    EXPECT_EQ(get_u8(e01.at(1).at(10)), std::uint8_t{0x18});
    EXPECT_EQ(read_le32(std::span(e01.at(2))), 712U);
  }

  const auto e46 = plan_payloads_after(*plan, 0x46);
  EXPECT_EQ(e46.size(), std::size_t{1});
  if (e46.size() == 1) {
    EXPECT_TRUE(bytes_equal(e46.at(0), {0x04, 0x01, 0x00, 0x0D, 0x00, 0x00, 0x00, 0x00}));
  }

  const auto e47 = plan_e47_totals(*plan);
  EXPECT_TRUE(e47.size() >= 4);
  if (e47.size() >= 4) {
    EXPECT_EQ(e47.at(0), std::size_t{392});
    EXPECT_EQ(e47.at(1), std::size_t{49160});
    EXPECT_EQ(e47.at(2), std::size_t{196616});
  }

  const auto uploads = plan_table_uploads(*plan);
  bool saw_zero_table = false;
  const TableUpload* branch2_upload = nullptr;
  for (const auto& upload : uploads) {
    if (bytes_equal(upload.header, {0x05, 0x00, 0x08, 0x01, 0x02, 0x00, 0x0C, 0x00}) &&
        upload.payload.size() == 3072) {
      saw_zero_table = true;
    }
    if (branch2_upload == nullptr &&
        bytes_equal(upload.header, {0x04, 0x00, 0x00, 0x01, 0x02, 0x00, 0x08, 0x00}) &&
        upload.payload.size() == 2048) {
      branch2_upload = &upload;
    }
  }
  EXPECT_TRUE(saw_zero_table);
  EXPECT_TRUE(branch2_upload != nullptr);
  if (branch2_upload != nullptr) {
    EXPECT_EQ(scanner::core::sha256_hex(branch2_upload->payload),
              std::string("fc9c36831e5caa9357a7ca1dd9f593666e1de856d361adbb3f456238b1823925"));
  }

  auto mode0_plan = scanner::core::detail::build_scan_plan(defaults, false);
  EXPECT_OK(mode0_plan);
  if (mode0_plan) {
    EXPECT_EQ(mode0_plan->size(), std::size_t{109});
    EXPECT_EQ(plan_command_count(*mode0_plan, 0x1E, 0x86), std::size_t{2});
    EXPECT_EQ(plan_command_count(*mode0_plan, 0x1B, 0x25), std::size_t{0});
  }
  EXPECT_EQ(plan_command_count(*plan, 0x1B, 0x25), std::size_t{2});

  ScanOptions wide600;
  wide600.bit_depth = BitDepth::sixteen;
  wide600.x_dpi = 600;
  wide600.y_dpi = 600;
  wide600.width = 512;
  wide600.height = 8;
  auto wide600_plan = scanner::core::detail::build_scan_plan(wide600);
  EXPECT_OK(wide600_plan);
  if (wide600_plan) {
    const auto p41 = plan_payloads_after(*wide600_plan, 0x41);
    EXPECT_EQ(p41.size(), std::size_t{5});
    if (p41.size() == 5) {
      EXPECT_EQ(read_le16(std::span(p41.at(1)).subspan(2, 2)), std::uint16_t{0x0277});
      EXPECT_EQ(read_le32(std::span(p41.at(4)).subspan(4, 4)), 32U);
      EXPECT_EQ(read_le16(std::span(p41.at(4)).subspan(18, 2)), std::uint16_t{21});
    }
    const auto p01 = plan_payloads_after(*wide600_plan, 0x01);
    EXPECT_EQ(p01.size(), std::size_t{3});
    if (p01.size() == 3) {
      EXPECT_EQ(read_le32(std::span(p01.at(2))), 236U);
    }
    const auto chunks = plan_last_image_chunk_sizes(*wide600_plan);
    EXPECT_EQ(chunks.size(), std::size_t{2});
    if (chunks.size() == 2) {
      EXPECT_EQ(chunks.at(0), std::size_t{64520});
      EXPECT_EQ(chunks.at(1), std::size_t{33800});
    }
  }

  ScanOptions max4800;
  max4800.bit_depth = BitDepth::sixteen;
  max4800.x_dpi = 4800;
  max4800.y_dpi = 4800;
  max4800.width = 16;
  max4800.height = 5;
  auto max4800_plan = scanner::core::detail::build_scan_plan(max4800);
  EXPECT_OK(max4800_plan);
  if (max4800_plan) {
    const auto p41 = plan_payloads_after(*max4800_plan, 0x41);
    EXPECT_EQ(p41.size(), std::size_t{5});
    if (p41.size() == 5) {
      EXPECT_EQ(read_le16(std::span(p41.at(1)).subspan(0, 2)), std::uint16_t{880});
      EXPECT_EQ(read_le16(std::span(p41.at(1)).subspan(2, 2)), std::uint16_t{896});
      EXPECT_EQ(read_le32(std::span(p41.at(4)).subspan(4, 4)), 254U);
      EXPECT_EQ(read_le16(std::span(p41.at(4)).subspan(18, 2)), std::uint16_t{254});
    }
    const auto p01 = plan_payloads_after(*max4800_plan, 0x01);
    EXPECT_EQ(p01.size(), std::size_t{3});
    if (p01.size() == 3) {
      EXPECT_EQ(read_le32(std::span(p01.at(2))), 235U);
    }
    const auto chunks = plan_last_image_chunk_sizes(*max4800_plan);
    EXPECT_EQ(chunks.size(), std::size_t{1});
    if (chunks.size() == 1) {
      EXPECT_EQ(chunks.at(0), std::size_t{24392});
    }
    bool saw_1eb0 = false;
    for (const auto& [write, reads] : *max4800_plan) {
      if (is_plan_command(write, 0x1E, 0xB0) && reads.size() == 1 && reads.at(0).size == 28) {
        saw_1eb0 = true;
      }
    }
    EXPECT_TRUE(saw_1eb0);
  }

  ScanOptions binary600;
  binary600.x_dpi = 600;
  binary600.y_dpi = 600;
  binary600.mode = ColorMode::binary;
  binary600.width = 64;
  binary600.height = 3;
  auto binary600_plan = scanner::core::detail::build_scan_plan(binary600);
  EXPECT_OK(binary600_plan);
  if (binary600_plan) {
    const auto p46 = plan_payloads_after(*binary600_plan, 0x46);
    EXPECT_EQ(p46.size(), std::size_t{1});
    if (p46.size() == 1) {
      EXPECT_TRUE(bytes_equal(p46.at(0), {0x03, 0x01, 0xC0, 0x0D, 0x00, 0x00, 0x00, 0x00}));
    }
    const auto p21 = plan_payloads_after(*binary600_plan, 0x21);
    const auto p22 = plan_payloads_after(*binary600_plan, 0x22);
    EXPECT_EQ(p21.size(), std::size_t{3});
    EXPECT_EQ(p22.size(), std::size_t{4});
    for (const auto& payload : p21) {
      EXPECT_TRUE(payload.size() >= 2 && get_u8(payload.at(0)) == 0xC0 && get_u8(payload.at(1)) == 0x0D);
    }
    for (const auto& payload : p22) {
      EXPECT_TRUE(payload.size() >= 2 && get_u8(payload.at(0)) == 0xC0 && get_u8(payload.at(1)) == 0x0D);
    }
    const auto uploads600 = plan_table_uploads(*binary600_plan);
    bool saw_second = false;
    for (const auto& [header, payload] : uploads600) {
      if (bytes_equal(header, {0x04, 0x00, 0x00, 0x01, 0x02, 0x02, 0x00, 0x00}) && payload.size() == 2) {
        saw_second = bytes_equal(payload, {0xDC, 0x00});
      }
    }
    EXPECT_TRUE(saw_second);
    EXPECT_TRUE(!uploads600.empty());
    if (!uploads600.empty()) {
      EXPECT_TRUE(bytes_equal(uploads600.back().header, {0x04, 0x00, 0x00, 0x01, 0x02, 0x00, 0x08, 0x00}));
      EXPECT_EQ(scanner::core::sha256_hex(uploads600.back().payload),
                std::string("55a98fd989b7e4c5606cb4125238187259e1ac8651693b06030b6587281ef7f5"));
    }
  }

  auto const check_start = [&](const ScanOptions& options, const RangeEnds expected) -> void {
    const auto start_plan = scanner::core::detail::build_scan_plan(options);
    EXPECT_OK(start_plan);
    if (!start_plan) {
      return;
    }
    const auto p41 = plan_payloads_after(*start_plan, 0x41);
    EXPECT_EQ(p41.size(), std::size_t{5});
    if (p41.size() == 5) {
      EXPECT_EQ(read_le16(std::span(p41.at(1)).subspan(0, 2)), expected.start);
      EXPECT_EQ(read_le16(std::span(p41.at(1)).subspan(2, 2)), expected.end);
    }
  };

  ScanOptions left100;
  left100.bit_depth = BitDepth::sixteen;
  left100.x_dpi = 100;
  left100.y_dpi = 100;
  left100.left = 7;
  left100.width = 64;
  left100.height = 3;
  check_start(left100, RangeEnds{.start = 105, .end = 361});

  ScanOptions left300 = left100;
  left300.x_dpi = 300;
  left300.y_dpi = 300;
  check_start(left300, RangeEnds{.start = 90, .end = 602});

  ScanOptions left4800 = left100;
  left4800.x_dpi = 4800;
  left4800.y_dpi = 4800;
  left4800.left = 15;
  check_start(left4800, RangeEnds{.start = 896, .end = 960});

  ScanOptions odd100;
  odd100.bit_depth = BitDepth::sixteen;
  odd100.x_dpi = 100;
  odd100.y_dpi = 100;
  odd100.width = 7;
  odd100.height = 3;
  const auto odd_block = scanner::core::detail::build_scan_parameter_block(odd100);
  EXPECT_EQ(read_le32(std::span(odd_block).subspan(16, 4)), 7U);
  auto odd100_plan = scanner::core::detail::build_scan_plan(odd100);
  EXPECT_OK(odd100_plan);
  if (odd100_plan) {
    const auto p41 = plan_payloads_after(*odd100_plan, 0x41);
    EXPECT_EQ(p41.size(), std::size_t{5});
    if (p41.size() == 5) {
      EXPECT_EQ(read_le16(std::span(p41.at(1)).subspan(0, 2)), std::uint16_t{77});
      EXPECT_EQ(read_le16(std::span(p41.at(1)).subspan(2, 2)), std::uint16_t{141});
    }
    bool checked_image = false;
    for (auto it = odd100_plan->rbegin(); it != odd100_plan->rend(); ++it) {
      if (!is_plan_command(it->write, 0x1E, 0x47)) {
        continue;
      }
      checked_image = true;
      EXPECT_EQ(it->reads.size(), std::size_t{1});
      if (!it->reads.empty()) {
        EXPECT_EQ(it->reads.at(0).image.stride, 96U);
        EXPECT_EQ(it->reads.at(0).image.valid_row_bytes, 42U);
        EXPECT_EQ(it->reads.at(0).size, std::size_t{680});
      }
      break;
    }
    EXPECT_TRUE(checked_image);
  }

  ScanOptions tile300;
  tile300.bit_depth = BitDepth::sixteen;
  tile300.x_dpi = 300;
  tile300.y_dpi = 300;
  tile300.width = 385;
  tile300.height = 5;
  auto tile300_plan = scanner::core::detail::build_scan_plan(tile300);
  EXPECT_OK(tile300_plan);
  if (tile300_plan) {
    const auto p41 = plan_payloads_after(*tile300_plan, 0x41);
    EXPECT_EQ(p41.size(), std::size_t{5});
    if (p41.size() == 5) {
      EXPECT_EQ(read_le16(std::span(p41.at(1)).subspan(0, 2)), std::uint16_t{77});
      EXPECT_EQ(read_le16(std::span(p41.at(1)).subspan(2, 2)), std::uint16_t{1101});
    }
    const auto chunks = plan_last_image_chunk_sizes(*tile300_plan);
    EXPECT_EQ(chunks.size(), std::size_t{2});
    if (chunks.size() == 2) {
      EXPECT_EQ(chunks.at(0), std::size_t{64520});
      EXPECT_EQ(chunks.at(1), std::size_t{13832});
    }
  }

  auto const check_top_payload = [&](const ScanOptions& options,
                                     const std::uint32_t expected_value,
                                     const std::array<std::uint8_t, 3> markers) -> void {
    const auto top_plan = scanner::core::detail::build_scan_plan(options);
    EXPECT_OK(top_plan);
    if (!top_plan) {
      return;
    }
    const auto p01 = plan_payloads_after(*top_plan, 0x01);
    EXPECT_EQ(p01.size(), std::size_t{3});
    if (p01.size() == 3) {
      EXPECT_EQ(read_le32(std::span(p01.at(1))), expected_value);
      EXPECT_EQ(get_u8(p01.at(1).at(6)), markers.at(0));
      EXPECT_EQ(get_u8(p01.at(1).at(8)), markers.at(1));
      EXPECT_EQ(get_u8(p01.at(1).at(10)), markers.at(2));
    }
  };

  ScanOptions top100;
  top100.bit_depth = BitDepth::sixteen;
  top100.x_dpi = 100;
  top100.y_dpi = 100;
  top100.width = 64;
  top100.height = 3;
  top100.top = 12;
  check_top_payload(top100, 876, std::array<std::uint8_t, 3>{0x3F, 0x3F, 0x18});
  {
    auto top_plan = scanner::core::detail::build_scan_plan(top100);
    EXPECT_OK(top_plan);
    if (top_plan) {
      bool saw_2048 = false;
      for (const auto& [header, payload] : plan_table_uploads(*top_plan)) {
        if (bytes_equal(header, {0x04, 0x00, 0x00, 0x01, 0x02, 0x00, 0x08, 0x00}) && payload.size() == 2048) {
          saw_2048 = true;
        }
      }
      EXPECT_TRUE(saw_2048);
    }
  }

  top100.top = 13;
  check_top_payload(top100, 516, std::array<std::uint8_t, 3>{0xFF, 0xFF, 0x10});
  {
    auto top_plan = scanner::core::detail::build_scan_plan(top100);
    EXPECT_OK(top_plan);
    if (top_plan) {
      const auto top_uploads = plan_table_uploads(*top_plan);
      const auto range_upload = std::ranges::find_if(top_uploads, [](const TableUpload& upload) -> bool {
        return bytes_equal(upload.header, {0x04, 0x00, 0x00, 0x01, 0x02, 0x00, 0x02, 0x00}) &&
               upload.payload.size() == 512;
      });
      EXPECT_TRUE(range_upload != top_uploads.end());
      if (range_upload != top_uploads.end()) {
        EXPECT_EQ(scanner::core::sha256_hex(range_upload->payload),
                  std::string("d46a23a4122c044be80414a58c9cb77a10ff8f5764b28f873bf48410a2199500"));
      }
    }
  }

  ScanOptions top4800;
  top4800.bit_depth = BitDepth::sixteen;
  top4800.x_dpi = 4800;
  top4800.y_dpi = 4800;
  top4800.width = 64;
  top4800.height = 3;
  top4800.top = 140;
  check_top_payload(top4800, 518, std::array<std::uint8_t, 3>{0xFF, 0xFF, 0x10});

  ScanOptions split_before;
  split_before.bit_depth = BitDepth::sixteen;
  split_before.x_dpi = 600;
  split_before.y_dpi = 600;
  split_before.width = 4416;
  split_before.height = 1;
  auto split_before_plan = scanner::core::detail::build_scan_plan(split_before);
  EXPECT_OK(split_before_plan);
  if (split_before_plan) {
    const auto totals = plan_e47_totals(*split_before_plan);
    EXPECT_TRUE(totals.size() >= 4);
    if (totals.size() >= 4) {
      EXPECT_EQ(totals.at(0), std::size_t{392});
      EXPECT_EQ(totals.at(1), std::size_t{423944});
      EXPECT_EQ(totals.at(2), std::size_t{1695752});
    }
    const auto p41 = plan_payloads_after(*split_before_plan, 0x41);
    EXPECT_EQ(p41.size(), std::size_t{5});
    if (p41.size() == 5) {
      EXPECT_EQ(read_le32(std::span(p41.at(2)).subspan(4, 4)), 64U);
    }
  }

  ScanOptions split_after = split_before;
  split_after.width = 4432;
  auto split_after_plan = scanner::core::detail::build_scan_plan(split_after);
  EXPECT_OK(split_after_plan);
  if (split_after_plan) {
    const auto totals = plan_e47_totals(*split_after_plan);
    EXPECT_TRUE(totals.size() >= 5);
    if (totals.size() >= 5) {
      EXPECT_EQ(totals.at(0), std::size_t{392});
      EXPECT_EQ(totals.at(1), std::size_t{425480});
      EXPECT_EQ(totals.at(2), std::size_t{850952});
      EXPECT_EQ(totals.at(3), std::size_t{850952});
    }
    const auto p41 = plan_payloads_after(*split_after_plan, 0x41);
    EXPECT_EQ(p41.size(), std::size_t{6});
    if (p41.size() == 6) {
      EXPECT_EQ(read_le32(std::span(p41.at(2)).subspan(4, 4)), 32U);
      EXPECT_EQ(read_le32(std::span(p41.at(3)).subspan(4, 4)), 32U);
      EXPECT_EQ(read_le32(std::span(p41.at(4)).subspan(4, 4)), 32U);
      EXPECT_EQ(read_le32(std::span(p41.at(5)).subspan(4, 4)), 25U);
    }
  }

  ScanOptions multi_segment;
  multi_segment.x_dpi = 1200;
  multi_segment.y_dpi = 1200;
  multi_segment.mode = ColorMode::binary;
  multi_segment.width = 10000;
  multi_segment.height = 1;
  auto multi_plan = scanner::core::detail::build_scan_plan(multi_segment);
  EXPECT_OK(multi_plan);
  if (multi_plan) {
    const auto totals = plan_e47_totals(*multi_plan);
    EXPECT_TRUE(totals.size() >= 6);
    if (totals.size() >= 6) {
      EXPECT_EQ(totals.at(0), std::size_t{776});
      EXPECT_EQ(totals.at(1), std::size_t{960008});
      EXPECT_EQ(totals.at(2), std::size_t{1260008});
      EXPECT_EQ(totals.at(3), std::size_t{1260008});
      EXPECT_EQ(totals.at(4), std::size_t{1260008});
    }
    const auto p41 = plan_payloads_after(*multi_plan, 0x41);
    EXPECT_EQ(p41.size(), std::size_t{7});
    if (p41.size() == 7) {
      EXPECT_EQ(read_le32(std::span(p41.at(2)).subspan(4, 4)), 21U);
      EXPECT_EQ(read_le32(std::span(p41.at(3)).subspan(4, 4)), 21U);
      EXPECT_EQ(read_le32(std::span(p41.at(4)).subspan(4, 4)), 21U);
      EXPECT_EQ(read_le32(std::span(p41.at(5)).subspan(4, 4)), 21U);
      EXPECT_EQ(read_le32(std::span(p41.at(6)).subspan(4, 4)), 49U);
    }
    const auto chunks = plan_last_image_chunk_sizes(*multi_plan);
    EXPECT_EQ(chunks.size(), std::size_t{25});
    if (!chunks.empty()) {
      EXPECT_EQ(chunks.front(), std::size_t{60008});
      EXPECT_EQ(chunks.back(), std::size_t{30008});
    }
  }
}

// The real info-block regression walks the complete plan and asserts each selected field.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_v30se_real_info_block_plan() {
  const auto info = real_v30se_info_block();
  ScanOptions defaults;
  defaults.bit_depth = BitDepth::sixteen;
  defaults.width = 64;
  defaults.height = 64;

  const auto block = scanner::core::detail::build_scan_parameter_block(defaults, info);
  EXPECT_EQ(get_u8(block.at(24)), std::uint8_t{0x13});
  EXPECT_EQ(get_u8(block.at(25)), std::uint8_t{0x10});
  EXPECT_EQ(get_u8(block.at(28)), std::uint8_t{0x02});
  EXPECT_EQ(get_u8(block.at(29)), std::uint8_t{0x03});
  EXPECT_EQ(get_u8(block.at(33)), std::uint8_t{0x80});

  auto plan = scanner::core::detail::build_scan_plan(defaults, true, info);
  EXPECT_OK(plan);
  if (!plan) {
    return;
  }

  std::size_t status_queries = 0;
  std::size_t status_polls = 0;
  for (const auto& [write, reads] : *plan) {
    for (const auto& read : reads) {
      if (read.kind == scanner::core::detail::ReadKind::status) {
        ++status_queries;
      } else if (read.kind == scanner::core::detail::ReadKind::status_poll) {
        ++status_polls;
      }
    }
  }
  EXPECT_EQ(status_queries, std::size_t{2});
  EXPECT_EQ(status_polls, std::size_t{8});

  bool saw_1e04_poll = false;
  for (const auto& [write, reads] : *plan) {
    for (const auto& read : reads) {
      if (read.kind == scanner::core::detail::ReadKind::poll_1e04) {
        saw_1e04_poll = true;
      }
    }
  }
  EXPECT_TRUE(saw_1e04_poll);

  const auto p57 = plan_payloads_after(*plan, 0x57);
  EXPECT_EQ(p57.size(), std::size_t{2});
  for (const auto& payload : p57) {
    EXPECT_EQ(payload.size(), std::size_t{42});
    if (payload.size() == 42) {
      EXPECT_EQ(get_u8(payload.at(28)), std::uint8_t{0x02});
      EXPECT_EQ(get_u8(payload.at(29)), std::uint8_t{0x03});
      EXPECT_EQ(get_u8(payload.at(33)), std::uint8_t{0x80});
    }
  }

  const auto p41 = plan_payloads_after(*plan, 0x41);
  EXPECT_EQ(p41.size(), std::size_t{5});
  if (!p41.empty()) {
    EXPECT_EQ(p41.back().size(), std::size_t{22});
    if (p41.back().size() == 22) {
      EXPECT_EQ(get_u8(p41.back().at(16)), std::uint8_t{0x80});
    }
  }

  std::size_t tone_tables = 0;
  for (const auto& [header, payload] : plan_table_uploads(*plan)) {
    if (payload.size() != 8192) {
      continue;
    }
    ++tone_tables;
    EXPECT_EQ(scanner::core::sha256_hex(payload),
              std::string("76c7790739e2661f8794891d3d4158ed6419cc27271a0ab5a852787c0eaa5b47"));
  }
  EXPECT_EQ(tone_tables, std::size_t{3});

  const auto zero_plan = scanner::core::detail::build_scan_plan(defaults);
  EXPECT_OK(zero_plan);
  if (zero_plan) {
    std::size_t zero_tables = 0;
    for (const auto& [header, payload] : plan_table_uploads(*zero_plan)) {
      if (payload.size() == 8192) {
        ++zero_tables;
        EXPECT_TRUE(std::ranges::all_of(payload, [](const Byte value) -> bool { return value == Byte{0}; }));
      }
    }
    EXPECT_EQ(zero_tables, std::size_t{3});
  }

  const std::vector invalid_info(41, Byte{0});
  EXPECT_ERROR(scanner::core::detail::build_scan_plan(defaults, true, invalid_info),
               SCANNER_STATUS_INVALID_ARGUMENT);
}

// End-to-end mock scan assertions share one device fixture.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
