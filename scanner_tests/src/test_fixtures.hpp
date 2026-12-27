#ifndef SCANNER_TESTS_SRC_TEST_FIXTURES_HPP
#define SCANNER_TESTS_SRC_TEST_FIXTURES_HPP

#include "test_support.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

namespace scanner_test {

struct TempFile {
  std::filesystem::path path;

  explicit TempFile(std::string_view stem);
  ~TempFile();

  TempFile(const TempFile&) = delete;
  auto operator=(const TempFile&) -> TempFile& = delete;
  TempFile(TempFile&&) = delete;
  auto operator=(TempFile&&) -> TempFile& = delete;
};

[[nodiscard]] auto write_bytes(const std::filesystem::path& path, std::span<const Byte> bytes) -> bool;
[[nodiscard]] auto read_bytes(const std::filesystem::path& path) -> std::vector<Byte>;
[[nodiscard]] auto make_synthetic_firmware() -> std::vector<Byte>;
[[nodiscard]] auto synthetic_checksum(std::span<const Byte> firmware) -> std::uint8_t;
[[nodiscard]] auto real_v30se_info_block() -> std::array<Byte, 42>;

} // namespace scanner_test

#endif // SCANNER_TESTS_SRC_TEST_FIXTURES_HPP
