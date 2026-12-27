#ifndef SCANNER_SCANNER_TRANSPORT_SUPPORT_H
#define SCANNER_SCANNER_TRANSPORT_SUPPORT_H

/*
 * Transport backend support policy for the target platform.
 *
 * These macros describe which transport backends this project supports on the target platform
 * (Windows: usbscan; macOS/Linux: libusb; mock is supported everywhere). They are independent
 * from CMake build options, actual build inclusion, and runtime availability. Only backends
 * supported on the target platform are declared in the public C API; stable ABI IDs never
 * change when a backend is omitted.
 *
 * This header uses compiler target macros so external consumers, including Swift's Clang
 * importer, observe the same declarations as the linked library without relying on private
 * CMake definitions. Public C consumers require C23 or later; C++ consumers require C++23 or
 * later.
 */
// NOLINTBEGIN(cppcoreguidelines-macro-usage) -- These macros are preprocessing predicates for #if.
#ifdef _WIN32
#define SCANNER_TRANSPORT_SUPPORTS_LIBUSB 0
#define SCANNER_TRANSPORT_SUPPORTS_USBSCAN 1
#elifdef __APPLE__
#include <TargetConditionals.h>
#if defined(TARGET_OS_OSX) && TARGET_OS_OSX
#define SCANNER_TRANSPORT_SUPPORTS_LIBUSB 1
#define SCANNER_TRANSPORT_SUPPORTS_USBSCAN 0
#else
#error "Unsupported Apple target for the scanner transport support policy"
#endif
#elif defined(__linux__) && !defined(__ANDROID__)
#define SCANNER_TRANSPORT_SUPPORTS_LIBUSB 1
#define SCANNER_TRANSPORT_SUPPORTS_USBSCAN 0
#else
#error "Unsupported target platform for the scanner transport support policy"
#endif
// NOLINTEND(cppcoreguidelines-macro-usage)

#endif /* SCANNER_SCANNER_TRANSPORT_SUPPORT_H */
