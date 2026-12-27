#ifndef SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_FIRMWARE_HPP
#define SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_FIRMWARE_HPP

#include "scanner/core/detail/v30se_constants.hpp"
#include "scanner/core/error.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace scanner::core {

inline constexpr std::string_view kV30SeWindowsFirmwareSha256 =
  "84a0a72b820445c38b05666ebb4f536fe0ae9f0a4010de259edc1c45404eb732";
inline constexpr std::string_view kReferenceV30WindowsFirmwareSha256 =
  "936f78592f9e3086104f809886a4beabc3c238e3c068a94a78415519c9947203";
inline constexpr std::string_view kReferenceGtf720LinuxFirmwareSha256 =
  "ed5af9163e1fa54596cbcbc335bd9e598e235c330affa3d2ab032a7a0aa00413";

/** @brief Firmware origin classification separating V30 SE from reference platform assets. */
enum class FirmwareOrigin : std::uint8_t {
  v30_se_windows,
  reference_v30_windows,
  reference_gt_f720_linux,
  unverified,
};

/** @brief Firmware loading and SHA-256 policy. */
struct FirmwarePolicy {
  bool allow_reference_firmware{false};
  bool allow_unverified{false};
  std::string expected_sha256;
};

/** @brief Firmware payload extracted from an EDLA container with a repaired checksum byte. */
struct FirmwareImage {
  std::vector<std::byte> body; // 65,537 bytes: 65,536 payload bytes followed by one checksum byte.
  std::string sha256;
  FirmwareOrigin origin{FirmwareOrigin::unverified};

  /**
   * @brief Returns a read-only view of the first 65,536 payload bytes.
   * @return Read-only span.
   */
  [[nodiscard]] auto main_body() const noexcept -> std::span<const std::byte> {
    return std::span(body).first(body.size() > detail::kFirmwareBodyBytes ? detail::kFirmwareBodyBytes
                                                                          : body.size());
  }

  /**
   * @brief Returns the final checksum byte written over the payload's last byte.
   * @return Checksum byte.
   */
  [[nodiscard]] auto checksum() const noexcept -> std::uint8_t {
    return body.empty() ? 0 : std::to_integer<std::uint8_t>(body.back());
  }
};

/**
 * @brief Classifies a SHA-256 hexadecimal string into a known firmware origin.
 * @param sha256_hex 64-character hexadecimal string (case-insensitive).
 * @return Origin classification.
 */
[[nodiscard]] auto classify_firmware(std::string_view sha256_hex) noexcept -> FirmwareOrigin;

/**
 * @brief Parses and validates an Epson EDLA firmware container.
 * @details Requires at least the 0x100-byte EDLA header plus the 0x10001-byte payload and
 * checks the four-byte EDLA magic. The payload's final byte is replaced with the modulo-256
 * sum of the preceding 65,536 bytes. When policy.expected_sha256 is non-empty it must match
 * the full file hash; otherwise known reference hashes and unrecognized hashes are subject to
 * the policy flags.
 * @param file_bytes Raw firmware file contents (typically 65,793 bytes).
 * @param policy Hash and reference-asset policy.
 * @return Validated firmware image or error.
 */
[[nodiscard]] auto parse_firmware(std::span<const std::byte> file_bytes, const FirmwarePolicy& policy = {})
  -> Result<FirmwareImage>;

/**
 * @brief Loads a firmware file from disk and calls parse_firmware.
 * @param path Firmware file path.
 * @param policy Validation policy.
 * @return Firmware image or error.
 */
[[nodiscard]] auto load_firmware_file(const std::filesystem::path& path, const FirmwarePolicy& policy = {})
  -> Result<FirmwareImage>;

/**
 * @brief Converts a firmware origin to a stable name.
 * @param origin Firmware origin.
 * @return Stable name view.
 */
[[nodiscard]] auto firmware_origin_name(FirmwareOrigin origin) noexcept -> std::string_view;

} // namespace scanner::core

#endif // SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_FIRMWARE_HPP
