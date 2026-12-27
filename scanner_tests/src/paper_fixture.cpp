#include "scanner/cli/app_paper_storage.hpp"
#include "scanner/cli/common.hpp"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <print>
#include <span>
#include <string_view>
#include <vector>

auto main(const int argc, char* const* argv) -> int try {
  const std::span arguments(argv, static_cast<std::size_t>(argc > 0 ? argc : 0));
  if (arguments.size() != 3) {
    std::println(stderr, "usage: scanner_paper_fixture COMMAND DIRECTORY");
    return 2;
  }

  const std::string_view command = arguments.subspan(1, 1).front();
  if (command != "--write-paper-fixture" && command != "--verify-paper-fixture") {
    std::println(stderr, "unknown paper fixture command: {}", command);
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
} catch (const std::exception& error) {
  static_cast<void>(std::fputs("paper fixture failed: ", stderr));
  static_cast<void>(std::fputs(error.what(), stderr));
  static_cast<void>(std::fputc('\n', stderr));
  return 1;
} catch (...) {
  static_cast<void>(std::fputs("paper fixture failed: unknown exception\n", stderr));
  return 1;
}
