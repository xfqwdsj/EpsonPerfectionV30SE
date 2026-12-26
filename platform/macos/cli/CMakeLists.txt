add_executable(v30scan-macos-cli main.cpp)
target_link_libraries(v30scan-macos-cli PRIVATE
    scanner_cli_common
    scanner_transport_registry
)
if (SCANNER_HAVE_LIBUSB)
    target_link_libraries(v30scan-macos-cli PRIVATE scanner_transport_libusb)
endif()
target_link_libraries(v30scan-macos-cli PRIVATE
    "-framework ApplicationServices"
    "-framework CoreFoundation"
)
target_link_libraries(v30scan-macos-cli PRIVATE scanner_warnings)
scanner_apply_transport_build_definitions(v30scan-macos-cli)
target_compile_features(v30scan-macos-cli PRIVATE cxx_std_23)
