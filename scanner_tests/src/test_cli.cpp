#include "scanner/core/transport.hpp"
#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "test_cases.hpp"
#include "test_support.hpp"
#include <cstdio>
#include <ios>
#include <memory>

#if SCANNER_HAVE_CLI_COMMON
#include "diagnostic_format.hpp"
#include "scanner/cli/common.hpp"
#include "scanner/core/error.hpp"
#include "scanner/scanner_transport_support.h"
#include "scanner/transport/registry.hpp"
#include "scanner/transport/registry_c_api.h"

#include <array>
#include <bit>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using namespace scanner_test;

#if SCANNER_HAVE_MOCK
namespace {
[[nodiscard]] auto make_test_cli_services() -> scanner::cli::PlatformServices {
  scanner::cli::PlatformServices services;
  services.transport_backend_available = [](const scanner_transport_backend backend) -> bool {
    scanner_transport_backend_info info{};
    auto result = scanner_transport_backend_get_info(backend, &info);
    const bool available = result.status == SCANNER_STATUS_OK && info.available != 0U;
    scanner_result_free(&result);
    return available;
  };
  services.create_transport =
    [](const scanner_transport_backend backend) -> std::shared_ptr<scanner::core::Transport> {
    return scanner::transport::create_transport(backend);
  };
  return services;
}

} // namespace
#endif

void test_cli_custom_paper_persistence() {
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
  constexpr std::array<std::int64_t, 2U> allowed_backend_ids{0, 2};
  constexpr std::string_view allowed_backend_ids_text = "{0, 2}";
#else
  constexpr std::array<std::int64_t, 2U> allowed_backend_ids{0, 1};
  constexpr std::string_view allowed_backend_ids_text = "{0, 1}";
#endif
  const auto invalid_backend =
    scanner::core::make_allowed_values_error(SCANNER_STATUS_INVALID_ARGUMENT,
                                             SCANNER_DIAGNOSTIC_INVALID_BACKEND_KIND,
                                             1,
                                             std::span<const std::int64_t>{allowed_backend_ids});
  EXPECT_EQ(scanner::cli::detail::format_core_error(invalid_backend),
            std::string("invalid transport backend kind (value 1, allowed values ") +
              std::string(allowed_backend_ids_text) + ") [diagnostic 14]");

  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto directory =
    std::filesystem::temp_directory_path() / ("v30se_cli_papers_" + std::to_string(stamp));
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  EXPECT_FALSE(static_cast<bool>(error));

  constexpr double width_inches = 100.0 / 25.4;
  constexpr double height_inches = 200.0 / 25.4;
  const std::vector papers{
    scanner::cli::PaperSpec{
      .id = "custom.exact",
      .name = "Exact Paper",
      .width_inches = width_inches,
      .height_inches = height_inches,
      .source = scanner::cli::PaperSource::custom,
    },
    scanner::cli::PaperSpec{
      .id = "custom.invalid",
      .name = "Invalid Paper",
      .width_inches = 0.1,
      .height_inches = 12.0,
      .source = scanner::cli::PaperSource::custom,
    },
  };
  EXPECT_OK(scanner::cli::save_custom_papers(directory, papers));

  const auto loaded = scanner::cli::load_custom_papers(directory);
  EXPECT_EQ(loaded.size(), std::size_t{1});
  if (!loaded.empty()) {
    EXPECT_EQ(loaded.front().id, std::string("custom.exact"));
    EXPECT_EQ(loaded.front().name, std::string("Exact Paper"));
    EXPECT_EQ(std::bit_cast<std::uint64_t>(loaded.front().width_inches),
              std::bit_cast<std::uint64_t>(width_inches));
    EXPECT_EQ(std::bit_cast<std::uint64_t>(loaded.front().height_inches),
              std::bit_cast<std::uint64_t>(height_inches));
    EXPECT_EQ(loaded.front().source, scanner::cli::PaperSource::custom);
  }

  {
    const auto paper_path = directory / "custom-papers.v30";
    std::ofstream swift_written(paper_path, std::ios::trunc);
    swift_written << "V30Scan-CustomPapers-1\n"
                     "custom.swift\tSwift Paper\t3.937007874015748\t7.874015748031496\n";
  }
  const auto swift_loaded = scanner::cli::load_custom_papers(directory);
  EXPECT_EQ(swift_loaded.size(), std::size_t{1});
  if (!swift_loaded.empty()) {
    EXPECT_EQ(std::bit_cast<std::uint64_t>(swift_loaded.front().width_inches),
              std::bit_cast<std::uint64_t>(width_inches));
    EXPECT_EQ(std::bit_cast<std::uint64_t>(swift_loaded.front().height_inches),
              std::bit_cast<std::uint64_t>(height_inches));
  }

  std::filesystem::remove_all(directory, error);
  EXPECT_FALSE(static_cast<bool>(error));
}

