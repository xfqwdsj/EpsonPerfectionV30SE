#ifndef SCANNER_SCANNER_CLI_SRC_DIAGNOSTIC_FORMAT_HPP
#define SCANNER_SCANNER_CLI_SRC_DIAGNOSTIC_FORMAT_HPP

#include "scanner/core/error.hpp"

#include <string>

namespace scanner::cli::detail {

/** @brief Formats a core error using the same text contract as CLI command errors. */
[[nodiscard]] auto format_core_error(const core::Error& error) -> std::string;

} // namespace scanner::cli::detail

#endif // SCANNER_SCANNER_CLI_SRC_DIAGNOSTIC_FORMAT_HPP