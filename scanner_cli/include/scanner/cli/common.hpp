#ifndef SCANNER_SCANNER_CLI_INCLUDE_SCANNER_CLI_COMMON_HPP
#define SCANNER_SCANNER_CLI_INCLUDE_SCANNER_CLI_COMMON_HPP

#include "scanner/core/error.hpp"
#include "scanner/core/transport.hpp"
#include "scanner/scanner_c_api.h"

#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace scanner::cli {

/** @brief Source category of a paper size shown in pickers and enumerated by the CLI. */
enum class PaperSource : std::uint8_t { builtin, system, custom };

/** @brief CLI-layer error carrying a stable operation status and diagnostic text for the tool. */
struct Error {
  scanner_status status{SCANNER_STATUS_INTERNAL};
  std::string message;
};

/** @brief Expected result type used by CLI parsing and persistence helpers. */
template <typename T> using Result = std::expected<T, Error>;

/** @brief Named paper dimensions in inches. */
struct PaperSpec {
  std::string id;
  std::string name;
  double width_inches{0.0};
  double height_inches{0.0};
  PaperSource source{PaperSource::builtin};
};

/** @brief Platform hooks supplied by a CLI frontend. */
struct PlatformServices {
  std::function<bool(scanner_transport_backend)> transport_backend_available;
  std::function<std::shared_ptr<core::Transport>(scanner_transport_backend)> create_transport;
  std::function<core::Result<std::vector<core::UsbDeviceInfo>>(
    scanner_transport_backend, std::uint16_t, std::uint16_t)>
    enumerate_devices;
  std::function<std::vector<PaperSpec>()> system_papers;
  std::function<std::filesystem::path()> app_data_directory;
};

/** @brief Returns the built-in legal paper sizes for the V30 SE bed. */
[[nodiscard]] auto builtin_papers() -> std::vector<PaperSpec>;

/**
 * @brief Loads the shared application custom paper list from a data directory.
 * @param app_data_directory Application support directory; empty disables persistence.
 * @return Parsed custom paper entries; malformed lines are skipped.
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

/**
 * @brief Checks whether paper dimensions fit the legal V30 SE scan bed range.
 * @param width_inches Width in inches.
 * @param height_inches Height in inches.
 * @return Success or validation error.
 */
[[nodiscard]] auto validate_paper_dimensions(double width_inches, double height_inches) -> Result<void>;

/**
 * @brief Runs the platform-independent scanner CLI command dispatcher.
 * @param args Command arguments excluding argv[0].
 * @param services Platform transport/enumeration/paper hooks.
 * @return Process exit code.
 */
[[nodiscard]] auto run_cli(const std::vector<std::string>& args, const PlatformServices& services) -> int;

/**
 * @brief Prints CLI usage to standard output.
 * @details Commands whose transport backend is not available are omitted.
 * @param services Platform transport availability hooks.
 */
void print_usage(const PlatformServices& services);

} // namespace scanner::cli

#endif // SCANNER_SCANNER_CLI_INCLUDE_SCANNER_CLI_COMMON_HPP
