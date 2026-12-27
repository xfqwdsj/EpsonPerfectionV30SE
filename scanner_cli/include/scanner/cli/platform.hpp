#ifndef SCANNER_SCANNER_CLI_INCLUDE_SCANNER_CLI_PLATFORM_HPP
#define SCANNER_SCANNER_CLI_INCLUDE_SCANNER_CLI_PLATFORM_HPP

#include "scanner/cli/common.hpp"

#include <filesystem>
#include <vector>

namespace scanner::cli {

#if SCANNER_HAVE_CLI_SYSTEM_PAPERS
/**
 * @brief Queries paper sizes exposed by the target platform's system print service.
 * @details Implemented by the platform adapter linked when the CLI is built with
 * SCANNER_HAVE_CLI_SYSTEM_PAPERS. Returns an empty list when no usable printer or paper
 * metadata is available; callers must not treat an empty result as a failure.
 * @return System paper entries with source IDs and dimensions in inches.
 */
[[nodiscard]] auto enumerate_platform_system_papers() -> std::vector<PaperSpec>;
#endif

#if SCANNER_HAVE_CLI_APP_PAPER_STORAGE
/**
 * @brief Resolves the application support directory shared with the companion application.
 * @details Implemented by the platform adapter linked when the CLI is built with
 * SCANNER_HAVE_CLI_APP_PAPER_STORAGE. An empty path means the adapter could not resolve the
 * directory; persistence operations report that failure through their normal error contract.
 * @return Shared application data directory, or an empty path when unavailable.
 */
[[nodiscard]] auto resolve_platform_app_data_directory() -> std::filesystem::path;
#endif

} // namespace scanner::cli

#endif // SCANNER_SCANNER_CLI_INCLUDE_SCANNER_CLI_PLATFORM_HPP
