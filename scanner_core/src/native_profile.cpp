#include "native_profile.hpp"

#include "native_profile_data.hpp"
#include "scanner/core/detail/numeric.hpp"
#include "scanner/core/detail/v30se_constants.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/scan_options.hpp"
#include "scanner/core/types.hpp"
#include "scanner/scanner_diagnostics.h"
#include "v30se_protocol.hpp"
#include "v30se_windows_tables.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <span>
#include <utility>
#include <vector>

namespace scanner::core::detail {
namespace {

using Byte = std::byte;

constexpr double kLutStepSlopeScale = 2.0;
constexpr std::size_t kPlanReserveSteps = 256U;

// The official Windows x64 interpreter reads at most 0xFFFF bytes per USB
// bulk callback and accounts for the 8-byte overhead inside that limit.
constexpr std::uint32_t kNativeWidthAlignment = 16;

// Timing word injected into the 1E 46 / 1E 21 / 1E 22 configs for 600 DPI binary scans.
constexpr std::uint32_t kTimingWord600Binary = 0x0DC0U;

// Fixed table headers and payloads observed in the official interpreter trace. Wire
// values and sizes are verified; unnamed hardware register fields are described by shape.
constexpr std::array<std::uint8_t, 5> kZeroTableHeaderPrefix{0x05, 0x00, 0x08, 0x01, 0x02};
constexpr std::array<std::uint8_t, 5> kVerticalRangeUploadPrefix{0x04, 0x00, 0x00, 0x01, 0x02};
constexpr std::array<std::uint8_t, 8> kToneTableHeaderTemplate{
  0x02,
  0x00,
  0x00,
  0x38,
  0x00,
  0x00,
  0x20,
  0x00,
};
constexpr std::array<std::uint8_t, 3> kToneTableChannelBases{0x00, 0x20, 0x40};
constexpr std::size_t kCalibrationTableBytes = 8192;
constexpr std::array<std::uint8_t, 18> kZeroConfig42Payload{};
constexpr std::array<std::uint8_t, 12> kScaleConfig43Early{
  0x00,
  0x80,
  0x00,
  0x80,
  0x00,
  0x80,
  0x36,
  0x7c,
  0x56,
  0x7f,
  0x00,
  0x80,
};
constexpr std::array<std::uint8_t, 12> kScaleConfig43Late{
  0x36,
  0x7c,
  0x56,
  0x7f,
  0x00,
  0x80,
  0x36,
  0x7c,
  0x56,
  0x7f,
  0x00,
  0x80,
};

[[nodiscard]] auto to_byte(const std::uint8_t v) noexcept -> Byte {
  return static_cast<Byte>(v);
}

[[nodiscard]] auto from_byte(const Byte v) noexcept -> std::uint8_t {
  return std::to_integer<std::uint8_t>(v);
}

[[nodiscard]] auto from_bytes(const std::span<const std::uint8_t> data) -> std::vector<Byte> {
  std::vector<Byte> out;
  out.reserve(data.size());
  for (const auto value : data) {
    out.push_back(to_byte(value));
  }
  return out;
}

template <std::size_t N> auto to_vec(const std::array<std::uint8_t, N>& source) -> std::vector<Byte> {
  std::vector<Byte> out;
  out.reserve(N);
  for (const auto value : source) {
    out.push_back(to_byte(value));
  }
  return out;
}

[[nodiscard]] auto to_vec(const std::span<const Byte> source) -> std::vector<Byte> {
  return {source.begin(), source.end()};
}

template <std::size_t N>
auto to_vec_n(const std::array<std::uint8_t, N>& source, std::size_t count) -> std::vector<Byte> {
  std::vector<Byte> out;
  count = std::min(count, N);
  out.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    out.push_back(to_byte(source.at(i)));
  }
  return out;
}

// Byte offset precedes the encoded value in this wire-patching helper.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
void write_u16_le(const std::span<Byte> out, const std::size_t offset, const std::uint16_t value) noexcept {
  precondition_at(out, offset) =
    to_byte(static_cast<std::uint8_t>(static_cast<std::uint32_t>(value) & kByteMask));
  precondition_at(out, offset + 1U) =
    to_byte(static_cast<std::uint8_t>((static_cast<std::uint32_t>(value) >> kBitsPerByte) & kByteMask));
}

// Byte offset precedes the encoded value in this wire-patching helper.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
void write_u32_le(const std::span<Byte> out, const std::size_t offset, const std::uint32_t value) noexcept {
  precondition_at(out, offset) = to_byte(static_cast<std::uint8_t>(value & kByteMask));
  precondition_at(out, offset + 1U) = to_byte(static_cast<std::uint8_t>((value >> kBitsPerByte) & kByteMask));
  precondition_at(out, offset + 2U) =
    to_byte(static_cast<std::uint8_t>((value >> (2U * kBitsPerByte)) & kByteMask));
  precondition_at(out, offset + 3U) =
    to_byte(static_cast<std::uint8_t>((value >> (3U * kBitsPerByte)) & kByteMask));
}

void append_u24_le(std::vector<Byte>& out, const std::uint32_t value) {
  out.push_back(to_byte(static_cast<std::uint8_t>(value & kByteMask)));
  out.push_back(to_byte(static_cast<std::uint8_t>((value >> kBitsPerByte) & kByteMask)));
  out.push_back(to_byte(static_cast<std::uint8_t>((value >> (2U * kBitsPerByte)) & kByteMask)));
}

[[nodiscard]] auto find_profile(const std::uint16_t dpi) noexcept -> const DpiProfile* {
  for (const auto& profile : kDpiProfiles) {
    if (profile.dpi == dpi) {
      return &profile;
    }
  }
  return nullptr;
}

[[nodiscard]] auto ceil_div(const std::uint32_t a, const std::uint32_t b) noexcept -> std::uint32_t {
  return b == 0 ? 0 : (a + b - 1) / b;
}

[[nodiscard]] auto align_native_width(const std::uint32_t width) noexcept -> std::uint32_t {
  return (width + kNativeWidthAlignment - 1U) & ~(kNativeWidthAlignment - 1U);
}

[[nodiscard]] auto native_raw_lines(const ScanOptions& options, const DpiProfile& profile) noexcept
  -> std::uint32_t {
  std::uint32_t lines = options.height;
  if (profile.dpi == kDpi4800) {
    lines = (lines + 1U) / 2U * 2U;
  }
  return lines + profile.extra_lines;
}

// Dynamic scan-plan constants cross-checked against the official Windows x64 V30 SE
// interpreter (Esxuin8B.dll) traces. The generated DpiProfile tables hold the base
// payloads captured at width=64 and height=64; these values describe how the official
// interpreter scales them with width, height, and source sample precision.
struct DynamicProfile {
  std::uint16_t e41_width_base{};
  std::uint8_t e41_width_num{};
  std::uint8_t e41_width_den{1};
  std::uint16_t e01_height_intercept{};
  std::uint16_t table_zero_per_unit{};
};

struct DynamicProfileEntry {
  std::uint16_t dpi{};
  DynamicProfile profile;
};

constexpr std::array<DynamicProfileEntry, kSupportedDpis.size()> kDynamicProfiles{
  {
    {
      .dpi = kDpi100,
      .profile =
        {
          .e41_width_base = 77,
          .e41_width_num = 4,
          .e41_width_den = 1,
          .e01_height_intercept = 192,
          .table_zero_per_unit = 24,
        },
    },
    {
      .dpi = kDpi200,
      .profile =
        {
          .e41_width_base = 77,
          .e41_width_num = 2,
          .e41_width_den = 1,
          .e01_height_intercept = 204,
          .table_zero_per_unit = 12,
        },
    },
    {
      .dpi = kDpi300,
      .profile =
        {
          .e41_width_base = 77,
          .e41_width_num = 4,
          .e41_width_den = 3,
          .e01_height_intercept = 200,
          .table_zero_per_unit = 8,
        },
    },
    {
      .dpi = kDpi600,
      .profile =
        {
          .e41_width_base = 119,
          .e41_width_num = 1,
          .e41_width_den = 1,
          .e01_height_intercept = 204,
          .table_zero_per_unit = 6,
        },
    },
    {
      .dpi = kDpi1200,
      .profile =
        {
          .e41_width_base = 233,
          .e41_width_num = 1,
          .e41_width_den = 1,
          .e01_height_intercept = 204,
          .table_zero_per_unit = 6,
        },
    },
    {
      .dpi = kDpi2400,
      .profile =
        {
          .e41_width_base = 440,
          .e41_width_num = 1,
          .e41_width_den = 1,
          .e01_height_intercept = 208,
          .table_zero_per_unit = 6,
        },
    },
    {
      .dpi = kDpi4800,
      .profile =
        {
          .e41_width_base = 880,
          .e41_width_num = 1,
          .e41_width_den = 1,
          .e01_height_intercept = 232,
          .table_zero_per_unit = 6,
        },
    },
  },
};

constexpr DynamicProfile kDefaultDynamicProfile{
  .e41_width_base = 77,
  .e41_width_num = 4,
  .e41_width_den = 3,
  .e01_height_intercept = 200,
  .table_zero_per_unit = 8,
};

[[nodiscard]] constexpr auto dynamic_for(const std::uint16_t dpi) noexcept -> DynamicProfile {
  for (const auto& [profile_dpi, profile] : kDynamicProfiles) {
    if (profile_dpi == dpi) {
      return profile;
    }
  }
  return kDefaultDynamicProfile;
}

[[nodiscard]] auto native_timing_word(const ScanOptions& options, const DpiProfile& profile) noexcept
  -> std::uint32_t {
  if (profile.dpi == kDpi600 && options.mode == ColorMode::binary) {
    return kTimingWord600Binary;
  }
  return static_cast<std::uint32_t>(std::get<2>(profile.timing_config46)) |
         (static_cast<std::uint32_t>(std::get<3>(profile.timing_config46)) << kBitsPerByte);
}

[[nodiscard]] auto native_timing_config46(const DpiProfile& profile, const std::uint32_t timing_word) noexcept
  -> std::array<std::uint8_t, kTimingConfig46Bytes> {
  auto cfg = profile.timing_config46;
  // The official interpreter places the selected timing word at offsets 2..3.
  std::get<2>(cfg) = static_cast<std::uint8_t>(timing_word & kByteMask);
  std::get<3>(cfg) = static_cast<std::uint8_t>((timing_word >> kBitsPerByte) & kByteMask);
  return cfg;
}

[[nodiscard]] auto make_timing_lut(const std::uint32_t timing_word, const std::uint32_t table_divisor)
  -> std::vector<Byte> {
  // Port of the official Windows interpreter timing LUT builder (mode 2: 1024 entries,
  // format divisor 16, source scale 1, divisor 4 at 600 dpi). The original
  // computes a sqrt-based delta table in IEEE-754 double precision and truncates
  // each scaled entry toward zero before writing a little-endian int16.
  constexpr std::uint32_t kEntries = 1024;
  constexpr std::uint32_t kEntryDivisor = 16;
  const std::uint32_t uVar1 = timing_word / table_divisor;
  const double inv = 1'000'000.0 / static_cast<double>(uVar1);
  const double slope_numerator = ((inv * inv) - (400.0 * 400.0)) * 2.0;
  constexpr double twice_entries = static_cast<double>(kEntries) * 2.0;
  constexpr double span = twice_entries - 3.0;
  const double scaled_inv = inv / 400.0;
  const double root_term = std::sqrt((scaled_inv * scaled_inv) + (span * span) - 1.0);
  const double slope = slope_numerator / (root_term + twice_entries - 3.0);
  const double offset = 400.0 - (slope / 800.0);
  const double offset_sq = offset * offset;

  std::vector<Byte> out;
  out.reserve(static_cast<std::size_t>(kEntries) * 2U);
  double previous = 0.0;
  for (std::uint32_t i = 0; i < kEntries; ++i) {
    double value = std::sqrt((static_cast<double>(i + 1) * kLutStepSlopeScale * slope) + offset_sq);
    value = (value - offset) / slope;
    const double delta = i == 0 ? value : value - previous;
    previous = value;
    const double scaled = delta * 1'000'000.0 / static_cast<double>(kEntryDivisor);
    const auto entry = static_cast<std::uint16_t>(static_cast<std::int64_t>(scaled));
    out.push_back(to_byte(static_cast<std::uint8_t>(entry & kByteMask)));
    out.push_back(
      to_byte(static_cast<std::uint8_t>((static_cast<std::uint32_t>(entry) >> kBitsPerByte) & kByteMask)));
  }
  const auto tail = static_cast<std::uint16_t>(uVar1 / kEntryDivisor);
  out.at(out.size() - 2) = to_byte(static_cast<std::uint8_t>(tail & kByteMask));
  out.at(out.size() - 1) =
    to_byte(static_cast<std::uint8_t>((static_cast<std::uint32_t>(tail) >> kBitsPerByte) & kByteMask));
  return out;
}

class PlanBuilder {
public:
  explicit PlanBuilder(std::vector<NativeStep>& steps) : steps_(std::ref(steps)) {}

