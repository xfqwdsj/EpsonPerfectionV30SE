set(SCANNER_PUBLIC_C_API_INCLUDE_DIRS
    ${CMAKE_SOURCE_DIR}/scanner_core/include
    ${CMAKE_SOURCE_DIR}/scanner_transport/libusb/include
    ${CMAKE_SOURCE_DIR}/scanner_transport/mock/include
    ${CMAKE_SOURCE_DIR}/scanner_transport/registry/include
    ${CMAKE_SOURCE_DIR}/scanner_transport/usbscan/include
)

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
target_include_directories(scanner_tests PRIVATE
    ${SCANNER_PUBLIC_C_API_INCLUDE_DIRS}
    ${CMAKE_SOURCE_DIR}/scanner_core/src
    ${CMAKE_SOURCE_DIR}/scanner_cli/src
)
scanner_apply_transport_build_definitions(scanner_tests)
scanner_apply_gpu_build_definitions(scanner_tests)
target_compile_definitions(scanner_tests PRIVATE
    SCANNER_HAVE_CLI_COMMON=$<BOOL:${SCANNER_BUILD_CLI}>
)
if (SCANNER_HAVE_LIBUSB)
    target_link_libraries(scanner_tests PRIVATE scanner_transport_libusb)
endif()
if (SCANNER_HAVE_USBSCAN)
    target_link_libraries(scanner_tests PRIVATE scanner_transport_usbscan)
endif()
if (SCANNER_BUILD_CLI)
    target_link_libraries(scanner_tests PRIVATE scanner_cli_common)
    target_include_directories(scanner_tests PRIVATE ${CMAKE_SOURCE_DIR}/scanner_cli/include)
endif()
target_link_libraries(scanner_tests PRIVATE scanner_warnings)
target_compile_features(scanner_tests PRIVATE c_std_23 cxx_std_23)
add_test(NAME scanner_tests COMMAND scanner_tests)

if (SCANNER_TARGET_MACOS)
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
                "-DSCANNER_HAVE_MOCK=${SCANNER_HAVE_MOCK}"
                "-DSCANNER_HAVE_LIBUSB=${SCANNER_HAVE_LIBUSB}"
                "-DSCANNER_HAVE_USBSCAN=${SCANNER_HAVE_USBSCAN}"
                "-DSCANNER_GPU_SUPPORTS_METAL=${SCANNER_GPU_SUPPORTS_METAL}"
                "-DSCANNER_GPU_SUPPORTS_VULKAN=${SCANNER_GPU_SUPPORTS_VULKAN}"
                "-DSCANNER_HAVE_METAL=${SCANNER_HAVE_METAL}"
                "-DSCANNER_HAVE_VULKAN=${SCANNER_HAVE_VULKAN}"
                "-DSCANNER_HAVE_CLI_SYSTEM_PAPERS=${SCANNER_HAVE_CLI_SYSTEM_PAPERS}"
                "-DSCANNER_HAVE_CLI_APP_PAPER_STORAGE=${SCANNER_HAVE_CLI_APP_PAPER_STORAGE}"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_cli_contract.cmake
    )
endif()

if (SCANNER_TARGET_MACOS AND SCANNER_BUILD_CLI AND SCANNER_XCRUN_EXECUTABLE)
    add_executable(scanner_paper_fixture src/paper_fixture.cpp)
    target_link_libraries(scanner_paper_fixture PRIVATE scanner_cli_common scanner_warnings)
    if (NOT SCANNER_HAVE_CLI_APP_PAPER_STORAGE)
        target_sources(scanner_paper_fixture PRIVATE
            ${CMAKE_SOURCE_DIR}/scanner_cli/app_paper_storage/storage.cpp
        )
    endif()
    add_test(
        NAME scanner_paper_swift_interop
        COMMAND ${CMAKE_COMMAND}
                "-DTEST_EXE=$<TARGET_FILE:scanner_paper_fixture>"
                "-DPROJECT_ROOT=${CMAKE_SOURCE_DIR}"
                "-DXCRUN=${SCANNER_XCRUN_EXECUTABLE}"
                "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/paper-swift-interop"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_paper_swift_interop.cmake
    )
endif()

if (SCANNER_TRANSPORT_SUPPORTS_LIBUSB AND NOT SCANNER_LIBUSB_INCLUDE_DIR)
    find_path(SCANNER_LIBUSB_INCLUDE_DIR NAMES libusb.h PATH_SUFFIXES libusb-1.0)
    if (NOT SCANNER_LIBUSB_INCLUDE_DIR)
        message(FATAL_ERROR
            "libusb.h was not found for scanner transport tests. Install libusb or provide "
            "CMAKE_PREFIX_PATH pointing at an installation with libusb.h."
        )
    endif()
endif()

