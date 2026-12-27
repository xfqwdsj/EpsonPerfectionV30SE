add_library(scanner_image
    image.cpp
    image_pipeline.cpp
    image_codec.cpp
)
add_library(scanner::image ALIAS scanner_image)

target_include_directories(scanner_image
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../include>
)
target_link_libraries(scanner_image
    PRIVATE lcms2::lcms2 PNG::PNG scanner_warnings
)
target_compile_features(scanner_image PUBLIC cxx_std_23)
set_target_properties(scanner_image PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)

add_library(scanner_image_gpu
    gpu/gpu_pipeline.cpp
)
add_library(scanner::image_gpu ALIAS scanner_image_gpu)

target_include_directories(scanner_image_gpu
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/gpu
        ${CMAKE_CURRENT_SOURCE_DIR}/gpu/vulkan
)
target_link_libraries(scanner_image_gpu
    PUBLIC scanner_image
    PRIVATE scanner_warnings
)
target_compile_features(scanner_image_gpu PUBLIC cxx_std_23)
set_target_properties(scanner_image_gpu PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)
scanner_apply_gpu_build_definitions(scanner_image_gpu)

if(SCANNER_HAVE_METAL)
    find_program(SLANGC_EXECUTABLE NAMES slangc REQUIRED)
    find_program(XCRUN_EXECUTABLE NAMES xcrun REQUIRED)
    find_library(METAL_FRAMEWORK Metal REQUIRED)
    find_library(FOUNDATION_FRAMEWORK Foundation REQUIRED)

    set(SCANNER_METAL_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/gpu_metal")
    set(SCANNER_METAL_METALLIB "${SCANNER_METAL_GENERATED_DIR}/image_pipeline.metallib")
    set(SCANNER_METAL_EMBEDDED_SOURCE "${SCANNER_METAL_GENERATED_DIR}/image_pipeline_metal_library.cpp")

    add_custom_command(
        OUTPUT
            "${SCANNER_METAL_METALLIB}"
            "${SCANNER_METAL_EMBEDDED_SOURCE}"
        COMMAND
            "${CMAKE_COMMAND}"
            "-DSLANGC=${SLANGC_EXECUTABLE}"
            "-DXCRUN=${XCRUN_EXECUTABLE}"
            "-DSHADER_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/gpu/shaders/image_pipeline.slang"
            "-DMANIFEST=${CMAKE_CURRENT_SOURCE_DIR}/gpu/kernel_manifest.def"
            "-DOUTPUT_DIR=${SCANNER_METAL_GENERATED_DIR}"
            "-DOUTPUT_METALLIB=${SCANNER_METAL_METALLIB}"
            "-DDEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/gpu/metal/build_shader.cmake"
        COMMAND
            "${CMAKE_COMMAND}"
            "-DMETALLIB=${SCANNER_METAL_METALLIB}"
            "-DOUTPUT_SOURCE=${SCANNER_METAL_EMBEDDED_SOURCE}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/gpu/metal/embed_metallib.cmake"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/gpu/shaders/image_pipeline.slang"
            "${CMAKE_CURRENT_SOURCE_DIR}/gpu/kernel_manifest.def"
            "${CMAKE_CURRENT_SOURCE_DIR}/gpu/metal/build_shader.cmake"
            "${CMAKE_CURRENT_SOURCE_DIR}/gpu/metal/embed_metallib.cmake"
        COMMENT "Compiling Slang shaders for Metal"
        VERBATIM
    )

    target_sources(scanner_image_gpu PRIVATE
        gpu/metal/metal_backend.mm
        "${SCANNER_METAL_EMBEDDED_SOURCE}"
    )
    set_source_files_properties(gpu/metal/metal_backend.mm
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc"
    )
    target_link_libraries(scanner_image_gpu PUBLIC
        "${METAL_FRAMEWORK}"
        "${FOUNDATION_FRAMEWORK}"
    )
endif()

if(SCANNER_HAVE_VULKAN)
    find_package(Vulkan REQUIRED)
    find_program(SLANGC_EXECUTABLE NAMES slangc REQUIRED)

    set(SCANNER_VULKAN_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/gpu_vulkan")
    set(SCANNER_VULKAN_GENERATED_SOURCE "${SCANNER_VULKAN_GENERATED_DIR}/vulkan_shaders.cpp")

    add_custom_command(
        OUTPUT "${SCANNER_VULKAN_GENERATED_SOURCE}"
        COMMAND
            "${CMAKE_COMMAND}"
            "-DSLANGC=${SLANGC_EXECUTABLE}"
            "-DSHADER_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/gpu/shaders/image_pipeline.slang"
            "-DMANIFEST=${CMAKE_CURRENT_SOURCE_DIR}/gpu/kernel_manifest.def"
            "-DOUTPUT_SOURCE=${SCANNER_VULKAN_GENERATED_SOURCE}"
            "-DOUTPUT_DIR=${SCANNER_VULKAN_GENERATED_DIR}/generated"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/gpu/vulkan/build_vulkan_shaders.cmake"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/gpu/shaders/image_pipeline.slang"
            "${CMAKE_CURRENT_SOURCE_DIR}/gpu/kernel_manifest.def"
            "${CMAKE_CURRENT_SOURCE_DIR}/gpu/vulkan/build_vulkan_shaders.cmake"
        COMMENT "Compiling Slang shaders and reflection metadata for Vulkan"
        VERBATIM
    )

    target_sources(scanner_image_gpu PRIVATE
        gpu/vulkan/vulkan_backend.cpp
        "${SCANNER_VULKAN_GENERATED_SOURCE}"
    )
    target_link_libraries(scanner_image_gpu PRIVATE Vulkan::Vulkan)
endif()