#if SCANNER_HAVE_MOCK
namespace {

[[nodiscard]] auto read_recipe_value(const std::filesystem::path& path, const std::string_view key)
  -> std::string {
  std::ifstream input(path);
  std::string line;
  const std::string prefix = std::string(key) + '=';
  while (std::getline(input, line)) {
    if (line.starts_with(prefix)) {
      return line.substr(prefix.size());
    }
  }
  return {};
}

[[nodiscard]] auto parse_exact_double(const std::string_view text, double& value) -> bool {
  if (text.empty()) {
    return false;
  }
  const auto* const begin = std::to_address(text.begin());
  const auto* const end = std::to_address(text.end());
  const auto [ptr, ec] = std::from_chars(begin, end, value);
  return ec == std::errc{} && ptr == end;
}

} // namespace

void test_cli_recipe_persistence_and_diagnostics() {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto directory =
    std::filesystem::temp_directory_path() / ("v30se_cli_recipe_" + std::to_string(stamp));
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  EXPECT_FALSE(static_cast<bool>(error));
  const scanner::cli::PlatformServices services = make_test_cli_services();

  double empty_recipe_value = 0.0;
  EXPECT_FALSE(parse_exact_double({}, empty_recipe_value));
  EXPECT_FALSE(parse_exact_double(" ", empty_recipe_value));

  const auto gamma_recipe = directory / "gamma.v30";
  EXPECT_EQ(scanner::cli::run_cli({"mock-scan",
                                   "--output",
                                   (directory / "gamma.png").string(),
                                   "--width",
                                   "64",
                                   "--height",
                                   "64",
                                   "--processing",
                                   "cpu",
                                   "--gamma",
                                   "0.00001",
                                   "--recipe-save",
                                   gamma_recipe.string()},
                                  services),
            0);
  double persisted_gamma = 0.0;
  EXPECT_TRUE(parse_exact_double(read_recipe_value(gamma_recipe, "gamma"), persisted_gamma));
  EXPECT_EQ(std::bit_cast<std::uint64_t>(persisted_gamma), std::bit_cast<std::uint64_t>(0.00001));
  EXPECT_EQ(scanner::cli::run_cli({"mock-scan",
                                   "--output",
                                   (directory / "gamma_reloaded.png").string(),
                                   "--processing",
                                   "cpu",
                                   "--recipe-load",
                                   gamma_recipe.string()},
                                  services),
            0);

  const auto crop_recipe = directory / "crop.v30";
  EXPECT_EQ(scanner::cli::run_cli({"mock-scan",
                                   "--output",
                                   (directory / "crop.png").string(),
                                   "--width",
                                   "64",
                                   "--height",
                                   "64",
                                   "--processing",
                                   "cpu",
                                   "--crop",
                                   "0,0,0.00001,1",
                                   "--recipe-save",
                                   crop_recipe.string()},
                                  services),
            0);
  double persisted_crop_width = 0.0;
  EXPECT_TRUE(parse_exact_double(read_recipe_value(crop_recipe, "crop.width"), persisted_crop_width));
  EXPECT_EQ(std::bit_cast<std::uint64_t>(persisted_crop_width), std::bit_cast<std::uint64_t>(0.00001));
  EXPECT_EQ(scanner::cli::run_cli({"mock-scan",
                                   "--output",
                                   (directory / "crop_reloaded.png").string(),
                                   "--processing",
                                   "cpu",
                                   "--recipe-load",
                                   crop_recipe.string()},
                                  services),
            0);

  const auto inline_one = directory / "inline_one.v30";
  const auto inline_two = directory / "inline_two.v30";
  EXPECT_EQ(scanner::cli::run_cli({"mock-scan",
                                   "--output",
                                   (directory / "inline_one.png").string(),
                                   "--width",
                                   "64",
                                   "--height",
                                   "64",
                                   "--processing",
                                   "cpu",
                                   "--paper",
                                   "1.001x1.001",
                                   "--recipe-save",
                                   inline_one.string()},
                                  services),
            0);
  EXPECT_EQ(scanner::cli::run_cli({"mock-scan",
                                   "--output",
                                   (directory / "inline_two.png").string(),
                                   "--width",
                                   "64",
                                   "--height",
                                   "64",
                                   "--processing",
                                   "cpu",
                                   "--paper",
                                   "1.002x1.002",
                                   "--recipe-save",
                                   inline_two.string()},
                                  services),
            0);
  const auto inline_one_id = read_recipe_value(inline_one, "scan.paper.id");
  const auto inline_two_id = read_recipe_value(inline_two, "scan.paper.id");
  EXPECT_TRUE(inline_one_id.starts_with("inline."));
  EXPECT_TRUE(inline_two_id.starts_with("inline."));
  EXPECT_TRUE(inline_one_id != inline_two_id);

  std::filesystem::remove_all(directory, error);
  EXPECT_FALSE(static_cast<bool>(error));
}
#endif

