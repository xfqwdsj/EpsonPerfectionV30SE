if(NOT DEFINED SLANGC OR NOT DEFINED XCRUN OR NOT DEFINED SHADER_SOURCE OR
   NOT DEFINED OUTPUT_DIR OR NOT DEFINED OUTPUT_METALLIB)
  message(FATAL_ERROR "build_shader.cmake requires SLANGC, XCRUN, SHADER_SOURCE, OUTPUT_DIR, and OUTPUT_METALLIB")
endif()

set(ENTRY_NAMES
    apply_lut_8
    apply_lut_16
    apply_shading_8
    apply_shading_16
    crop_copy_8
    crop_copy_16
    resize_8
    resize_16
    color_matrix_8
    color_matrix_16
    color_adjustments_8
    color_adjustments_16
    background_tiles_8
    background_tiles_16
    background_reference
    background_smooth
    background_refine
    background_seed_8
    background_seed_16
    background_apply_8
    background_apply_16
    sample_8
    sample_16
    descreen_8
    descreen_16
    grain_8
    grain_16
    dust_8
    dust_16
    unsharp_horizontal_8
    unsharp_horizontal_16
    unsharp_vertical_8
    unsharp_vertical_16
    unsharp_horizontal_k7_8
    unsharp_horizontal_k7_16
    unsharp_horizontal_k9_8
    unsharp_horizontal_k9_16
    unsharp_vertical_k7_8
    unsharp_vertical_k7_16
    unsharp_vertical_k9_8
    unsharp_vertical_k9_16
    grayscale_8
    grayscale_16
    binary_ordered_8
    binary_ordered_16)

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
