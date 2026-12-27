add_library(scanner_transport_libusb STATIC
    src/libusb_transport.cpp
)
add_library(scanner_transport::libusb ALIAS scanner_transport_libusb)

target_include_directories(scanner_transport_libusb
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)
target_link_libraries(scanner_transport_libusb
    PUBLIC scanner_core Threads::Threads
    PRIVATE scanner_libusb
)
target_link_libraries(scanner_transport_libusb PRIVATE scanner_warnings)
target_compile_definitions(scanner_transport_libusb PRIVATE $<$<PLATFORM_ID:Windows>:NOMINMAX>)
target_compile_features(scanner_transport_libusb PUBLIC c_std_23 cxx_std_23)