  void write(std::vector<Byte> data) const {
    steps_.get().push_back(NativeStep{.write = std::move(data), .reads = {}});
  }

  void write_command(const std::uint8_t prefix, const std::uint8_t code) const {
    write(std::vector{to_byte(prefix), to_byte(code)});
  }

  void read(const std::size_t size, const ReadKind kind, const ImageReadMeta image = {}) const {
    steps_.get().back().reads.push_back(NativeRead{.size = size, .kind = kind, .image = image});
  }

  void command(const std::uint8_t code, const ReadKind kind = ReadKind::ack) const {
    write_command(kNativePrefix, code);
    read(1, kind);
  }

  void command_status() const {
    write_command(kEscPrefix, kEscStatus);
    read(2, ReadKind::status);
  }

  void poll_status() const {
    write_command(kEscPrefix, kEscStatus);
    read(2, ReadKind::status_poll);
  }

  // Command byte precedes reply size in the wire request plan.
  // NOLINTBEGIN(bugprone-easily-swappable-parameters)
  void
  direct_query(const std::uint8_t code, const std::size_t size, const ReadKind kind = ReadKind::query) const {
    write_command(kNativePrefix, code);
    read(size, kind);
  }

  // NOLINTEND(bugprone-easily-swappable-parameters)

private:
  std::reference_wrapper<std::vector<NativeStep>> steps_;
};

void write_split_reads(const PlanBuilder& plan, const std::size_t total, const ReadKind kind) {
  std::size_t remaining = total;
  while (remaining > 0) {
    const std::size_t chunk = std::min<std::size_t>(remaining, kUsbStreamLimit);
    plan.read(chunk, kind);
    remaining -= chunk;
  }
}

[[nodiscard]] auto make_zero_header(const std::uint32_t length) -> std::vector<Byte> {
  std::vector<Byte> header = to_vec(kZeroTableHeaderPrefix);
  append_u24_le(header, length);
  return header;
}

[[nodiscard]] auto patch_width_window_config(const std::array<std::uint8_t, kWindowConfig41Bytes>& base,
                                             const std::uint32_t raw_units,
                                             const DynamicProfile& dyn,
                                             const std::uint32_t start_field) -> std::vector<Byte> {
  std::vector<Byte> out = from_bytes(base);
  const std::uint32_t scaled = raw_units * dyn.e41_width_num / dyn.e41_width_den;
  const std::uint32_t end_field = start_field + scaled;
  write_u16_le(out, 0, static_cast<std::uint16_t>(start_field));
  write_u16_le(out, 2, static_cast<std::uint16_t>(end_field));
  return out;
}

[[nodiscard]] auto e41_start_field(const std::uint16_t dpi,
                                   const DynamicProfile& dyn,
                                   const std::uint32_t left) noexcept -> std::uint32_t {
  // Port of the official Windows interpreter start-coordinate arithmetic. The
  // original integer path adds four when the 100000-scaled division has a
  // non-zero remainder, and rounds the final 4800 dpi coordinate up to four.
  constexpr std::uint32_t kScale = 100000;
  const std::uint32_t rate = std::min<std::uint32_t>(kScale, static_cast<std::uint32_t>(dpi) * 250U);
  const std::uint64_t scaled_left = static_cast<std::uint64_t>(left) * kScale;
  std::uint32_t start = dyn.e41_width_base + static_cast<std::uint32_t>(scaled_left / rate);
  if (scaled_left % rate != 0) {
    start += 4;
  }
  if (dpi == kDpi4800 && (start & 3U) != 0) {
    start = (start & ~3U) + 4U;
  }
  return start;
}

struct FinalWindowGeometry {
  std::uint32_t raw_units{};
  std::uint32_t raw_stride{};
  std::uint32_t start_field{};
};

struct CalibrationWindowGeometry {
  std::uint32_t raw_units{};
  std::uint32_t start_field{};
  std::uint32_t lines_per_segment{};
};

[[nodiscard]] auto patch_final_window_config(const std::array<std::uint8_t, kWindowConfig41Bytes>& base,
                                             const ScanOptions& options,
                                             const DpiProfile& profile,
                                             const DynamicProfile& dyn,
                                             const FinalWindowGeometry& geometry,
                                             const std::span<const Byte, kDeviceInfoBlockSize> device_info)
  -> std::vector<Byte> {
  std::vector<Byte> out = patch_width_window_config(base, geometry.raw_units, dyn, geometry.start_field);
  const std::uint32_t raw_lines = native_raw_lines(options, profile);
  write_u32_le(out, kWindowLineCountOffset, raw_lines);

  if (options.mode == ColorMode::binary || options.bit_depth == BitDepth::eight) {
    auto& mode = out.at(kWindowModeOffset);
    mode = to_byte(static_cast<std::uint8_t>(from_byte(mode) + 1U));
  }

  const std::uint32_t max_lines =
    std::max<std::uint32_t>(1, (kUsbStreamLimit - kUsbStreamOverhead) / geometry.raw_stride);
  const std::uint32_t lines_per_transfer = std::min(raw_lines, max_lines);
  out.at(kWindowDeviceInfoTailOffset) = device_info.subspan<kInfoTailCalibrationOffset, 1>().front();
  write_u16_le(out, kWindowTransferLinesOffset, static_cast<std::uint16_t>(lines_per_transfer));
  return out;
}

[[nodiscard]] auto patch_height_vertical_config(const std::array<std::uint8_t, kVerticalConfig01Bytes>& base,
                                                const ScanOptions& options,
                                                const DpiProfile& profile,
                                                const DynamicProfile& dyn) -> std::vector<Byte> {
  std::vector<Byte> out = from_bytes(base);
  const std::uint64_t scaled =
    ((static_cast<std::uint64_t>(options.height) * kNativeCoordinateBaseDpi) + profile.dpi - 1U) /
    profile.dpi;
  const auto value = static_cast<std::uint32_t>(dyn.e01_height_intercept + scaled);
  write_u32_le(out, 0, value);
  return out;
}

[[nodiscard]] auto patch_calibration_window_config(const std::array<std::uint8_t, kWindowConfig41Bytes>& base,
                                                   const DynamicProfile& dyn,
                                                   const CalibrationWindowGeometry& geometry)
  -> std::vector<Byte> {
  std::vector<Byte> out = patch_width_window_config(base, geometry.raw_units, dyn, geometry.start_field);
  write_u32_le(out, 4, geometry.lines_per_segment);
  write_u16_le(out, kWindowTransferLinesOffset, static_cast<std::uint16_t>(geometry.lines_per_segment));
  return out;
}

struct VerticalRangePlan {
  std::vector<Byte> upload_header;
  std::vector<Byte> upload_payload;
  std::vector<Byte> e01_payload;
};

[[nodiscard]] auto make_vertical_range_plan(const DpiProfile& profile, const ScanOptions& options)
  -> VerticalRangePlan {
  // The official Windows interpreter encodes the vertical origin through three
  // ranges. For positive top and all supported DPIs the
  // first range is unreachable, but is kept for completeness.
  const std::uint32_t branch2_value =
    load_u32_le(std::span<const std::uint8_t>(profile.vertical_config01.at(1)).first<kBytesPerU32>());
  const std::uint64_t delta =
    static_cast<std::uint64_t>(options.top) * kNativeCoordinateBaseDpi / profile.dpi;
  const std::uint64_t raw = static_cast<std::uint64_t>(branch2_value) + kVerticalRangeBase + delta;

  VerticalRangePlan result;
  result.e01_payload.assign(kVerticalRangePayloadBytes, Byte{0});
  std::uint32_t local_value = 0;
  std::uint8_t marker_6 = 0;
  std::uint8_t marker_8 = 0;
  std::uint8_t mode_byte = kVerticalRangeDefaultMode;

  if (raw < kVerticalRangeFirstLimit) {
    local_value = static_cast<std::uint32_t>(raw);
    result.upload_payload = {
      to_byte(profile.table_upload_lut1.at(0)),
      to_byte(profile.table_upload_lut1.at(1)),
    };
  } else if (raw < kVerticalRangeSecondLimit) {
    local_value = static_cast<std::uint32_t>(raw - kVerticalRangeMidBias);
    marker_6 = kVerticalRangeMidMarker;
    marker_8 = kVerticalRangeMidMarker;
    result.upload_payload = to_vec(profile.table_upload_lut1);
  } else {
    // V30 SE takes the zero branch of the table-selection check and uploads the
    // fixed 0x200-byte vertical-range table at DLL RVA 0x1C50.
    local_value = static_cast<std::uint32_t>(raw - kVerticalRangeHighBias);
    marker_6 = kVerticalRangeHighMarker;
    marker_8 = kVerticalRangeHighMarker;
    mode_byte = kVerticalRangeHighMode;
    result.upload_payload = from_bytes(kV30SeVerticalRangeLut);
  }

  const auto payload_size = static_cast<std::uint32_t>(result.upload_payload.size());
  result.upload_header = to_vec(kVerticalRangeUploadPrefix);
  append_u24_le(result.upload_header, payload_size);
  write_u32_le(result.e01_payload, 0, local_value);
  result.e01_payload.at(kVerticalPayloadMarker6Offset) = to_byte(marker_6);
  result.e01_payload.at(kVerticalPayloadMarker8Offset) = to_byte(marker_8);
  result.e01_payload.at(kVerticalPayloadModeOffset) = to_byte(mode_byte);
  return result;
}

} // namespace

