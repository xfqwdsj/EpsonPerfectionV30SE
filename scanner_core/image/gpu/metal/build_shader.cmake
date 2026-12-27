if(NOT DEFINED SLANGC OR NOT DEFINED XCRUN OR NOT DEFINED SHADER_SOURCE OR
   NOT DEFINED OUTPUT_DIR OR NOT DEFINED OUTPUT_METALLIB)
  message(FATAL_ERROR "build_shader.cmake requires SLANGC, XCRUN, SHADER_SOURCE, OUTPUT_DIR, and OUTPUT_METALLIB")
endif()

if(NOT DEFINED MANIFEST)
  message(FATAL_ERROR "build_shader.cmake requires MANIFEST")
endif()
file(STRINGS "${MANIFEST}" MANIFEST_LINES REGEX "^SCANNER_GPU_KERNEL\\(")
if(NOT MANIFEST_LINES)
  message(FATAL_ERROR "No SCANNER_GPU_KERNEL entries found in ${MANIFEST}")
endif()
set(ENTRY_NAMES)
set(SEEN_ENTRY_NAMES)
foreach(MANIFEST_LINE IN LISTS MANIFEST_LINES)
  string(REGEX MATCH "^SCANNER_GPU_KERNEL\\(([A-Za-z0-9_]+), ([A-Za-z0-9_]+)\\)" MANIFEST_MATCH "${MANIFEST_LINE}")
  if(NOT MANIFEST_MATCH)
    message(FATAL_ERROR "Malformed kernel manifest line: ${MANIFEST_LINE}")
  endif()
  set(ENTRY "${CMAKE_MATCH_2}")
  if(ENTRY IN_LIST SEEN_ENTRY_NAMES)
    message(FATAL_ERROR "Duplicate kernel manifest entry: ${MANIFEST_LINE}")
  endif()
  list(APPEND SEEN_ENTRY_NAMES "${ENTRY}")
  list(APPEND ENTRY_NAMES "${ENTRY}")
endforeach()
file(MAKE_DIRECTORY "${OUTPUT_DIR}")
set(AIR_FILES)

foreach(ENTRY IN LISTS ENTRY_NAMES)
  set(METAL_FILE "${OUTPUT_DIR}/${ENTRY}.metal")
  set(AIR_FILE "${OUTPUT_DIR}/${ENTRY}.air")

  execute_process(
    COMMAND "${SLANGC}" "${SHADER_SOURCE}" -target metal -fp-mode precise -entry "${ENTRY}" -o "${METAL_FILE}"
    RESULT_VARIABLE SLANG_RESULT
    OUTPUT_VARIABLE SLANG_OUTPUT
    ERROR_VARIABLE SLANG_ERROR)
  if(NOT SLANG_RESULT EQUAL 0)
    message(FATAL_ERROR "slangc failed for ${ENTRY}: ${SLANG_OUTPUT}\n${SLANG_ERROR}")
  endif()

  set(METAL_COMMAND
      "${XCRUN}" --sdk macosx metal -c
      -fmetal-math-mode=safe
      -fmetal-math-fp32-functions=precise)
  if(DEFINED DEPLOYMENT_TARGET AND NOT DEPLOYMENT_TARGET STREQUAL "")
    list(APPEND METAL_COMMAND "-mmacosx-version-min=${DEPLOYMENT_TARGET}")
  endif()
  list(APPEND METAL_COMMAND "${METAL_FILE}" -o "${AIR_FILE}")

  execute_process(
    COMMAND ${METAL_COMMAND}
    RESULT_VARIABLE METAL_RESULT
    OUTPUT_VARIABLE METAL_OUTPUT
    ERROR_VARIABLE METAL_ERROR)
  if(NOT METAL_RESULT EQUAL 0)
    message(FATAL_ERROR "Metal compiler failed for ${ENTRY}: ${METAL_OUTPUT}\n${METAL_ERROR}")
  endif()

  list(APPEND AIR_FILES "${AIR_FILE}")
endforeach()

execute_process(
  COMMAND "${XCRUN}" --sdk macosx metallib ${AIR_FILES} -o "${OUTPUT_METALLIB}"
  RESULT_VARIABLE LINK_RESULT
  OUTPUT_VARIABLE LINK_OUTPUT
  ERROR_VARIABLE LINK_ERROR)
if(NOT LINK_RESULT EQUAL 0)
  message(FATAL_ERROR "metallib failed: ${LINK_OUTPUT}\n${LINK_ERROR}")
endif()