auto run_paper_fixture_command(const int argc, char* const* argv) -> int {
  const std::span arguments(argv, static_cast<std::size_t>(argc > 0 ? argc : 0));
  if (arguments.size() < 2) {
    return -1;
  }
  const std::string_view command = arguments.subspan(1, 1).front();
  if (command != "--write-paper-fixture" && command != "--verify-paper-fixture") {
    return -1;
  }
  if (arguments.size() != 3) {
    std::println(stderr, "{} requires a directory argument", command);
    return 2;
  }

  constexpr double width_inches = 100.0 / 25.4;
  constexpr double height_inches = 200.0 / 25.4;
  const std::filesystem::path directory = arguments.subspan(2, 1).front();
  if (command == "--write-paper-fixture") {
    const std::vector papers{
      scanner::cli::PaperSpec{
        .id = "custom.cpp",
        .name = "C++ Paper",
        .width_inches = width_inches,
        .height_inches = height_inches,
        .source = scanner::cli::PaperSource::custom,
      },
    };
    if (const auto saved = scanner::cli::save_custom_papers(directory, papers); !saved) {
      std::println(stderr, "paper fixture write failed: {}", saved.error().message);
      return 1;
    }
    return 0;
  }

  const auto loaded = scanner::cli::load_custom_papers(directory);
  if (loaded.size() != 1) {
    std::println(stderr, "paper fixture read failed: expected 1 entry, got {}", loaded.size());
    return 1;
  }
  if (const auto& paper = loaded.front();
      paper.id != "custom.swift" || paper.name != "Swift Paper" ||
      std::bit_cast<std::uint64_t>(paper.width_inches) != std::bit_cast<std::uint64_t>(width_inches) ||
      std::bit_cast<std::uint64_t>(paper.height_inches) != std::bit_cast<std::uint64_t>(height_inches)) {
    std::println(stderr, "paper fixture read failed: Swift values did not round-trip exactly");
    return 1;
  }
  return 0;
}
#endif