auto rgb_channel_row_offset(const std::uint16_t dpi, const RgbChannel channel) noexcept -> std::uint32_t {
  const auto* const profile = find_profile(dpi);
  if (profile == nullptr || channel == RgbChannel::red) {
    return 0;
  }
  if (channel == RgbChannel::green) {
    return profile->extra_lines / 2;
  }
  if (channel == RgbChannel::blue) {
    return profile->extra_lines;
  }
  return 0;
}

auto calibration_layout(const ScanOptions& options) noexcept -> CalibrationLayout {
  const auto* const profile = find_profile(options.x_dpi);
  if (profile == nullptr) {
    return {};
  }
  const auto dyn = dynamic_for(profile->dpi);
  const auto aligned_width = align_native_width(options.width);
  const auto tiles = std::max<std::uint32_t>(1, ceil_div(aligned_width, profile->tile_width));
  const auto raw_units = profile->dpi == kDpi300 ? profile->tile_width * tiles : aligned_width;
  const auto width_span = raw_units * dyn.e41_width_num / dyn.e41_width_den;
  const auto line_bytes = static_cast<std::uint64_t>(width_span) * kRgb16BytesPerPixel;
  const auto cal1_bytes =
    static_cast<std::uint32_t>((std::uint64_t{kCalibration1Lines} * line_bytes) + kUsbStreamOverhead);
  constexpr std::uint64_t kCalibrationBufferLimit = 1'700'000;
  std::uint32_t segments = 1;
  while (segments < kCalibrationGroupMaxLines &&
         std::uint64_t{kCalibrationGroupMaxLines / segments} * line_bytes > kCalibrationBufferLimit) {
    ++segments;
  }
  const auto segment_bytes = static_cast<std::uint32_t>(
    (std::uint64_t{kCalibrationGroupMaxLines / segments} * line_bytes) + kUsbStreamOverhead);
  return CalibrationLayout{
    .raw_units = raw_units,
    .width_span = width_span,
    .cal1_bytes = cal1_bytes,
    .cal2_segment_bytes = segment_bytes,
    .cal2_lines_per_segment = static_cast<std::uint32_t>(kCalibrationGroupMaxLines / segments),
    .cal2_segments = segments,
  };
}

