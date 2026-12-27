#include "scanner/cli/common.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/transport.hpp"
#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "scanner/scanner_transport_support.h"
#include "scanner/transport/registry.hpp"
#include "scanner/transport/registry_c_api.h"

#if SCANNER_HAVE_CLI_SYSTEM_PAPERS || SCANNER_HAVE_CLI_APP_PAPER_STORAGE
#include "scanner/cli/platform.hpp"
#endif
#if SCANNER_HAVE_LIBUSB
#include "scanner/transport/libusb_transport.hpp"
#endif
#if SCANNER_HAVE_USBSCAN
#include "scanner/transport/usbscan_transport.hpp"
#endif

#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <expected>
#include <memory>
#include <print>
#include <span>
#include <string>
#include <vector>

namespace {

constexpr std::array kTransportBackends{
  SCANNER_TRANSPORT_BACKEND_MOCK,
#if SCANNER_HAVE_LIBUSB
  SCANNER_TRANSPORT_BACKEND_LIBUSB,
#endif
#if SCANNER_HAVE_USBSCAN
  SCANNER_TRANSPORT_BACKEND_USBSCAN,
#endif
};

[[nodiscard]] auto report_fatal(const char* const prefix, const char* const detail) noexcept -> int {
  try {
    std::println(stderr, "{}: {}", prefix, detail);
  } catch (...) {
    if (std::fputs("fatal: unknown exception\n", stderr) == EOF) {
      return 1;
    }
  }
  return 1;
}

[[nodiscard]] auto backend_available(const scanner_transport_backend backend) -> bool {
  scanner_transport_backend_info info{};
  auto result = scanner_transport_backend_get_info(backend, &info);
  const bool available = result.status == SCANNER_STATUS_OK && info.available != 0U;
  scanner_result_free(&result);
  return available;
}

void install_backends() {
  for (const auto backend : kTransportBackends) {
    scanner_transport_backend_info info{};
    auto result = scanner_transport_backend_try_install(backend, &info);
    scanner_result_free(&result);
  }
}

[[nodiscard]] auto unsupported_enumerate_result()
  -> scanner::core::Result<std::vector<scanner::core::UsbDeviceInfo>> {
  return std::unexpected(
    scanner::core::make_error(SCANNER_STATUS_NOT_SUPPORTED, SCANNER_DIAGNOSTIC_BACKEND_FACTORY_MISSING));
}

[[nodiscard]] auto enumerate_devices(const scanner_transport_backend backend,
                                     [[maybe_unused]] const std::uint16_t vendor_id,
                                     [[maybe_unused]] const std::uint16_t product_id)
  -> scanner::core::Result<std::vector<scanner::core::UsbDeviceInfo>> {
  switch (backend) {
  case SCANNER_TRANSPORT_BACKEND_MOCK:
    return unsupported_enumerate_result();
#if SCANNER_TRANSPORT_SUPPORTS_LIBUSB
  case SCANNER_TRANSPORT_BACKEND_LIBUSB:
#if SCANNER_HAVE_LIBUSB
    return scanner::transport::LibUsbTransport::enumerate(vendor_id, product_id);
#else
    return unsupported_enumerate_result();
#endif
#endif
#if SCANNER_TRANSPORT_SUPPORTS_USBSCAN
  case SCANNER_TRANSPORT_BACKEND_USBSCAN:
#if SCANNER_HAVE_USBSCAN
    return scanner::transport::UsbScanTransport::enumerate(vendor_id, product_id);
#else
    return unsupported_enumerate_result();
#endif
#endif
  }
  return unsupported_enumerate_result();
}

} // namespace

auto main(const int argc, char** argv) -> int {
  try {
    std::vector<std::string> args;
    args.reserve(static_cast<std::size_t>(argc > 0 ? argc - 1 : 0));
    if (argc > 1) {
      for (char* const argument : std::span(argv, static_cast<std::size_t>(argc)).subspan(1U)) {
        args.emplace_back(argument);
      }
    }
    install_backends();
    scanner::cli::PlatformServices services;
    services.transport_backend_available = backend_available;
    services.create_transport =
      [](const scanner_transport_backend backend) -> std::shared_ptr<scanner::core::Transport> {
      return scanner::transport::create_transport(backend);
    };
    services.enumerate_devices = enumerate_devices;
#if SCANNER_HAVE_CLI_SYSTEM_PAPERS
    services.system_papers = scanner::cli::enumerate_platform_system_papers;
#endif
#if SCANNER_HAVE_CLI_APP_PAPER_STORAGE
    services.app_data_directory = scanner::cli::resolve_platform_app_data_directory;
#endif
    return scanner::cli::run_cli(args, services);
  } catch (const std::exception& error) {
    return report_fatal("fatal", error.what());
  } catch (...) {
    return report_fatal("fatal", "unknown exception");
  }
}
