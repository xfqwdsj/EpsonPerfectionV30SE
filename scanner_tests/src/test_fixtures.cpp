#include "test_fixtures.hpp"
#include "test_support.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace scanner_test {

namespace {

constexpr std::array<std::uint8_t, 42> kRealV30SeInfoBlockBytes{
  0x64, 0x00, 0x00, 0x00, 0x64, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x50, 0x03, 0x00, 0x00, 0x92, 0x04, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
  0x00, 0x03, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

[[nodiscard]] auto unique_suffix() -> std::string {
  static std::atomic<unsigned> counter{0};
  const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
  return std::to_string(ticks) + "_" + std::to_string(counter.fetch_add(1));
}

} // namespace

TempFile::TempFile(const std::string_view stem) {
  path = std::filesystem::temp_directory_path() / ("v30se_test_" + std::string(stem) + "_" + unique_suffix());
}

TempFile::~TempFile() {
  std::error_code error;
  std::filesystem::remove(path, error);
}

auto write_bytes(const std::filesystem::path& path, const std::span<const Byte> bytes) -> bool {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) {
    return false;
  }
  for (const auto byte : bytes) {
    output.put(static_cast<char>(std::to_integer<unsigned char>(byte)));
  }
  return static_cast<bool>(output);
}

auto read_bytes(const std::filesystem::path& path) -> std::vector<Byte> {
  std::ifstream input(path, std::ios::binary | std::ios::ate);
  if (!input) {
    return {};
  }
  const auto end = input.tellg();
  if (end <= 0) {
    return {};
  }
  std::vector<Byte> bytes(static_cast<std::size_t>(end));
  input.seekg(0, std::ios::beg);
  for (auto& byte : bytes) {
    char value = '\0';
    if (!input.get(value)) {
      return {};
    }
    byte = make_byte(static_cast<std::uint8_t>(static_cast<unsigned char>(value)));
  }
  return bytes;
}

auto make_synthetic_firmware() -> std::vector<Byte> {
  std::vector<Byte> firmware(0x10101);
  for (std::size_t i = 0; i < firmware.size(); ++i) {
    firmware.at(i) = make_byte(static_cast<std::uint8_t>(((i * 37U) + 11U) & 0xFFU));
  }
  firmware.at(0) = make_byte('E');
  firmware.at(1) = make_byte('D');
  firmware.at(2) = make_byte('L');
  firmware.at(3) = make_byte('A');
  return firmware;
}

auto synthetic_checksum(const std::span<const Byte> firmware) -> std::uint8_t {
  std::uint32_t sum = 0;
  for (const auto byte : firmware.subspan(0x100, 65536)) {
    sum = (sum + get_u8(byte)) & 0xFFU;
  }
  return static_cast<std::uint8_t>(sum);
}

auto real_v30se_info_block() -> std::array<Byte, 42> {
  std::array<Byte, 42> out{};
  for (std::size_t i = 0; i < out.size(); ++i) {
    out.at(i) = make_byte(kRealV30SeInfoBlockBytes.at(i));
  }
  return out;
}

} // namespace scanner_test