add_executable(scanner_transport_exception_tests
    src/transport_exception_tests.cpp
    src/allocation_injection.cpp
    src/test_framework.cpp
    ${CMAKE_SOURCE_DIR}/scanner_transport/mock/src/mock_transport.cpp
    ${CMAKE_SOURCE_DIR}/scanner_transport/registry/src/transport_registry.cpp
)
if (SCANNER_TRANSPORT_SUPPORTS_LIBUSB)
    target_sources(scanner_transport_exception_tests PRIVATE
        src/fake_libusb.cpp
        ${CMAKE_SOURCE_DIR}/scanner_transport/libusb/src/libusb_transport.cpp
    )
    target_include_directories(scanner_transport_exception_tests SYSTEM PRIVATE
        ${SCANNER_LIBUSB_INCLUDE_DIR}
    )
endif()
target_include_directories(scanner_transport_exception_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/scanner_core/include
    ${CMAKE_SOURCE_DIR}/scanner_core/src
    ${CMAKE_SOURCE_DIR}/scanner_transport/mock/include
    ${CMAKE_SOURCE_DIR}/scanner_transport/registry/include
    ${CMAKE_SOURCE_DIR}/scanner_transport/libusb/include
)
target_compile_definitions(scanner_transport_exception_tests PRIVATE
    SCANNER_HAVE_MOCK=1
    SCANNER_HAVE_LIBUSB=$<BOOL:${SCANNER_TRANSPORT_SUPPORTS_LIBUSB}>
    SCANNER_HAVE_USBSCAN=0
)
target_link_libraries(scanner_transport_exception_tests PRIVATE
    scanner_core
    scanner_warnings
)
target_compile_features(scanner_transport_exception_tests PRIVATE cxx_std_23)
add_test(NAME scanner_transport_exception_tests COMMAND scanner_transport_exception_tests)

set(SCANNER_PUBLIC_HEADER_C23_TEST_SOURCES
    src/headers/scanner_c_api_c23.c
    src/headers/scanner_diagnostics_c23.c
    src/headers/scanner_gpu_support_c23.c
    src/headers/scanner_transport_support_c23.c
    src/headers/libusb_c_api_c23.c
    src/headers/mock_c_api_c23.c
    src/headers/registry_c_api_c23.c
    src/headers/usbscan_c_api_c23.c
)
set(SCANNER_PUBLIC_HEADER_CPP23_TEST_SOURCES
    src/headers/scanner_c_api_cpp23.cpp
    src/headers/scanner_diagnostics_cpp23.cpp
    src/headers/scanner_gpu_support_cpp23.cpp
    src/headers/scanner_transport_support_cpp23.cpp
    src/headers/libusb_c_api_cpp23.cpp
    src/headers/mock_c_api_cpp23.cpp
    src/headers/registry_c_api_cpp23.cpp
    src/headers/usbscan_c_api_cpp23.cpp
)

add_library(scanner_public_headers_c23_test OBJECT ${SCANNER_PUBLIC_HEADER_C23_TEST_SOURCES})
add_library(scanner_public_headers_cpp23_test OBJECT ${SCANNER_PUBLIC_HEADER_CPP23_TEST_SOURCES})
foreach(header_test_target IN ITEMS scanner_public_headers_c23_test scanner_public_headers_cpp23_test)
    target_include_directories(${header_test_target} PRIVATE
        ${SCANNER_PUBLIC_C_API_INCLUDE_DIRS}
    )
    target_link_libraries(${header_test_target} PRIVATE scanner_warnings)
endforeach()
target_compile_features(scanner_public_headers_c23_test PRIVATE c_std_23)
target_compile_features(scanner_public_headers_cpp23_test PRIVATE cxx_std_23)

add_library(scanner_header_contract_cpp23_test OBJECT src/header_cpp23.cpp)
target_include_directories(scanner_header_contract_cpp23_test PRIVATE
    ${SCANNER_PUBLIC_C_API_INCLUDE_DIRS}
)
target_link_libraries(scanner_header_contract_cpp23_test PRIVATE scanner_warnings)
target_compile_features(scanner_header_contract_cpp23_test PRIVATE cxx_std_23)

if (SCANNER_HAVE_VULKAN)
    add_executable(scanner_vulkan_no_icd_regression src/vulkan_no_icd_regression.cpp)
    target_link_libraries(scanner_vulkan_no_icd_regression PRIVATE
        scanner_core
        scanner_warnings
    )
    target_compile_features(scanner_vulkan_no_icd_regression PRIVATE cxx_std_23)
    add_test(NAME scanner_vulkan_no_icd_regression COMMAND scanner_vulkan_no_icd_regression)
    set_tests_properties(scanner_vulkan_no_icd_regression PROPERTIES
        ENVIRONMENT "VK_LOADER_DRIVERS_DISABLE=*"
    )
endif()
