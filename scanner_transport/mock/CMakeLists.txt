add_library(scanner_transport_mock STATIC
    src/mock_transport.cpp
)
add_library(scanner_transport::mock ALIAS scanner_transport_mock)

target_include_directories(scanner_transport_mock
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_SOURCE_DIR}/scanner_core/src
)
target_link_libraries(scanner_transport_mock
    PUBLIC scanner_core Threads::Threads
    PRIVATE scanner_warnings
)
target_compile_features(scanner_transport_mock PUBLIC c_std_23 cxx_std_23)
set_target_properties(scanner_transport_mock PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)
if (NOT SCANNER_HAVE_MOCK)
    set_target_properties(scanner_transport_mock PROPERTIES EXCLUDE_FROM_ALL TRUE)
endif()
