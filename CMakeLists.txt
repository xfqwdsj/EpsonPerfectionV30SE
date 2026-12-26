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

include(CTest)

option(SCANNER_ENABLE_LIBUSB "Build the libusb transport backend" ON)
option(SCANNER_ENABLE_MOCK "Build the in-memory mock transport backend" ON)
option(SCANNER_BUILD_CLI "Build the scanner CLI" ON)
option(SCANNER_GPU_METAL "Build the Metal GPU image-processing backend" ${APPLE})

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

if (SCANNER_ENABLE_LIBUSB)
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
    if (APPLE)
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
if (SCANNER_ENABLE_LIBUSB)
    add_subdirectory(scanner_transport/libusb)
endif()
add_subdirectory(scanner_transport/registry)
if (SCANNER_BUILD_CLI)
    add_subdirectory(scanner_cli)
    if (APPLE AND SCANNER_ENABLE_LIBUSB)
        add_subdirectory(platform/macos/cli)
    endif()
endif()
if (BUILD_TESTING)
    add_subdirectory(scanner_tests)
endif()
