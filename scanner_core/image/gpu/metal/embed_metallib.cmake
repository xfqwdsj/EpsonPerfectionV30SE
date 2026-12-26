if(NOT DEFINED METALLIB OR NOT DEFINED OUTPUT_SOURCE)
  message(FATAL_ERROR "embed_metallib.cmake requires METALLIB and OUTPUT_SOURCE")
endif()

file(READ "${METALLIB}" HEX_CONTENT HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," BYTE_LIST "${HEX_CONTENT}")
file(WRITE "${OUTPUT_SOURCE}" "#include <cstddef>\n\nnamespace scanner::core::gpu::metal_library {\n\nalignas(16) extern const unsigned char kPipelineMetallib[] = {${BYTE_LIST}};\nextern const std::size_t kPipelineMetallibSize = sizeof(kPipelineMetallib);\n\n} // namespace scanner::core::gpu::metal_library\n")
