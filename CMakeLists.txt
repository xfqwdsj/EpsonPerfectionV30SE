cmake_minimum_required(VERSION 4.3)

project(EpsonPerfectionV30SE
    VERSION 0.1.0
    DESCRIPTION "Platform-independent Epson Perfection V30 SE scan core"
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Disable C++ module dependency scanning: the project defines no C++ module interface units, and
# clang-scan-deps currently rejects clang-cl's -imsvc include form in this build.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

include(CTest)

# Target-platform support policy. These variables describe the project's supported ports for the
# target platform, not operating-system capabilities, build inclusion, or runtime availability.
set(SCANNER_TARGET_WINDOWS OFF)
set(SCANNER_TARGET_MACOS OFF)
set(SCANNER_TARGET_LINUX OFF)
if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
    set(SCANNER_TARGET_WINDOWS ON)
elseif (CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    set(SCANNER_TARGET_MACOS ON)
elseif (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(SCANNER_TARGET_LINUX ON)
else()
    message(FATAL_ERROR
        "Unsupported target platform '${CMAKE_SYSTEM_NAME}': this project supports Windows, macOS, and Linux")
endif()

set(SCANNER_TRANSPORT_SUPPORTS_LIBUSB OFF)
set(SCANNER_TRANSPORT_SUPPORTS_USBSCAN OFF)
if (SCANNER_TARGET_WINDOWS)
    set(SCANNER_TRANSPORT_SUPPORTS_USBSCAN ON)
elseif (SCANNER_TARGET_MACOS OR SCANNER_TARGET_LINUX)
    set(SCANNER_TRANSPORT_SUPPORTS_LIBUSB ON)
endif()

set(SCANNER_GPU_SUPPORTS_METAL OFF)
set(SCANNER_GPU_SUPPORTS_VULKAN OFF)
if (SCANNER_TARGET_MACOS)
    set(SCANNER_GPU_SUPPORTS_METAL ON)
elseif (SCANNER_TARGET_WINDOWS OR SCANNER_TARGET_LINUX)
    set(SCANNER_GPU_SUPPORTS_VULKAN ON)
endif()

# Optional CLI capability support policy. These variables describe which CLI extensions the
# target platform currently adapts; build options and actual inclusion are tracked separately.
set(SCANNER_CLI_SUPPORTS_SYSTEM_PAPERS OFF)
set(SCANNER_CLI_SUPPORTS_APP_PAPER_STORAGE OFF)
if (SCANNER_TARGET_MACOS)
    set(SCANNER_CLI_SUPPORTS_SYSTEM_PAPERS ON)
    set(SCANNER_CLI_SUPPORTS_APP_PAPER_STORAGE ON)
endif()

option(SCANNER_ENABLE_MOCK "Build the in-memory mock transport backend" ON)
option(SCANNER_ENABLE_LIBUSB "Build the libusb transport backend when supported by the target"
       ${SCANNER_TRANSPORT_SUPPORTS_LIBUSB})
option(SCANNER_ENABLE_USBSCAN "Build the usbscan transport backend when supported by the target"
       ${SCANNER_TRANSPORT_SUPPORTS_USBSCAN})
option(SCANNER_ENABLE_METAL "Build the Metal GPU image-processing backend when supported by the target"
       ${SCANNER_GPU_SUPPORTS_METAL})
option(SCANNER_ENABLE_VULKAN "Build the Vulkan GPU image-processing backend when supported by the target"
       ${SCANNER_GPU_SUPPORTS_VULKAN})

option(SCANNER_ENABLE_CLI_SYSTEM_PAPERS
       "Build CLI system-paper enumeration through the platform print service"
       OFF)
option(SCANNER_ENABLE_CLI_APP_PAPER_STORAGE
       "Build CLI custom-paper storage shared with the companion application"
       OFF)

if (SCANNER_ENABLE_LIBUSB AND NOT SCANNER_TRANSPORT_SUPPORTS_LIBUSB)
    message(FATAL_ERROR
        "SCANNER_ENABLE_LIBUSB=ON violates this target's transport support policy "
        "(SCANNER_TRANSPORT_SUPPORTS_LIBUSB=OFF)")
endif()
if (SCANNER_ENABLE_USBSCAN AND NOT SCANNER_TRANSPORT_SUPPORTS_USBSCAN)
    message(FATAL_ERROR
        "SCANNER_ENABLE_USBSCAN=ON violates this target's transport support policy "
        "(SCANNER_TRANSPORT_SUPPORTS_USBSCAN=OFF)")
endif()
if (SCANNER_ENABLE_METAL AND NOT SCANNER_GPU_SUPPORTS_METAL)
    message(FATAL_ERROR
        "SCANNER_ENABLE_METAL=ON violates this target's GPU support policy "
        "(SCANNER_GPU_SUPPORTS_METAL=OFF)")
endif()
if (SCANNER_ENABLE_VULKAN AND NOT SCANNER_GPU_SUPPORTS_VULKAN)
    message(FATAL_ERROR
        "SCANNER_ENABLE_VULKAN=ON violates this target's GPU support policy "
        "(SCANNER_GPU_SUPPORTS_VULKAN=OFF)")
endif()
if (SCANNER_ENABLE_CLI_SYSTEM_PAPERS AND NOT SCANNER_CLI_SUPPORTS_SYSTEM_PAPERS)
    message(FATAL_ERROR
        "SCANNER_ENABLE_CLI_SYSTEM_PAPERS=ON violates this target's CLI capability support policy "
        "(SCANNER_CLI_SUPPORTS_SYSTEM_PAPERS=OFF)")
endif()
if (SCANNER_ENABLE_CLI_APP_PAPER_STORAGE AND NOT SCANNER_CLI_SUPPORTS_APP_PAPER_STORAGE)
    message(FATAL_ERROR
        "SCANNER_ENABLE_CLI_APP_PAPER_STORAGE=ON violates this target's CLI capability support policy "
        "(SCANNER_CLI_SUPPORTS_APP_PAPER_STORAGE=OFF)")
endif()

# Actual implementations included in product targets by this configuration. HAVE is always a
# subset of the target platform support set after the validation above.
set(SCANNER_HAVE_MOCK ${SCANNER_ENABLE_MOCK})
set(SCANNER_HAVE_LIBUSB ${SCANNER_ENABLE_LIBUSB})
set(SCANNER_HAVE_USBSCAN ${SCANNER_ENABLE_USBSCAN})
set(SCANNER_HAVE_METAL ${SCANNER_ENABLE_METAL})
set(SCANNER_HAVE_VULKAN ${SCANNER_ENABLE_VULKAN})
set(SCANNER_HAVE_CLI_SYSTEM_PAPERS ${SCANNER_ENABLE_CLI_SYSTEM_PAPERS})
set(SCANNER_HAVE_CLI_APP_PAPER_STORAGE ${SCANNER_ENABLE_CLI_APP_PAPER_STORAGE})

function(scanner_apply_transport_build_definitions target)
    target_compile_definitions(${target} PRIVATE
        SCANNER_HAVE_MOCK=$<BOOL:${SCANNER_HAVE_MOCK}>
        SCANNER_HAVE_LIBUSB=$<BOOL:${SCANNER_HAVE_LIBUSB}>
        SCANNER_HAVE_USBSCAN=$<BOOL:${SCANNER_HAVE_USBSCAN}>
    )
endfunction()

function(scanner_apply_gpu_build_definitions target)
    target_compile_definitions(${target} PRIVATE
        SCANNER_HAVE_METAL=$<BOOL:${SCANNER_HAVE_METAL}>
        SCANNER_HAVE_VULKAN=$<BOOL:${SCANNER_HAVE_VULKAN}>
    )
endfunction()

function(scanner_apply_cli_build_definitions target)
    target_compile_definitions(${target} PUBLIC
        SCANNER_HAVE_CLI_SYSTEM_PAPERS=$<BOOL:${SCANNER_HAVE_CLI_SYSTEM_PAPERS}>
        SCANNER_HAVE_CLI_APP_PAPER_STORAGE=$<BOOL:${SCANNER_HAVE_CLI_APP_PAPER_STORAGE}>
    )
endfunction()

option(SCANNER_BUILD_CLI "Build the scanner CLI" ON)

find_package(Threads REQUIRED)

find_package(lcms2 CONFIG QUIET)
if (NOT TARGET lcms2::lcms2)
    find_path(LCMS2_INCLUDE_DIR NAMES lcms2.h)
    find_library(LCMS2_LIBRARY NAMES lcms2 little-cms2)
    if (NOT LCMS2_INCLUDE_DIR OR NOT LCMS2_LIBRARY)
        message(FATAL_ERROR "lcms2 was not found; install it through vcpkg or provide a system package")
    endif()
    add_library(lcms2::lcms2 UNKNOWN IMPORTED GLOBAL)
    set_target_properties(lcms2::lcms2 PROPERTIES
        IMPORTED_LOCATION "${LCMS2_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${LCMS2_INCLUDE_DIR}"
    )
endif()

find_package(PNG CONFIG QUIET)
if (NOT TARGET PNG::PNG)
    find_package(PNG QUIET)
endif()
if (NOT TARGET PNG::PNG)
    find_path(PNG_INCLUDE_DIR NAMES png.h)
    find_library(PNG_LIBRARY NAMES png16 png)
    if (NOT PNG_INCLUDE_DIR OR NOT PNG_LIBRARY)
        message(FATAL_ERROR "libpng was not found; install it through vcpkg or provide a system package")
    endif()
    add_library(PNG::PNG UNKNOWN IMPORTED GLOBAL)
    set_target_properties(PNG::PNG PROPERTIES
        IMPORTED_LOCATION "${PNG_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${PNG_INCLUDE_DIR}"
    )
endif()

if (SCANNER_HAVE_LIBUSB)
    find_path(SCANNER_LIBUSB_INCLUDE_DIR
        NAMES libusb.h
        PATH_SUFFIXES libusb-1.0
    )
    find_library(SCANNER_LIBUSB_LIBRARY
        NAMES usb-1.0 libusb-1.0
    )
    if (NOT SCANNER_LIBUSB_INCLUDE_DIR OR NOT SCANNER_LIBUSB_LIBRARY)
        message(FATAL_ERROR
            "libusb was not found. Install it through vcpkg and reconfigure "
            "with CMAKE_TOOLCHAIN_FILE pointing at vcpkg.cmake."
        )
    endif()
    add_library(scanner_libusb UNKNOWN IMPORTED GLOBAL)
    set_target_properties(scanner_libusb PROPERTIES
        IMPORTED_LOCATION "${SCANNER_LIBUSB_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${SCANNER_LIBUSB_INCLUDE_DIR}"
    )
    if (SCANNER_TARGET_MACOS)
        set_property(TARGET scanner_libusb APPEND PROPERTY
            INTERFACE_LINK_LIBRARIES
            "-framework IOKit"
            "-framework CoreFoundation"
            "-framework Security"
        )
    endif()
endif()

add_library(scanner_warnings INTERFACE)
target_compile_options(scanner_warnings INTERFACE
    $<$<AND:$<CXX_COMPILER_ID:AppleClang,Clang,GNU>,$<CXX_COMPILER_FRONTEND_VARIANT:GNU>>:-Wall>
    $<$<AND:$<CXX_COMPILER_ID:AppleClang,Clang,GNU>,$<CXX_COMPILER_FRONTEND_VARIANT:GNU>>:-Wextra>
    $<$<AND:$<CXX_COMPILER_ID:AppleClang,Clang,GNU>,$<CXX_COMPILER_FRONTEND_VARIANT:GNU>>:-Wpedantic>
    $<$<AND:$<CXX_COMPILER_ID:AppleClang,Clang,GNU>,$<CXX_COMPILER_FRONTEND_VARIANT:GNU>>:-Wshadow>
    $<$<AND:$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>>:-clang:-Wall>
    $<$<AND:$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>>:-clang:-Wextra>
    $<$<AND:$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>>:-clang:-Wpedantic>
    $<$<AND:$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>>:-clang:-Wshadow>
    $<$<CXX_COMPILER_ID:MSVC>:/W4>
    $<$<AND:$<COMPILE_LANGUAGE:C>,$<C_COMPILER_ID:AppleClang,Clang,GNU>,$<C_COMPILER_FRONTEND_VARIANT:GNU>>:-Wall>
    $<$<AND:$<COMPILE_LANGUAGE:C>,$<C_COMPILER_ID:AppleClang,Clang,GNU>,$<C_COMPILER_FRONTEND_VARIANT:GNU>>:-Wextra>
    $<$<AND:$<COMPILE_LANGUAGE:C>,$<C_COMPILER_ID:AppleClang,Clang,GNU>,$<C_COMPILER_FRONTEND_VARIANT:GNU>>:-Wpedantic>
    $<$<AND:$<COMPILE_LANGUAGE:C>,$<C_COMPILER_ID:Clang>,$<C_COMPILER_FRONTEND_VARIANT:MSVC>>:-clang:-Wall>
    $<$<AND:$<COMPILE_LANGUAGE:C>,$<C_COMPILER_ID:Clang>,$<C_COMPILER_FRONTEND_VARIANT:MSVC>>:-clang:-Wextra>
    $<$<AND:$<COMPILE_LANGUAGE:C>,$<C_COMPILER_ID:Clang>,$<C_COMPILER_FRONTEND_VARIANT:MSVC>>:-clang:-Wpedantic>
    $<$<AND:$<COMPILE_LANGUAGE:C>,$<C_COMPILER_ID:MSVC>>:/W4>
)

add_subdirectory(scanner_core)
add_subdirectory(scanner_transport/mock)
if (SCANNER_HAVE_LIBUSB)
    add_subdirectory(scanner_transport/libusb)
endif()
if (SCANNER_HAVE_USBSCAN)
    add_subdirectory(scanner_transport/usbscan)
endif()
add_subdirectory(scanner_transport/registry)
if (SCANNER_BUILD_CLI)
    add_subdirectory(scanner_cli)
endif()
if (BUILD_TESTING)
    add_subdirectory(scanner_tests)
endif()
