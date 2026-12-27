#ifndef SCANNER_SCANNER_CORE_INCLUDE_SCANNER_GPU_SUPPORT_H
#define SCANNER_SCANNER_CORE_INCLUDE_SCANNER_GPU_SUPPORT_H

/*
 * GPU processing backend support policy for the target platform.
 *
 * These macros describe which GPU image-processing backends this project supports on the target
 * platform (macOS: Metal; Windows/Linux: Vulkan). They are independent from CMake build options,
 * actual build inclusion, and runtime availability. Only backends supported on the target
 * platform are declared in the public C/C++ API; stable ABI IDs never change when a backend is
 * omitted. Public C consumers require C23 or later; C++ consumers require C++23 or later.
 */
// NOLINTBEGIN(cppcoreguidelines-macro-usage) -- These macros are preprocessing predicates for #if.
#ifdef _WIN32
#define SCANNER_GPU_SUPPORTS_METAL 0
#define SCANNER_GPU_SUPPORTS_VULKAN 1
#elifdef __APPLE__
#include <TargetConditionals.h>
#if defined(TARGET_OS_OSX) && TARGET_OS_OSX
#define SCANNER_GPU_SUPPORTS_METAL 1
#define SCANNER_GPU_SUPPORTS_VULKAN 0
#else
#error "Unsupported Apple target for the scanner GPU backend support policy"
#endif
#elif defined(__linux__) && !defined(__ANDROID__)
#define SCANNER_GPU_SUPPORTS_METAL 0
#define SCANNER_GPU_SUPPORTS_VULKAN 1
#else
#error "Unsupported target platform for the scanner GPU backend support policy"
#endif
// NOLINTEND(cppcoreguidelines-macro-usage)

#endif /* SCANNER_SCANNER_CORE_INCLUDE_SCANNER_GPU_SUPPORT_H */
