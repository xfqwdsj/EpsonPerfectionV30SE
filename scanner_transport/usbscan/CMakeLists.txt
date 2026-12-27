add_library(scanner_transport_usbscan STATIC
    src/usbscan_transport.cpp
)
add_library(scanner_transport::usbscan ALIAS scanner_transport_usbscan)

if (NOT SCANNER_TARGET_WINDOWS)
    message(FATAL_ERROR "scanner_transport_usbscan is only available on Windows")
endif()

target_include_directories(scanner_transport_usbscan
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)
target_link_libraries(scanner_transport_usbscan
    PUBLIC scanner_core Threads::Threads
    PRIVATE scanner_warnings setupapi
)
target_compile_definitions(scanner_transport_usbscan PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_features(scanner_transport_usbscan PUBLIC c_std_23 cxx_std_23)
set_target_properties(scanner_transport_usbscan PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)
