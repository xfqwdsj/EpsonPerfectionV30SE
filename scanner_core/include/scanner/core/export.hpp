#ifndef SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_EXPORT_HPP
#define SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_EXPORT_HPP

#if defined(_WIN32)
#if defined(SCANNER_CORE_SHARED)
#if defined(SCANNER_CORE_BUILD)
#define SCANNER_CORE_API __declspec(dllexport)
#else
#define SCANNER_CORE_API __declspec(dllimport)
#endif
#else
#define SCANNER_CORE_API
#endif
#else
#if defined(SCANNER_CORE_SHARED)
#define SCANNER_CORE_API __attribute__((visibility("default")))
#else
#define SCANNER_CORE_API
#endif
#endif

#endif // SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_EXPORT_HPP
