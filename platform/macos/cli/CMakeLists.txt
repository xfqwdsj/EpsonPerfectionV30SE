add_executable(v30scan-macos-cli main.cpp)
target_link_libraries(v30scan-macos-cli PRIVATE
    scanner_cli_common
    scanner_transport_registry
    scanner_transport_libusb
)
target_link_libraries(v30scan-macos-cli PRIVATE
    "-framework ApplicationServices"
    "-framework CoreFoundation"
)
target_link_libraries(v30scan-macos-cli PRIVATE scanner_warnings)
target_compile_features(v30scan-macos-cli PRIVATE cxx_std_23)