auto build_scan_parameter_block(const ScanOptions& options, std::span<const Byte> device_info)
  -> std::array<Byte, kDeviceInfoBlockSize> {
  std::array<Byte, kDeviceInfoBlockSize> block{};
  if (device_info.size() == kDeviceInfoBlockSize) {
    std::copy_n(device_info.begin(), kDeviceInfoBlockSize, block.begin());
  }
  write_u32_le(block, kParamXDpiOffset, options.x_dpi);
  write_u32_le(block, kParamYDpiOffset, options.y_dpi);
  write_u32_le(block, kParamLeftOffset, options.left);
  write_u32_le(block, kParamTopOffset, options.top);
  write_u32_le(block, kParamWidthOffset, options.width);
  write_u32_le(block, kParamHeightOffset, options.height);
  block.at(kParamColorOffset) =
    to_byte(options.mode == ColorMode::rgb ? kColorCodeRgb : kColorCodeMonochrome);
  std::uint8_t data_format = kDataFormat8Bit;
  if (options.mode == ColorMode::binary) {
    data_format = kDataFormatBinary;
  } else if (options.bit_depth == BitDepth::sixteen) {
    data_format = kDataFormat16Bit;
  }
  block.at(kParamDataFormatOffset) = to_byte(data_format);
  block.at(kParamBlockLinesOffset) = to_byte(options.block_lines);
  return block;
}

