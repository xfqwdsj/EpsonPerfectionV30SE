add_library(scanner_transport_registry STATIC
    src/transport_registry.cpp
)
add_library(scanner_transport::registry ALIAS scanner_transport_registry)

target_include_directories(scanner_transport_registry
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)
target_link_libraries(scanner_transport_registry
    PUBLIC scanner_core
    PRIVATE scanner_warnings
)

if (SCANNER_HAVE_MOCK)
    target_link_libraries(scanner_transport_registry PRIVATE scanner_transport_mock)
endif()
if (SCANNER_HAVE_LIBUSB)
    target_link_libraries(scanner_transport_registry PRIVATE scanner_transport_libusb)
endif()
if (SCANNER_HAVE_USBSCAN)
    target_link_libraries(scanner_transport_registry PRIVATE scanner_transport_usbscan)
endif()
scanner_apply_transport_build_definitions(scanner_transport_registry)

target_compile_features(scanner_transport_registry PUBLIC c_std_23 cxx_std_23)
set_target_properties(scanner_transport_registry PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)
