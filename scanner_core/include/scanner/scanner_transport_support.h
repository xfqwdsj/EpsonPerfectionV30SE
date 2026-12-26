#ifndef SCANNER_SCANNER_TRANSPORT_SUPPORT_H
#define SCANNER_SCANNER_TRANSPORT_SUPPORT_H

/*
 * Transport backend support policy for the target platform.
 *
 * These macros describe which transport backends this project supports on the target platform.
 * They are independent from build options (which backends a particular build includes) and
 * from the default transport selection policy. Only backends supported on the target platform
 * are declared in the public C API; stable ABI IDs never change when a backend is omitted.
 *
 * This header uses compiler target macros so external consumers, including Swift's Clang
 * importer, observe the same declarations as the linked library without relying on private
 * CMake definitions.
 */
#if defined(_WIN32)
#define SCANNER_TRANSPORT_SUPPORTS_MOCK 1
#define SCANNER_TRANSPORT_SUPPORTS_LIBUSB 0
#define SCANNER_TRANSPORT_SUPPORTS_USBSCAN 1
#elif defined(__APPLE__) || defined(__linux__) || defined(__unix__)
#define SCANNER_TRANSPORT_SUPPORTS_MOCK 1
#define SCANNER_TRANSPORT_SUPPORTS_LIBUSB 1
#define SCANNER_TRANSPORT_SUPPORTS_USBSCAN 0
#else
#error "Unsupported target platform for the scanner transport support policy"
#endif

#endif /* SCANNER_SCANNER_TRANSPORT_SUPPORT_H */