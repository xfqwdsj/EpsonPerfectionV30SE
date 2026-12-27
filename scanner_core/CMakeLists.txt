add_subdirectory(image)

add_library(scanner_core
    src/sha256.cpp
    src/firmware.cpp
    src/scan_options.cpp
    src/native_profile.cpp
    src/v30se_driver.cpp
    src/backend_registry.cpp
    src/c_api.cpp
    src/diagnostics.cpp
)
add_library(scanner::core ALIAS scanner_core)

target_include_directories(scanner_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(scanner_core
    PUBLIC Threads::Threads scanner_image scanner_image_gpu
)
target_link_libraries(scanner_core PRIVATE scanner_warnings)
target_compile_features(scanner_core PUBLIC c_std_23 cxx_std_23)
set_target_properties(scanner_core PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    C_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)
if (BUILD_SHARED_LIBS)
    target_compile_definitions(scanner_core
        PUBLIC SCANNER_CORE_SHARED
        PRIVATE SCANNER_CORE_BUILD
    )
endif()
