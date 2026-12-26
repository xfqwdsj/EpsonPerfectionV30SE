add_library(scanner_cli_common STATIC src/common.cpp)
add_library(scanner::cli_common ALIAS scanner_cli_common)
target_include_directories(scanner_cli_common
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)
target_link_libraries(scanner_cli_common PUBLIC scanner_core)
target_link_libraries(scanner_cli_common PRIVATE scanner_warnings)
target_compile_features(scanner_cli_common PUBLIC cxx_std_23)
target_compile_options(scanner_cli_common PRIVATE
    $<$<CXX_COMPILER_ID:AppleClang,Clang,GNU>:-Werror=switch>
    $<$<CXX_COMPILER_ID:MSVC>:/we4062>
)

add_executable(scanner_cli src/main.cpp)
target_link_libraries(scanner_cli PRIVATE scanner_cli_common scanner_transport_registry)
if (SCANNER_ENABLE_LIBUSB)
    target_link_libraries(scanner_cli PRIVATE scanner_transport_libusb)
    target_compile_definitions(scanner_cli PRIVATE SCANNER_HAVE_LIBUSB=1)
else()
    target_compile_definitions(scanner_cli PRIVATE SCANNER_HAVE_LIBUSB=0)
endif()
target_link_libraries(scanner_cli PRIVATE scanner_warnings)
target_compile_features(scanner_cli PRIVATE cxx_std_23)
