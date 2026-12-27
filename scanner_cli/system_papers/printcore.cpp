#include "scanner/cli/common.hpp"
#include "scanner/cli/platform.hpp"

#include <ApplicationServices/ApplicationServices.h> // IWYU pragma: keep
#include <CoreFoundation/CFArray.h>
#include <CoreFoundation/CFBase.h>
#include <CoreFoundation/CFString.h>
#include <MacTypes.h>

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr double kPointsPerInch = 72.0;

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

} // namespace

namespace scanner::cli {

auto enumerate_platform_system_papers() -> std::vector<PaperSpec> {
  std::vector<PaperSpec> result;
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
    PaperSpec spec;
    spec.id = "system:" + id;
    spec.name = name;
    spec.width_inches = width_points / kPointsPerInch;
    spec.height_inches = height_points / kPointsPerInch;
    spec.source = PaperSource::system;
    result.push_back(std::move(spec));
  }
  CFRelease(paper_list);
  CFRelease(printers);
  return result;
}

} // namespace scanner::cli
