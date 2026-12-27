#include "scanner/core/transport.hpp"
#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "test_cases.hpp"
#include "test_support.hpp"
#include <ios>
#include <memory>

#if SCANNER_HAVE_CLI_COMMON
#include "scanner/cli/common.hpp"
#include "scanner/transport/registry.hpp"
#include "scanner/transport/registry_c_api.h"

#if SCANNER_HAVE_CLI_APP_PAPER_STORAGE
#include "diagnostic_format.hpp"
#include "scanner/cli/app_paper_storage.hpp"
#include "scanner/core/error.hpp"
#include "scanner/scanner_transport_support.h"
#include <array>
#include <span>
#endif
#if SCANNER_HAVE_MOCK
#include <charconv>
#endif

#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using namespace scanner_test;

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

void test_cli_optional_paper_capabilities() {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  auto directory = std::filesystem::temp_directory_path() / ("v30se_cli_optional_" + std::to_string(stamp));
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  EXPECT_FALSE(static_cast<bool>(error));

  constexpr double width_inches = 1.0;
  constexpr double height_inches = 1.0;
  {
    std::ofstream custom(directory / "custom-papers.v30", std::ios::trunc);
    custom << "V30Scan-CustomPapers-1\n"
              "custom.optional\tOptional Custom\t1\t1\n";
  }

  scanner::cli::PlatformServices services = make_test_cli_services();
  services.system_papers = [] -> std::vector<scanner::cli::PaperSpec> {
    return {
      scanner::cli::PaperSpec{
        .id = "system.optional",
        .name = "Optional System",
        .width_inches = width_inches,
        .height_inches = height_inches,
        .source = scanner::cli::PaperSource::system,
      },
    };
  };
  services.app_data_directory = [&directory] -> std::filesystem::path { return directory; };

  const auto scan_paper = [&](const scanner::cli::PlatformServices& scan_services,
                              const std::string_view paper,
                              const std::string_view output_name) -> int {
    return scanner::cli::run_cli(
      {
        "mock-scan",
        "--output",
        (directory / std::string(output_name)).string(),
        "--dpi",
        "100",
        "--processing",
        "cpu",
        "--paper",
        std::string(paper),
      },
      scan_services);
  };

  EXPECT_EQ(scanner::cli::run_cli({"papers", "list"}, services), 0);
  EXPECT_EQ(scan_paper(services, "builtin.photo4x6", "builtin.png"), 0);
  EXPECT_EQ(scan_paper(services, "1x1", "inline.png"), 0);

#if SCANNER_HAVE_CLI_SYSTEM_PAPERS
  EXPECT_EQ(scan_paper(services, "system.optional", "system.png"), 0);
#else
  EXPECT_TRUE(scan_paper(services, "system.optional", "system.png") != 0);
#endif

#if SCANNER_HAVE_CLI_APP_PAPER_STORAGE
  EXPECT_EQ(scan_paper(services, "custom.optional", "custom.png"), 0);
#else
  EXPECT_TRUE(scan_paper(services, "custom.optional", "custom.png") != 0);
#endif

  auto no_system = services;
  no_system.system_papers = [] -> std::vector<scanner::cli::PaperSpec> {
    return std::vector<scanner::cli::PaperSpec>{};
  };
  EXPECT_EQ(scan_paper(no_system, "builtin.photo4x6", "no-system.png"), 0);

  const int add_result = scanner::cli::run_cli({"papers", "add", "Optional Paper", "1x1"}, services);
#if SCANNER_HAVE_CLI_APP_PAPER_STORAGE
  EXPECT_EQ(add_result, 0);
  const auto stored = scanner::cli::load_custom_papers(directory);
  EXPECT_EQ(stored.size(), std::size_t{2U});
  std::string added_id;
  for (const auto& paper : stored) {
    if (paper.name == "Optional Paper") {
      added_id = paper.id;
    }
  }
  EXPECT_FALSE(added_id.empty());
  if (!added_id.empty()) {
    EXPECT_EQ(scanner::cli::run_cli({"papers", "delete", added_id}, services), 0);
  }
  EXPECT_EQ(scanner::cli::load_custom_papers(directory).size(), std::size_t{1U});

  auto no_storage = services;
  no_storage.app_data_directory = {};
  EXPECT_TRUE(scanner::cli::run_cli({"papers", "add", "No Storage", "1x1"}, no_storage) != 0);
  EXPECT_TRUE(scanner::cli::run_cli({"papers", "delete", "custom.optional"}, no_storage) != 0);

  auto empty_storage = services;
  empty_storage.app_data_directory = [] -> std::filesystem::path { return std::filesystem::path{}; };
  EXPECT_TRUE(scanner::cli::run_cli({"papers", "add", "Empty Storage", "1x1"}, empty_storage) != 0);

  auto blocked_path = directory / "blocked-path";
  {
    std::ofstream blocked(blocked_path, std::ios::trunc);
    blocked << "not a directory\n";
  }
  auto blocked_storage = services;
  blocked_storage.app_data_directory = [&blocked_path] -> std::filesystem::path { return {blocked_path}; };
  EXPECT_TRUE(scanner::cli::run_cli({"papers", "add", "Blocked", "1x1"}, blocked_storage) != 0);
#else
  EXPECT_TRUE(add_result != 0);
  EXPECT_TRUE(scanner::cli::run_cli({"papers", "delete", "custom.optional"}, services) != 0);
#endif

  std::filesystem::remove_all(directory, error);
  EXPECT_FALSE(static_cast<bool>(error));
}

#if SCANNER_HAVE_CLI_APP_PAPER_STORAGE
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
#endif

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
#endif
