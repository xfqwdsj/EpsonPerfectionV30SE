add_executable(scanner_tests
    src/header_c23.c
    src/test_main.cpp
    src/test_framework.cpp
    src/test_fixtures.cpp
    src/test_numeric.cpp
    src/test_firmware.cpp
    src/test_scan_options.cpp
    src/test_scan_plan.cpp
    src/test_driver.cpp
    src/test_image_pixel_transforms.cpp
    src/test_image_encoding.cpp
    src/test_image_calibration.cpp
    src/test_image_enhancements.cpp
    src/test_image_background.cpp
    src/test_image_geometry.cpp
    src/test_gpu_image.cpp
    src/test_c_api_image.cpp
    src/test_c_api.cpp
    src/test_registry.cpp
    src/test_c_api_diagnostics.cpp
    src/test_cli.cpp
)
target_link_libraries(scanner_tests PRIVATE
    scanner_core
    scanner_transport_registry
    scanner_transport_mock
    lcms2::lcms2
    PNG::PNG
)
target_include_directories(scanner_tests PRIVATE ${CMAKE_SOURCE_DIR}/scanner_core/src)
target_compile_definitions(scanner_tests PRIVATE
    SCANNER_ENABLE_MOCK=$<BOOL:${SCANNER_ENABLE_MOCK}>
)
if (SCANNER_ENABLE_LIBUSB)
    target_link_libraries(scanner_tests PRIVATE scanner_transport_libusb)
    target_compile_definitions(scanner_tests PRIVATE SCANNER_HAVE_LIBUSB=1)
else()
    target_compile_definitions(scanner_tests PRIVATE SCANNER_HAVE_LIBUSB=0)
endif()
if (SCANNER_BUILD_CLI)
    target_link_libraries(scanner_tests PRIVATE scanner_cli_common)
    target_include_directories(scanner_tests PRIVATE ${CMAKE_SOURCE_DIR}/scanner_cli/include)
    target_compile_definitions(scanner_tests PRIVATE SCANNER_HAVE_CLI_COMMON=1)
endif()
target_link_libraries(scanner_tests PRIVATE scanner_warnings)
target_compile_features(scanner_tests PRIVATE cxx_std_23)
add_test(NAME scanner_tests COMMAND scanner_tests)

if (APPLE)
    find_program(SCANNER_XCRUN_EXECUTABLE xcrun)
    if (SCANNER_XCRUN_EXECUTABLE)
        add_test(
            NAME scanner_swift_closed_enum
            COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_swift_closed_enum.sh
                    ${CMAKE_SOURCE_DIR} ${SCANNER_XCRUN_EXECUTABLE}
        )
    endif()
endif()

if (SCANNER_BUILD_CLI)
    add_test(
        NAME scanner_cli_contract
        COMMAND ${CMAKE_COMMAND}
                "-DCLI=$<TARGET_FILE:scanner_cli>"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/cli-contract"
                "-DSCANNER_ENABLE_MOCK=${SCANNER_ENABLE_MOCK}"
                "-DSCANNER_ENABLE_LIBUSB=${SCANNER_ENABLE_LIBUSB}"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_cli_contract.cmake
    )
endif()

if (APPLE AND SCANNER_BUILD_CLI AND SCANNER_XCRUN_EXECUTABLE)
    add_test(
        NAME scanner_paper_swift_interop
        COMMAND ${CMAKE_COMMAND}
                "-DTEST_EXE=$<TARGET_FILE:scanner_tests>"
                "-DPROJECT_ROOT=${CMAKE_SOURCE_DIR}"
                "-DXCRUN=${SCANNER_XCRUN_EXECUTABLE}"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/paper-swift-interop"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_paper_swift_interop.cmake
    )
endif()
