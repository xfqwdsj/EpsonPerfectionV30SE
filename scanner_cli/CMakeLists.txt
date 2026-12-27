add_library(scanner_cli_common STATIC src/common.cpp)
add_library(scanner::cli_common ALIAS scanner_cli_common)
target_include_directories(scanner_cli_common
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)
target_link_libraries(scanner_cli_common PUBLIC scanner_core)
if (SCANNER_HAVE_CLI_APP_PAPER_STORAGE)
    target_sources(scanner_cli_common PRIVATE app_paper_storage/storage.cpp)
endif()
target_link_libraries(scanner_cli_common PRIVATE scanner_warnings)
target_compile_features(scanner_cli_common PUBLIC cxx_std_23)
target_compile_options(scanner_cli_common PRIVATE
    $<$<CXX_COMPILER_ID:AppleClang,Clang,GNU>:-Werror=switch>
    $<$<CXX_COMPILER_ID:MSVC>:/we4062>
)
scanner_apply_cli_build_definitions(scanner_cli_common)

add_executable(scanner_cli src/main.cpp)
target_link_libraries(scanner_cli PRIVATE scanner_cli_common scanner_transport_registry)
if (SCANNER_HAVE_CLI_SYSTEM_PAPERS)
    if (NOT SCANNER_TARGET_MACOS)
        message(FATAL_ERROR
            "SCANNER_HAVE_CLI_SYSTEM_PAPERS is enabled without a platform adapter")
    endif()
    target_sources(scanner_cli PRIVATE system_papers/printcore.cpp)
    target_link_libraries(scanner_cli PRIVATE
        "-framework ApplicationServices"
        "-framework CoreFoundation"
    )
endif()
if (SCANNER_HAVE_CLI_APP_PAPER_STORAGE)
    if (SCANNER_TARGET_MACOS)
        target_sources(scanner_cli PRIVATE app_paper_storage/macos.cpp)
    else()
        message(FATAL_ERROR
            "SCANNER_HAVE_CLI_APP_PAPER_STORAGE is enabled without a platform adapter")
    endif()
endif()
if (SCANNER_HAVE_LIBUSB)
    target_link_libraries(scanner_cli PRIVATE scanner_transport_libusb)
endif()
if (SCANNER_HAVE_USBSCAN)
    target_link_libraries(scanner_cli PRIVATE scanner_transport_usbscan)
endif()
scanner_apply_transport_build_definitions(scanner_cli)
target_link_libraries(scanner_cli PRIVATE scanner_warnings)
target_compile_features(scanner_cli PRIVATE cxx_std_23)
