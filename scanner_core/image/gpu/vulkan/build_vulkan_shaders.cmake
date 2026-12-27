if(NOT DEFINED SLANGC OR NOT DEFINED SHADER_SOURCE OR NOT DEFINED MANIFEST OR
   NOT DEFINED OUTPUT_SOURCE OR NOT DEFINED OUTPUT_DIR)
  message(FATAL_ERROR
    "build_vulkan_shaders.cmake requires SLANGC, SHADER_SOURCE, MANIFEST, OUTPUT_SOURCE, and OUTPUT_DIR")
endif()

file(MAKE_DIRECTORY "${OUTPUT_DIR}")
file(STRINGS "${MANIFEST}" manifest_lines REGEX "^SCANNER_GPU_KERNEL\\(")
if(NOT manifest_lines)
  message(FATAL_ERROR "No SCANNER_GPU_KERNEL entries found in ${MANIFEST}")
endif()

file(WRITE "${OUTPUT_SOURCE}"
"// Generated from image_pipeline.slang and kernel_manifest.def. Do not edit.\n"
"#include \"vulkan_shader_catalog.hpp\"\n\n"
"#include <array>\n"
"#include <cstddef>\n"
"#include <cstdint>\n\n"
"namespace scanner::core::gpu::vulkan_library {\n\n"
"namespace {\n\n")

set(CATALOG_ENTRIES "")
set(KERNEL_COUNT 0)
set(SEEN_KERNEL_NAMES)
set(SEEN_ENTRY_NAMES)

