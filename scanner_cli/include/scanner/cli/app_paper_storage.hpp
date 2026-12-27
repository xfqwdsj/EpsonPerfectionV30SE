#ifndef SCANNER_SCANNER_CLI_INCLUDE_SCANNER_CLI_APP_PAPER_STORAGE_HPP
#define SCANNER_SCANNER_CLI_INCLUDE_SCANNER_CLI_APP_PAPER_STORAGE_HPP

#include "scanner/cli/common.hpp"

#include <filesystem>
#include <vector>

namespace scanner::cli {

/**
 * @brief Loads the shared application custom paper list from a data directory.
 * @param app_data_directory Application support directory; empty disables persistence.
 * @return Parsed custom paper entries; missing files and malformed lines are skipped.
 */
[[nodiscard]] auto load_custom_papers(const std::filesystem::path& app_data_directory)
  -> std::vector<PaperSpec>;

/**
 * @brief Saves the shared application custom paper list.
 * @param app_data_directory Application support directory.
 * @param papers Custom paper entries to persist.
 * @return Success or file-system error.
 */
[[nodiscard]] auto save_custom_papers(const std::filesystem::path& app_data_directory,
                                      const std::vector<PaperSpec>& papers) -> Result<void>;

} // namespace scanner::cli

#endif // SCANNER_SCANNER_CLI_INCLUDE_SCANNER_CLI_APP_PAPER_STORAGE_HPP
