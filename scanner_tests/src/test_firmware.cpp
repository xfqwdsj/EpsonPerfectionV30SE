#include "scanner/scanner_diagnostics.h"
#include "test_cases.hpp"
#include "test_fixtures.hpp"
#include "test_support.hpp"

#include "scanner/core/firmware.hpp"
#include "scanner/core/sha256.hpp"

#include <cstddef>
#include <filesystem>
#include <source_location>
#include <string>
#include <string_view>
#include <vector>

using namespace scanner_test;

using scanner::core::FirmwareOrigin;
using scanner::core::FirmwarePolicy;

void test_sha256_and_firmware() {
  constexpr std::string_view abc = "abc";
  const auto digest = scanner::core::sha256(as_byte_view(abc));
  EXPECT_EQ(scanner::core::hex_encode(as_byte_view(digest)),
            std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  constexpr std::string_view empty;
  const auto empty_digest = scanner::core::sha256(as_byte_view(empty));
  EXPECT_EQ(scanner::core::hex_encode(as_byte_view(empty_digest)),
            std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));

  std::vector<Byte> firmware = make_synthetic_firmware();
  const std::string synthetic_hash = scanner::core::sha256_hex(firmware);
  FirmwarePolicy unverified;
  unverified.allow_unverified = true;
  auto parsed = scanner::core::parse_firmware(firmware, unverified);
  EXPECT_OK(parsed);
  if (parsed) {
    EXPECT_EQ(parsed->body.size(), std::size_t{0x10001});
    EXPECT_EQ(parsed->origin, FirmwareOrigin::unverified);
    EXPECT_EQ(parsed->checksum(), synthetic_checksum(firmware));
    EXPECT_EQ(parsed->sha256, synthetic_hash);
  }
  EXPECT_ERROR(scanner::core::parse_firmware(firmware, {}), SCANNER_STATUS_FIRMWARE_MISMATCH);

  FirmwarePolicy exact;
  exact.expected_sha256 = synthetic_hash;
  auto exact_result = scanner::core::parse_firmware(firmware, exact);
  EXPECT_OK(exact_result);
  if (exact_result) {
    EXPECT_EQ(exact_result->sha256, synthetic_hash);
  }

  FirmwarePolicy wrong_hash;
  wrong_hash.expected_sha256 = std::string(64, '0');
  EXPECT_ERROR(scanner::core::parse_firmware(firmware, wrong_hash), SCANNER_STATUS_FIRMWARE_MISMATCH);
  std::vector truncated(firmware.begin(), firmware.begin() + 0x100);
  EXPECT_ERROR(scanner::core::parse_firmware(truncated, unverified), SCANNER_STATUS_FIRMWARE_MISMATCH);
  std::vector<Byte> bad_magic = firmware;
  bad_magic.at(0) = make_byte('X');
  EXPECT_ERROR(scanner::core::parse_firmware(bad_magic, unverified), SCANNER_STATUS_FIRMWARE_MISMATCH);

  TempFile const firmware_file("firmware.bin");
  if (!write_bytes(firmware_file.path, firmware)) {
    report_failure(std::source_location::current(), "write synthetic firmware file");
    return;
  }
  auto loaded = scanner::core::load_firmware_file(firmware_file.path, exact);
  EXPECT_OK(loaded);
  if (loaded) {
    EXPECT_EQ(loaded->sha256, synthetic_hash);
  }
  std::filesystem::path missing_firmware_path = firmware_file.path;
  missing_firmware_path += ".missing";
  EXPECT_ERROR(scanner::core::load_firmware_file(missing_firmware_path, exact), SCANNER_STATUS_IO);

  EXPECT_EQ(scanner::core::classify_firmware(scanner::core::kV30SeWindowsFirmwareSha256),
            FirmwareOrigin::v30_se_windows);
  EXPECT_EQ(scanner::core::classify_firmware(scanner::core::kReferenceV30WindowsFirmwareSha256),
            FirmwareOrigin::reference_v30_windows);
  EXPECT_EQ(scanner::core::classify_firmware(scanner::core::kReferenceGtf720LinuxFirmwareSha256),
            FirmwareOrigin::reference_gt_f720_linux);
  EXPECT_EQ(scanner::core::classify_firmware("not-a-hash"), FirmwareOrigin::unverified);
}
