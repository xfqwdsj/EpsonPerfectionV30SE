#include "scanner/cli/platform.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <pwd.h>
#include <unistd.h>

namespace {

constexpr std::size_t kPasswdBufferBytes = 16'384U;

} // namespace

namespace scanner::cli {

auto resolve_platform_app_data_directory() -> std::filesystem::path {
  passwd entry{};
  std::array<char, kPasswdBufferBytes> buffer{};
  passwd* result = nullptr;
  if (getpwuid_r(getuid(), &entry, buffer.data(), buffer.size(), &result) == 0 && result != nullptr &&
      result->pw_dir != nullptr) {
    return std::filesystem::path(result->pw_dir) / "Library" / "Containers" / "top.ltfan.V30Scan" / "Data" /
           "Library" / "Application Support" / "V30Scan";
  }
  return {};
}

} // namespace scanner::cli