auto build_scan_plan(const ScanOptions& options, bool use_ack_1b25, std::span<const Byte> device_info)
  -> Result<std::vector<NativeStep>> {
  if (auto validation = validate_scan_options(options); !validation) {
    return std::unexpected(validation.error());
  }
  if (!device_info.empty() && device_info.size() != kDeviceInfoBlockSize) {
    return std::unexpected(make_size_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                           SCANNER_DIAGNOSTIC_DEVICE_INFO_BLOCK_SIZE_INVALID,
                                           kDeviceInfoBlockSize,
                                           device_info.size()));
  }
  std::array<Byte, kDeviceInfoBlockSize> zero_info{};
  const std::span<const Byte, kDeviceInfoBlockSize> info_block =
    device_info.empty() ? std::span<const Byte, kDeviceInfoBlockSize>(zero_info)
                        : device_info.first<kDeviceInfoBlockSize>();
  const DpiProfile* profile_ptr = find_profile(options.x_dpi);
  if (profile_ptr == nullptr) {
    return std::unexpected(
      make_range_error(SCANNER_STATUS_NOT_SUPPORTED, SCANNER_DIAGNOSTIC_UNSUPPORTED_DPI, options.x_dpi));
  }
  const DpiProfile& profile = *profile_ptr;
  const DynamicProfile dyn = dynamic_for(profile.dpi);
  const bool binary_600 = profile.dpi == kDpi600 && options.mode == ColorMode::binary;
  const std::uint32_t timing_word = native_timing_word(options, profile);
  const std::uint32_t start_field = e41_start_field(profile.dpi, dyn, options.left);
  const auto patch_timing_prefix = [&](const auto& base) -> auto {
    auto out = to_vec(base);
    if (binary_600 && out.size() >= 2) {
      write_u16_le(out, 0, static_cast<std::uint16_t>(timing_word));
    }
    return out;
  };
  const auto param_block_array = build_scan_parameter_block(options, info_block);
  const std::span<const Byte> param_block(param_block_array);
  const auto calibration = calibration_layout(options);
  const auto bytes_sample =
    options.mode == ColorMode::binary ? std::uint32_t{1} : std::uint32_t{bytes_per_sample(options.bit_depth)};
  const std::uint32_t raw_units = calibration.raw_units;
  const auto raw_stride = raw_units * 3U * bytes_sample;
  const auto window_bytes = std::uint32_t{options.width} * 3U * bytes_sample;
  const auto raw_lines = native_raw_lines(options, profile);
  const auto geometry_read = profile.geometry_read;
  const auto [vertical_upload_header, vertical_upload_payload, vertical_e01_payload] =
    make_vertical_range_plan(profile, options);

  const std::vector<Byte> zero42_payload = to_vec(kZeroConfig42Payload);
  const std::vector<Byte> scale43_payload = to_vec(kScaleConfig43Early);
  const std::vector<Byte> scale43_late_payload = to_vec(kScaleConfig43Late);
  const std::vector zero4(4, Byte{0});

  std::vector<NativeStep> steps;
  steps.reserve(kPlanReserveSteps);
  const PlanBuilder plan(steps);
  const auto add_counter_query = [&] -> void {
    if (use_ack_1b25) {
      plan.write_command(kEscPrefix, kEscCounterQuery);
      plan.read(1, ReadKind::ack);
      plan.write(to_vec(kMaintenanceCounterKey));
      plan.read(4, ReadKind::counter);
    } else {
      plan.write_command(kNativePrefix, kNativeCounterStatus);
      plan.read(4, ReadKind::counter);
    }
  };

  // Native scan prefix matching write indices 12 onward of the full trace.
  plan.direct_query(kNativeDeviceInfo, kDeviceInfoBlockSize, ReadKind::info);
  plan.command(kNativeScanParameters);
  plan.write(to_vec(param_block));
  plan.read(1, ReadKind::ack);
  plan.direct_query(kNativeQuery97, kQuery97ReplyBytes);
  plan.direct_query(kNativeQuery9B, 1, ReadKind::query);
  plan.command_status();
  plan.write_command(kNativePrefix, kNativeQueryA1);
  plan.read(1, ReadKind::query);
  plan.write_command(kNativePrefix, kNativeControlA2);
  plan.read(1, ReadKind::ack);
  plan.write(std::vector{to_byte(kControlEnableByte)});
  plan.read(1, ReadKind::ack);
  plan.command_status();
  plan.command(kNativeQuery87);
  plan.write(std::vector{Byte{0}});
  plan.read(kQuery87ReplyBytes, ReadKind::query);
  plan.direct_query(kNativeDeviceInfo, kDeviceInfoBlockSize, ReadKind::info);
  plan.command(kNativeScanParameters);
  plan.write(to_vec(param_block));
  plan.read(1, ReadKind::ack);
  add_counter_query();
  plan.command(kNativeTimingConfig46);
  plan.write(to_vec(native_timing_config46(profile, timing_word)));
  plan.read(1, ReadKind::ack);
  plan.direct_query(kNativeReadinessQuery, 1, ReadKind::poll_1e04);
  if (profile.dpi == kDpi4800) {
    plan.direct_query(kNativeQuery4800, kQuery4800ReplyBytes);
  }
  plan.direct_query(kNativeQuery92, kQuery92ReplyBytes);
  plan.write_command(kNativePrefix, kNativeQueryFF);
  plan.read(4, ReadKind::query);
  plan.read(1, ReadKind::query);
  plan.command(kNativeZeroConfig99);
  plan.write(zero4);
  plan.read(1, ReadKind::ack);
  plan.command(kNativeTimingConfig11);
  plan.write(std::vector{to_byte(profile.timing_config11)});
  plan.read(1, ReadKind::ack);

  // First calibration/LUT configuration group.
  plan.command(kNativeUploadTable);
  plan.write(to_vec(profile.table_upload_first_header));
  plan.write(to_vec(profile.table_upload_first_lut));
  plan.read(1, ReadKind::ack);
  plan.command(kNativeTimingConfig21);
  plan.write(patch_timing_prefix(profile.timing_config21.at(0)));
  plan.read(1, ReadKind::ack);
  plan.command(kNativeTimingConfig22);
  plan.write(patch_timing_prefix(profile.timing_config22.at(0)));
  plan.read(1, ReadKind::ack);
  plan.command(kNativeWindowConfig);
  plan.write(to_vec(profile.window_config41.at(0)));
  plan.read(1, ReadKind::ack);
  plan.command(kNativeZeroConfig42);
  plan.write(zero42_payload);
  plan.read(1, ReadKind::ack);
  plan.command(kNativeScaleConfig43);
  plan.write(scale43_payload);
  plan.read(1, ReadKind::ack);
  plan.poll_status();
  plan.write_command(kNativePrefix, kNativeReadChannel);
  plan.read(geometry_read, ReadKind::geometry);
  plan.poll_status();

  plan.command(kNativeVerticalConfig);
  plan.write(to_vec(profile.vertical_config01.at(0)));
  plan.read(1, ReadKind::ack);
  plan.command(kNativeTimingConfig22);
  plan.write(patch_timing_prefix(profile.timing_config22.at(1)));
  plan.read(1, ReadKind::ack);
  plan.command(kNativeWindowConfig);
  plan.write(patch_width_window_config(profile.window_config41.at(1), raw_units, dyn, start_field));
  plan.read(1, ReadKind::ack);
  plan.command(kNativeZeroConfig42);
  plan.write(zero42_payload);
  plan.read(1, ReadKind::ack);
  plan.command(kNativeScaleConfig43);
  plan.write(scale43_payload);
  plan.read(1, ReadKind::ack);
  plan.command(kNativeUploadTable);
  plan.write(to_vec(profile.table_upload_second_header));
  plan.write(std::vector{
    to_byte(static_cast<std::uint8_t>((timing_word >> kTimingWordPairLowShift) & kByteMask)),
    to_byte(static_cast<std::uint8_t>((timing_word >> kTimingWordPairHighShift) & kByteMask)),
  });
  plan.read(1, ReadKind::ack);

  plan.poll_status();
  plan.write_command(kNativePrefix, kNativeReadChannel);
  write_split_reads(plan, calibration.cal1_bytes, ReadKind::calibration);
  plan.poll_status();
  plan.command(kNativeTimingConfig21);
  plan.write(patch_timing_prefix(profile.timing_config21.at(1)));
  plan.read(1, ReadKind::ack);
  plan.command(kNativeTimingConfig22);
  plan.write(patch_timing_prefix(profile.timing_config22.at(2)));
  plan.read(1, ReadKind::ack);
  plan.command(kNativeWindowConfig);
  plan.write(patch_calibration_window_config(profile.window_config41.at(2),
                                             dyn,
                                             CalibrationWindowGeometry{
                                               .raw_units = raw_units,
                                               .start_field = start_field,
                                               .lines_per_segment = calibration.cal2_lines_per_segment,
                                             }));
  plan.read(1, ReadKind::ack);
  plan.command(kNativeZeroConfig42);
  plan.write(zero42_payload);
  plan.read(1, ReadKind::ack);
  plan.command(kNativeScaleConfig43);
  plan.write(scale43_payload);
  plan.read(1, ReadKind::ack);
  for (std::uint32_t segment = 0; segment < calibration.cal2_segments; ++segment) {
    plan.command(kNativeWindowConfig);
    plan.write(patch_calibration_window_config(profile.window_config41.at(3),
                                               dyn,
                                               CalibrationWindowGeometry{
                                                 .raw_units = raw_units,
                                                 .start_field = start_field,
                                                 .lines_per_segment = calibration.cal2_lines_per_segment,
                                               }));
    plan.read(1, ReadKind::ack);
    plan.poll_status();
    plan.write_command(kNativePrefix, kNativeReadChannel);
    write_split_reads(plan, calibration.cal2_segment_bytes, ReadKind::calibration);
    plan.poll_status();
  }
  add_counter_query();

  // Three 8,192-byte per-channel calibration tables. The real V30 SE info block
  // selects the official tone table via byte 29 == 3; the zero-info reference
  // trace leaves the buffers zero.
  const bool use_v30se_tone_table =
    from_byte(info_block.subspan<kInfoToneTableSelectorOffset, 1>().front()) == kInfoToneTableSelector;
  for (const std::uint8_t channel_base : kToneTableChannelBases) {
    auto header = kToneTableHeaderTemplate;
    header.at(2) = channel_base;
    plan.command(kNativeUploadTable);
    plan.write(to_vec(header));
    if (use_v30se_tone_table) {
      plan.write(from_bytes(kV30SeToneTable));
    } else {
      plan.write(std::vector(kCalibrationTableBytes, Byte{0}));
    }
    plan.read(1, ReadKind::ack);
  }
  plan.command(kNativeUploadTable);
  plan.write(vertical_upload_header);
  plan.write(vertical_upload_payload);
  plan.read(1, ReadKind::ack);

  plan.command(kNativeVerticalConfig);
  plan.write(vertical_e01_payload);
  plan.read(1, ReadKind::ack);
  plan.command(kNativeScanCheckpoint);
  plan.poll_status();
  plan.command(kNativeVerticalConfig);
  plan.write(patch_height_vertical_config(profile.vertical_config01.at(2), options, profile, dyn));
  plan.read(1, ReadKind::ack);
  plan.command(kNativeTimingConfig21);
  plan.write(patch_timing_prefix(profile.timing_config21.at(2)));
  plan.read(1, ReadKind::ack);
  plan.command(kNativeTimingConfig22);
  plan.write(patch_timing_prefix(profile.timing_config22.at(3)));
  plan.read(1, ReadKind::ack);
  plan.command(kNativeWindowConfig);
  plan.write(patch_final_window_config(profile.window_config41.at(4),
                                       options,
                                       profile,
                                       dyn,
                                       FinalWindowGeometry{
                                         .raw_units = raw_units,
                                         .raw_stride = raw_stride,
                                         .start_field = start_field,
                                       },
                                       info_block));
  plan.read(1, ReadKind::ack);
  plan.command(kNativeZeroConfig42);
  plan.write(zero42_payload);
  plan.read(1, ReadKind::ack);
  plan.command(kNativeScaleConfig43);
  plan.write(scale43_late_payload);
  plan.read(1, ReadKind::ack);

  // The raw line buffer uses width-tiled zero tables; the tail is a 2-byte register at high DPI.
  const auto zero_length = raw_units * dyn.table_zero_per_unit;
  plan.command(kNativeUploadTable);
  plan.write(make_zero_header(zero_length));
  plan.write(std::vector(zero_length, Byte{0}));
  plan.read(1, ReadKind::ack);
  plan.command(kNativeUploadTable);
  plan.write(to_vec(profile.table_upload_tail_header));
  if (binary_600) {
    plan.write(make_timing_lut(timing_word, 4U));
  } else {
    plan.write(to_vec_n(profile.table_upload_lut2, profile.table_upload_lut2_size));
  }
  plan.read(1, ReadKind::ack);

  plan.poll_status();
  plan.write_command(kNativePrefix, kNativeReadChannel);
  std::uint32_t remaining_lines = raw_lines;
  const auto max_lines = std::max<std::uint32_t>(1, (kUsbStreamLimit - kUsbStreamOverhead) / raw_stride);
  while (remaining_lines > 0) {
    const auto lines = std::min(remaining_lines, max_lines);
    const auto bytes = (static_cast<std::size_t>(lines) * raw_stride) + kUsbStreamOverhead;
    plan.read(bytes,
              ReadKind::image,
              ImageReadMeta{
                .lines = lines,
                .stride = raw_stride,
                .valid_row_bytes = window_bytes,
                .bytes_per_sample = static_cast<std::uint8_t>(bytes_sample),
                .channels = 3,
              });
    remaining_lines -= lines;
  }

  return steps;
}

} // namespace scanner::core::detail
