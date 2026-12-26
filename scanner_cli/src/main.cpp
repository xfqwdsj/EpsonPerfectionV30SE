#include "scanner/cli/common.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/transport.hpp"
#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "scanner/transport/registry.hpp"
#include "scanner/transport/registry_c_api.h"

#if SCANNER_HAVE_LIBUSB
#include "scanner/transport/libusb_transport.hpp"
#endif

#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <print>
#include <span>
#include <string>
#include <vector>

namespace {

constexpr std::array kTransportBackends{
  SCANNER_TRANSPORT_BACKEND_MOCK,
  SCANNER_TRANSPORT_BACKEND_LIBUSB,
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
#if SCANNER_HAVE_LIBUSB
    services.enumerate_devices =
      [](const std::uint16_t vendor_id,
         const std::uint16_t product_id) -> scanner::core::Result<std::vector<scanner::core::UsbDeviceInfo>> {
      return scanner::transport::LibUsbTransport::enumerate(vendor_id, product_id);
    };
#endif
    return scanner::cli::run_cli(args, services);
  } catch (const std::exception& error) {
    return report_fatal("fatal", error.what());
  } catch (...) {
    return report_fatal("fatal", "unknown exception");
  }
}