foreach(LINE IN LISTS manifest_lines)
  string(REGEX MATCH "^SCANNER_GPU_KERNEL\\(([A-Za-z0-9_]+), ([A-Za-z0-9_]+)\\)" MATCH "${LINE}")
  if(NOT MATCH)
    message(FATAL_ERROR "Malformed kernel manifest line: ${LINE}")
  endif()
  set(KERNEL_NAME "${CMAKE_MATCH_1}")
  set(ENTRY "${CMAKE_MATCH_2}")
  if(KERNEL_NAME IN_LIST SEEN_KERNEL_NAMES OR ENTRY IN_LIST SEEN_ENTRY_NAMES)
    message(FATAL_ERROR "Duplicate kernel manifest entry: ${LINE}")
  endif()
  list(APPEND SEEN_KERNEL_NAMES "${KERNEL_NAME}")
  list(APPEND SEEN_ENTRY_NAMES "${ENTRY}")
  set(SPV_FILE "${OUTPUT_DIR}/${ENTRY}.spv")
  set(REFLECTION_FILE "${OUTPUT_DIR}/${ENTRY}.reflection.json")

  execute_process(
    COMMAND "${SLANGC}" "${SHADER_SOURCE}" -target spirv -profile spirv_1_5 -fp-mode precise
            -entry "${ENTRY}" -fvk-use-entrypoint-name
            -reflection-json "${REFLECTION_FILE}" -o "${SPV_FILE}"
    RESULT_VARIABLE SLANG_RESULT
    OUTPUT_VARIABLE SLANG_OUTPUT
    ERROR_VARIABLE SLANG_ERROR)
  if(NOT SLANG_RESULT EQUAL 0)
    message(FATAL_ERROR "slangc failed for ${ENTRY}: ${SLANG_OUTPUT}\n${SLANG_ERROR}")
  endif()

  file(READ "${SPV_FILE}" SPV_HEX HEX)
  string(LENGTH "${SPV_HEX}" SPV_HEX_LENGTH)
  if(SPV_HEX_LENGTH EQUAL 0 OR NOT SPV_HEX_LENGTH GREATER 8)
    message(FATAL_ERROR "slangc produced an empty SPIR-V module for ${ENTRY}")
  endif()
  math(EXPR SPV_SIZE "${SPV_HEX_LENGTH} / 2")
  math(EXPR SPV_REMAINDER "${SPV_SIZE} % 4")
  if(NOT SPV_REMAINDER EQUAL 0)
    message(FATAL_ERROR "SPIR-V module for ${ENTRY} is not word aligned (${SPV_SIZE} bytes)")
  endif()
  string(SUBSTRING "${SPV_HEX}" 0 8 SPV_MAGIC)
  if(NOT SPV_MAGIC STREQUAL "03022307")
    message(FATAL_ERROR "SPIR-V module for ${ENTRY} has unexpected magic ${SPV_MAGIC}")
  endif()

  file(READ "${REFLECTION_FILE}" REFLECTION)
  string(JSON ENTRY_COUNT ERROR_VARIABLE JSON_ERROR LENGTH "${REFLECTION}" entryPoints)
  if(NOT JSON_ERROR STREQUAL "NOTFOUND" OR NOT ENTRY_COUNT EQUAL 1)
    message(FATAL_ERROR "Invalid reflection entryPoints for ${ENTRY}: ${JSON_ERROR}")
  endif()
  string(JSON REFLECTED_NAME GET "${REFLECTION}" entryPoints 0 name)
  if(NOT REFLECTED_NAME STREQUAL ENTRY)
    message(FATAL_ERROR "Reflected entry ${REFLECTED_NAME} does not match ${ENTRY}")
  endif()
  string(JSON THREADS_X GET "${REFLECTION}" entryPoints 0 threadGroupSize 0)
  string(JSON THREADS_Y GET "${REFLECTION}" entryPoints 0 threadGroupSize 1)
  string(JSON THREADS_Z GET "${REFLECTION}" entryPoints 0 threadGroupSize 2)
  if(NOT THREADS_X EQUAL 64 OR NOT THREADS_Y EQUAL 1 OR NOT THREADS_Z EQUAL 1)
    message(FATAL_ERROR
      "Entry ${ENTRY} reflected thread group (${THREADS_X}, ${THREADS_Y}, ${THREADS_Z}); expected (64, 1, 1)")
  endif()

  string(JSON PARAM_COUNT LENGTH "${REFLECTION}" entryPoints 0 scope parameters)
  set(UNIFORM_SIZE 0)
  set(STORAGE_COUNT 0)
  set(SEEN_UNIFORM 0)
  math(EXPR LAST_PARAM "${PARAM_COUNT} - 1")
  foreach(PARAM_INDEX RANGE 0 ${LAST_PARAM})
    string(JSON BINDING_KIND ERROR_VARIABLE BINDING_ERROR
           GET "${REFLECTION}" entryPoints 0 scope parameters ${PARAM_INDEX} binding kind)
    if(BINDING_ERROR STREQUAL "NOTFOUND")
      if(NOT BINDING_KIND STREQUAL "descriptorTableSlot")
        message(FATAL_ERROR "Entry ${ENTRY} has an unsupported binding kind ${BINDING_KIND}")
      endif()
      string(JSON BINDING_INDEX
             GET "${REFLECTION}" entryPoints 0 scope parameters ${PARAM_INDEX} binding index)
      string(JSON TYPE_KIND
             GET "${REFLECTION}" entryPoints 0 scope parameters ${PARAM_INDEX} type kind)
      math(EXPR EXPECTED_BINDING "${STORAGE_COUNT} + 1")
      if(BINDING_INDEX EQUAL 0)
        if(NOT TYPE_KIND STREQUAL "constantBuffer" OR SEEN_UNIFORM)
          message(FATAL_ERROR "Entry ${ENTRY} must have exactly one constant buffer at binding 0")
        endif()
        string(JSON UNIFORM_SIZE
               GET "${REFLECTION}" entryPoints 0 scope parameters ${PARAM_INDEX}
                   type elementType sizes 0 value)
        math(EXPR UNIFORM_SIZE "${UNIFORM_SIZE}")
        set(SEEN_UNIFORM 1)
      else()
        if(NOT SEEN_UNIFORM OR NOT TYPE_KIND STREQUAL "resource" OR
           NOT BINDING_INDEX EQUAL EXPECTED_BINDING)
          message(FATAL_ERROR
            "Entry ${ENTRY} has non-contiguous or non-storage descriptor binding ${BINDING_INDEX}")
        endif()
        string(JSON BASE_SHAPE
               GET "${REFLECTION}" entryPoints 0 scope parameters ${PARAM_INDEX} type baseShape)
        if(NOT BASE_SHAPE STREQUAL "structuredBuffer")
          message(FATAL_ERROR
            "Entry ${ENTRY} binding ${BINDING_INDEX} is ${BASE_SHAPE}, expected structuredBuffer")
        endif()
        if(STORAGE_COUNT GREATER_EQUAL 4)
          message(FATAL_ERROR "Entry ${ENTRY} exceeds the four-storage-buffer kernel contract")
        endif()
        math(EXPR STORAGE_COUNT "${STORAGE_COUNT} + 1")
      endif()
    else()
      string(JSON SEMANTIC_NAME ERROR_VARIABLE SEMANTIC_ERROR
             GET "${REFLECTION}" entryPoints 0 scope parameters ${PARAM_INDEX} semanticName)
      if(NOT SEMANTIC_ERROR STREQUAL "NOTFOUND" OR NOT SEMANTIC_NAME STREQUAL "SV_DISPATCHTHREADID")
        message(FATAL_ERROR "Failed to inspect reflection binding for ${ENTRY}: ${BINDING_ERROR}")
      endif()
    endif()
  endforeach()
  if(NOT SEEN_UNIFORM OR UNIFORM_SIZE LESS_EQUAL 0 OR STORAGE_COUNT LESS 1)
    message(FATAL_ERROR "Entry ${ENTRY} has incomplete Vulkan descriptor metadata")
  endif()
  if(UNIFORM_SIZE GREATER 4096)
    message(FATAL_ERROR "Entry ${ENTRY} reflected uniform block size ${UNIFORM_SIZE} exceeds 4096 bytes")
  endif()

  string(REGEX REPLACE
    "([0-9a-f][0-9a-f])([0-9a-f][0-9a-f])([0-9a-f][0-9a-f])([0-9a-f][0-9a-f])"
    "0x\\4\\3\\2\\1," SPIRV_WORDS "${SPV_HEX}")
  string(REGEX REPLACE "(.{88})" "\\1\n" SPIRV_WORDS "${SPIRV_WORDS}")
  string(STRIP "${SPIRV_WORDS}" SPIRV_WORDS)
  file(APPEND "${OUTPUT_SOURCE}"
    "constexpr std::uint32_t k${ENTRY}Spirv[] = {\n${SPIRV_WORDS}\n};\n\n")

  string(APPEND CATALOG_ENTRIES
    "  KernelShader{k${ENTRY}Spirv,\n"
    "               sizeof(k${ENTRY}Spirv),\n"
    "               ${UNIFORM_SIZE}U,\n"
    "               ${STORAGE_COUNT}U,\n"
    "               \"${ENTRY}\",\n"
    "               ${THREADS_X}U,\n"
    "               ${THREADS_Y}U,\n"
    "               ${THREADS_Z}U},\n")
  math(EXPR KERNEL_COUNT "${KERNEL_COUNT} + 1")
endforeach()

file(APPEND "${OUTPUT_SOURCE}"
  "} // namespace\n\n"
  "const std::array<KernelShader, kKernelShaderCount> kKernelShaders = {{\n"
  "${CATALOG_ENTRIES}"
  "}};\n\n"
  "static_assert(${KERNEL_COUNT}U == kKernelShaderCount, \"kernel manifest count mismatch\");\n"
  "static_assert(kKernelShaders.size() == kKernelShaderCount);\n\n"
  "} // namespace scanner::core::gpu::vulkan_library\n")
