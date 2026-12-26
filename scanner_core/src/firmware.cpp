#include "scanner/core/firmware.hpp"

#include "scanner/core/detail/numeric.hpp"
#include "scanner/core/detail/v30se_constants.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/sha256.hpp"
#include "scanner/scanner_diagnostics.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <ios>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace scanner::core {
namespace {

[[nodiscard]] auto equals_ascii_case_insensitive(const std::string_view lhs,
                                                 const std::string_view rhs) noexcept -> bool {
  if (lhs.size() != rhs.size()) {
    return false;
  }
  const auto lower_ascii = [](const char value) noexcept -> char {
    return value >= 'A' && value <= 'Z' ? static_cast<char>(value - 'A' + 'a') : value;
  };
  return std::ranges::equal(lhs, rhs, [&lower_ascii](const char left, const char right) noexcept -> bool {
    return lower_ascii(left) == lower_ascii(right);
  });
}

} // namespace

auto classify_firmware(const std::string_view sha256_hex) noexcept -> FirmwareOrigin {
  if (equals_ascii_case_insensitive(sha256_hex, kV30SeWindowsFirmwareSha256)) {
    return FirmwareOrigin::v30_se_windows;
  }
  if (equals_ascii_case_insensitive(sha256_hex, kReferenceV30WindowsFirmwareSha256)) {
    return FirmwareOrigin::reference_v30_windows;
  }
  if (equals_ascii_case_insensitive(sha256_hex, kReferenceGtf720LinuxFirmwareSha256)) {
    return FirmwareOrigin::reference_gt_f720_linux;
  }
  return FirmwareOrigin::unverified;
}

auto firmware_origin_name(const FirmwareOrigin origin) noexcept -> std::string_view {
  switch (origin) {
  case FirmwareOrigin::v30_se_windows:
    return "v30_se_windows";
  case FirmwareOrigin::reference_v30_windows:
    return "reference_v30_windows";
  case FirmwareOrigin::reference_gt_f720_linux:
    return "reference_gt_f720_linux";
  case FirmwareOrigin::unverified:
    return "unverified";
  }
  return "unverified";
}

auto parse_firmware(std::span<const std::byte> file_bytes, const FirmwarePolicy& policy)
  -> Result<FirmwareImage> {
  constexpr std::size_t kHeaderBytes = 0x100;
  constexpr std::size_t kPayloadBytes = 0x10001;
  if (file_bytes.size() < kHeaderBytes + kPayloadBytes) {
    return std::unexpected(make_size_error(SCANNER_STATUS_FIRMWARE_MISMATCH,
                                           SCANNER_DIAGNOSTIC_FIRMWARE_TOO_SHORT,
                                           kHeaderBytes + kPayloadBytes,
                                           file_bytes.size()));
  }
  constexpr std::array kEdlaMagic{'E', 'D', 'L', 'A'};
  for (std::size_t i = 0; i < kEdlaMagic.size(); ++i) {
    if (std::to_integer<char>(detail::precondition_at(file_bytes, i)) != kEdlaMagic.at(i)) {
      return std::unexpected(
        make_error(SCANNER_STATUS_FIRMWARE_MISMATCH, SCANNER_DIAGNOSTIC_FIRMWARE_INVALID_CONTAINER));
    }
  }

  const std::string digest = sha256_hex(file_bytes);
  const FirmwareOrigin origin = classify_firmware(digest);

  if (!policy.expected_sha256.empty()) {
    if (!equals_ascii_case_insensitive(policy.expected_sha256, digest)) {
      return std::unexpected(
        make_error(SCANNER_STATUS_FIRMWARE_MISMATCH, SCANNER_DIAGNOSTIC_FIRMWARE_HASH_MISMATCH));
    }
  } else if (origin == FirmwareOrigin::reference_v30_windows ||
             origin == FirmwareOrigin::reference_gt_f720_linux) {
    if (!policy.allow_reference_firmware) {
      return std::unexpected(
        make_error(SCANNER_STATUS_FIRMWARE_MISMATCH, SCANNER_DIAGNOSTIC_FIRMWARE_REFERENCE_REJECTED));
    }
  } else if (origin == FirmwareOrigin::unverified && !policy.allow_unverified) {
    return std::unexpected(
      make_error(SCANNER_STATUS_FIRMWARE_MISMATCH, SCANNER_DIAGNOSTIC_FIRMWARE_UNRECOGNIZED));
  }

  FirmwareImage image;
  image.body.resize(kPayloadBytes);
  std::copy_n(
    file_bytes.begin() + kHeaderBytes, static_cast<std::ptrdiff_t>(kPayloadBytes), image.body.begin());
  std::uint32_t sum = 0;
  for (std::size_t i = 0; i < detail::kFirmwareBodyBytes; ++i) {
    sum += std::to_integer<std::uint8_t>(image.body.at(i));
    sum &= detail::kByteMask;
  }
  image.body.at(detail::kFirmwareBodyBytes) = static_cast<std::byte>(sum & detail::kByteMask);
  image.sha256 = digest;
  image.origin = origin;
  return image;
}

auto load_firmware_file(const std::filesystem::path& path, const FirmwarePolicy& policy)
  -> Result<FirmwareImage> {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    return std::unexpected(
      make_path_error(SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_FIRMWARE_OPEN_FAILED, path.string()));
  }
  input.seekg(0, std::ios::end);
  const auto end = input.tellg();
  if (end < 0) {
    return std::unexpected(
      make_path_error(SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_FIRMWARE_SIZE_QUERY_FAILED, path.string()));
  }
  std::vector<char> bytes(static_cast<std::size_t>(end));
  input.seekg(0, std::ios::beg);
  if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) {
    return std::unexpected(
      make_path_error(SCANNER_STATUS_IO, SCANNER_DIAGNOSTIC_FIRMWARE_READ_FAILED, path.string()));
  }
  return parse_firmware(std::as_bytes(std::span(bytes)), policy);
}

} // namespace scanner::core
