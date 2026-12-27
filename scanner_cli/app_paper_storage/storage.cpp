#include "scanner/cli/app_paper_storage.hpp"
#include "scanner/cli/common.hpp"
#include "scanner/scanner_diagnostics.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace scanner::cli {
namespace {

constexpr std::string_view kCustomPaperMagic = "V30Scan-CustomPapers-1";

auto trim_copy(const std::string_view text) -> std::string {
  std::size_t begin = 0;
  std::size_t end = text.size();
  while (begin < end && std::isspace(static_cast<unsigned char>(text.at(begin))) != 0) {
    ++begin;
  }
  while (end > begin && std::isspace(static_cast<unsigned char>(text.at(end - 1))) != 0) {
    --end;
  }
  return std::string(text.substr(begin, end - begin));
}

template <typename T> auto parse_number(const std::string_view text, T& value) -> bool {
  if (text.empty()) {
    return false;
  }
  const auto* const begin = std::to_address(text.begin());
  const auto* const end = std::to_address(text.end());
  const auto result = std::from_chars(begin, end, value);
  return result.ec == std::errc{} && result.ptr == end;
}

template <typename T> auto parse_number_trimmed(const std::string_view text, T& value) -> bool {
  const auto trimmed = trim_copy(text);
  return !trimmed.empty() && parse_number(trimmed, value);
}

auto sanitize_field(std::string text) -> std::string {
  std::ranges::replace_if(
    text, [](const char value) -> bool { return value == '\t' || value == '\r' || value == '\n'; }, ' ');
  return trim_copy(text);
}

auto custom_papers_path(const std::filesystem::path& app_data_directory) -> std::filesystem::path {
  return app_data_directory / "custom-papers.v30";
}

[[nodiscard]] auto valid_custom_paper(const PaperSpec& paper) -> bool {
  return !paper.id.empty() && !paper.name.empty() &&
         validate_paper_dimensions(paper.width_inches, paper.height_inches).has_value();
}

} // namespace

auto load_custom_papers(const std::filesystem::path& app_data_directory) -> std::vector<PaperSpec> {
  std::vector<PaperSpec> papers;
  if (app_data_directory.empty()) {
    return papers;
  }
  std::ifstream input(custom_papers_path(app_data_directory));
  if (!input) {
    return papers;
  }
  std::string line;
  if (!std::getline(input, line) || trim_copy(line) != kCustomPaperMagic) {
    return papers;
  }
  while (std::getline(input, line)) {
    if (trim_copy(line).empty()) {
      continue;
    }
    std::array<std::string, 4> fields;
    std::size_t start = 0;
    for (auto& field : fields) {
      if (const auto end = line.find('\t', start); end == std::string::npos) {
        field = line.substr(start);
        start = line.size();
      } else {
        field = line.substr(start, end - start);
        start = end + 1;
      }
      field = trim_copy(field);
    }
    PaperSpec paper;
    paper.id = fields.at(0);
    paper.name = fields.at(1);
    paper.source = PaperSource::custom;
    if (!parse_number_trimmed(fields.at(2), paper.width_inches) ||
        !parse_number_trimmed(fields.at(3), paper.height_inches)) {
      continue;
    }
    if (!valid_custom_paper(paper)) {
      continue;
    }
    papers.push_back(std::move(paper));
  }
  return papers;
}

auto save_custom_papers(const std::filesystem::path& app_data_directory, const std::vector<PaperSpec>& papers)
  -> Result<void> {
  if (app_data_directory.empty()) {
    return std::unexpected(
      Error{.status = SCANNER_STATUS_INVALID_ARGUMENT, .message = "custom paper storage directory is empty"});
  }
  std::error_code error;
  std::filesystem::create_directories(app_data_directory, error);
  if (error) {
    return std::unexpected(Error{
      .status = SCANNER_STATUS_IO,
      .message = "unable to create custom paper directory: " + error.message(),
    });
  }
  const auto destination = custom_papers_path(app_data_directory);
  const auto temporary = destination.string() + ".tmp";
  std::ofstream output(temporary, std::ios::trunc);
  if (!output) {
    return std::unexpected(
      Error{.status = SCANNER_STATUS_IO, .message = "unable to create custom paper file"});
  }
  output << kCustomPaperMagic << '\n';
  for (const auto& paper : papers) {
    if (!valid_custom_paper(paper)) {
      continue;
    }
    output << sanitize_field(paper.id) << '\t' << sanitize_field(paper.name) << '\t'
           << std::format("{}", paper.width_inches) << '\t' << std::format("{}", paper.height_inches) << '\n';
  }
  output.close();
  if (!output) {
    return std::unexpected(
      Error{.status = SCANNER_STATUS_IO, .message = "failed while writing custom paper file"});
  }
  std::filesystem::rename(temporary, destination, error);
  if (error) {
    std::error_code remove_error;
    std::filesystem::remove(temporary, remove_error);
    return std::unexpected(Error{
      .status = SCANNER_STATUS_IO,
      .message = "unable to replace custom paper file: " + error.message(),
    });
  }
  return {};
}

} // namespace scanner::cli
