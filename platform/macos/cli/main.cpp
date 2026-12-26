#include "scanner/cli/common.hpp"
#include "scanner/core/error.hpp"
#include "scanner/core/transport.hpp"
#include "scanner/scanner_c_api.h"
#include "scanner/scanner_diagnostics.h"
#include "scanner/scanner_transport_support.h"
#if SCANNER_HAVE_LIBUSB
#include "scanner/transport/libusb_transport.hpp"
#endif
#include "scanner/transport/registry.hpp"
#include "scanner/transport/registry_c_api.h"

#include <ApplicationServices/ApplicationServices.h> // IWYU pragma: keep
#include <CoreFoundation/CFArray.h>
#include <CoreFoundation/CFBase.h>
#include <CoreFoundation/CFString.h>
#include <MacTypes.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <expected>
#include <filesystem>
#include <memory>
#include <print>
#include <pwd.h>
#include <span>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {

constexpr double kPointsPerInch = 72.0;
constexpr std::size_t kPasswdBufferBytes = 16'384U;
constexpr std::array kTransportBackends{
  SCANNER_TRANSPORT_BACKEND_MOCK,
#if SCANNER_HAVE_LIBUSB
  SCANNER_TRANSPORT_BACKEND_LIBUSB,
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
  }
  return unsupported_enumerate_result();
}

auto to_utf8(const CFStringRef value) -> std::string {
  if (value == nullptr) {
    return {};
  }
  const CFIndex length = CFStringGetLength(value);
  const CFIndex capacity = CFStringGetMaximumSizeForEncoding(length, kCFStringEncodingUTF8) + 1;
  std::string result(static_cast<std::size_t>(capacity), '\0');
  if (CFStringGetCString(value, result.data(), capacity, kCFStringEncodingUTF8) == 0U) {
    return {};
  }
  result.resize(result.find('\0'));
  return result;
}

// NOLINTBEGIN(misc-include-cleaner) -- PrintCore is exposed only through the ApplicationServices umbrella
// header.
auto enumerate_system_papers() -> std::vector<scanner::cli::PaperSpec> {
  std::vector<scanner::cli::PaperSpec> result;
  CFArrayRef printers = nullptr;
  if (PMServerCreatePrinterList(nullptr, &printers) != noErr || printers == nullptr) {
    return result;
  }
  const CFIndex printer_count = CFArrayGetCount(printers);
  PMPrinter selected = nullptr;
  for (CFIndex index = 0; index < printer_count; ++index) {
    const auto* const raw_candidate = CFArrayGetValueAtIndex(printers, index);
    // CoreFoundation exposes opaque handles as const void*.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    if (auto* const candidate = static_cast<PMPrinter>(const_cast<void*>(raw_candidate));
        candidate != nullptr && PMPrinterIsDefault(candidate) != 0U) {
      selected = candidate;
      break;
    }
  }
  if (selected == nullptr && printer_count > 0) {
    // CoreFoundation exposes opaque handles as const void*.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    selected = static_cast<PMPrinter>(const_cast<void*>(CFArrayGetValueAtIndex(printers, 0)));
  }
  if (selected == nullptr) {
    CFRelease(printers);
    return result;
  }

  CFArrayRef paper_list = nullptr;
  if (PMPrinterGetPaperList(selected, &paper_list) != noErr || paper_list == nullptr) {
    CFRelease(printers);
    return result;
  }
  const CFIndex paper_count = CFArrayGetCount(paper_list);
  for (CFIndex index = 0; index < paper_count; ++index) {
    // CoreFoundation exposes opaque handles as const void*.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto* const paper = static_cast<PMPaper>(const_cast<void*>(CFArrayGetValueAtIndex(paper_list, index)));
    if (paper == nullptr) {
      continue;
    }
    double width_points = 0.0;
    double height_points = 0.0;
    if (PMPaperGetWidth(paper, &width_points) != noErr || PMPaperGetHeight(paper, &height_points) != noErr ||
        !(width_points > 0.0) || !(height_points > 0.0)) {
      continue;
    }
    std::string name;
    if (CFStringRef localized = nullptr;
        PMPaperCreateLocalizedName(paper, selected, &localized) == noErr && localized != nullptr) {
      name = to_utf8(localized);
      CFRelease(localized);
    }
    std::string id;
    if (CFStringRef paper_id = nullptr; PMPaperGetID(paper, &paper_id) == noErr && paper_id != nullptr) {
      id = to_utf8(paper_id);
    }
    if (id.empty()) {
      if (CFStringRef ppd_name = nullptr;
          PMPaperGetPPDPaperName(paper, &ppd_name) == noErr && ppd_name != nullptr) {
        id = to_utf8(ppd_name);
      }
    }
    if (name.empty()) {
      name = id;
    }
    if (name.empty()) {
      continue;
    }
    if (id.empty()) {
      id = name + "@" + std::to_string(width_points) + "x" + std::to_string(height_points);
    }
    scanner::cli::PaperSpec spec;
    spec.id = "system:" + id;
    spec.name = name;
    spec.width_inches = width_points / kPointsPerInch;
    spec.height_inches = height_points / kPointsPerInch;
    spec.source = scanner::cli::PaperSource::system;
    result.push_back(std::move(spec));
  }
  CFRelease(paper_list);
  CFRelease(printers);
  return result;
}

// NOLINTEND(misc-include-cleaner)

auto application_support_directory() -> std::filesystem::path {
  passwd entry{};
  std::array<char, kPasswdBufferBytes> buffer{};
  passwd* result = nullptr;
  if (getpwuid_r(getuid(), &entry, buffer.data(), buffer.size(), &result) == 0 && result != nullptr &&
      result->pw_dir != nullptr) {
    return std::filesystem::path(result->pw_dir) / "Library" / "Containers" / "top.ltfan.V30Scan" / "Data" /
           "Library" / "Application Support" / "V30Scan";
  }
  return {};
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
    services.system_papers = enumerate_system_papers;
    services.app_data_directory = application_support_directory;
    return scanner::cli::run_cli(args, services);
  } catch (const std::exception& error) {
    return report_fatal("fatal", error.what());
  } catch (...) {
    return report_fatal("fatal", "unknown exception");
  }
}
