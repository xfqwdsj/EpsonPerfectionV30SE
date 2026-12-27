if(NOT DEFINED CLI OR NOT EXISTS "${CLI}")
    message(FATAL_ERROR "CLI executable is missing: ${CLI}")
endif()
if(NOT DEFINED WORK_DIR OR WORK_DIR STREQUAL "")
    message(FATAL_ERROR "WORK_DIR is required")
endif()
if(NOT DEFINED SCANNER_HAVE_CLI_SYSTEM_PAPERS OR NOT DEFINED SCANNER_HAVE_CLI_APP_PAPER_STORAGE)
    message(FATAL_ERROR "CLI capability build results are required")
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

function(run_cli out_var err_var result_var)
    execute_process(
        COMMAND "${CLI}" ${ARGN}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error_output
    )
    set("${out_var}" "${output}" PARENT_SCOPE)
    set("${err_var}" "${error_output}" PARENT_SCOPE)
    set("${result_var}" "${result}" PARENT_SCOPE)
endfunction()

function(require_success result error_output)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "CLI failed with ${result}: ${error_output}")
    endif()
endfunction()

function(extract_recipe_value recipe_text key out_var)
    string(REGEX MATCH "${key}=([-+0-9.eE]+)" match "${recipe_text}")
    if(match STREQUAL "")
        message(FATAL_ERROR "recipe value is missing for ${key}")
    endif()
    string(REGEX REPLACE "^${key}=" "" value "${match}")
    set("${out_var}" "${value}" PARENT_SCOPE)
endfunction()

run_cli(help_out help_err help_result --help)
require_success("${help_result}" "${help_err}")
if(NOT help_err STREQUAL "")
    message(FATAL_ERROR "--help wrote to stderr: ${help_err}")
endif()
string(FIND "${help_out}" "Epson Perfection V30 SE scanner core CLI" help_position)
if(help_position EQUAL -1)
    message(FATAL_ERROR "--help did not print usage on stdout")
endif()
if(SCANNER_GPU_SUPPORTS_METAL AND SCANNER_GPU_SUPPORTS_VULKAN)
    set(expected_processing_choices "auto, cpu, metal, or vulkan")
elseif(SCANNER_GPU_SUPPORTS_METAL)
    set(expected_processing_choices "auto, cpu, or metal")
elseif(SCANNER_GPU_SUPPORTS_VULKAN)
    set(expected_processing_choices "auto, cpu, or vulkan")
else()
    set(expected_processing_choices "auto or cpu")
endif()
string(FIND "${help_out}" "Post-process backend: ${expected_processing_choices}" processing_help_position)
if(processing_help_position EQUAL -1)
    message(FATAL_ERROR
        "--help omitted the supported processing choices '${expected_processing_choices}': ${help_out}")
endif()
if(NOT SCANNER_GPU_SUPPORTS_METAL)
    string(FIND "${help_out}" "metal" metal_help_position)
    if(NOT metal_help_position EQUAL -1)
        message(FATAL_ERROR "--help exposed the unsupported Metal processing backend")
    endif()
endif()
if(NOT SCANNER_GPU_SUPPORTS_VULKAN)
    string(FIND "${help_out}" "vulkan" vulkan_help_position)
    if(NOT vulkan_help_position EQUAL -1)
        message(FATAL_ERROR "--help exposed the unsupported Vulkan processing backend")
    endif()
endif()

if(SCANNER_HAVE_CLI_SYSTEM_PAPERS AND SCANNER_HAVE_CLI_APP_PAPER_STORAGE)
    set(expected_paper_list_help "List built-in, system, and custom paper sizes")
    set(expected_paper_id_help "built-in, system, or custom paper ID")
elseif(SCANNER_HAVE_CLI_SYSTEM_PAPERS)
    set(expected_paper_list_help "List built-in and system paper sizes")
    set(expected_paper_id_help "built-in or system paper ID")
elseif(SCANNER_HAVE_CLI_APP_PAPER_STORAGE)
    set(expected_paper_list_help "List built-in and custom paper sizes")
    set(expected_paper_id_help "built-in or custom paper ID")
else()
    set(expected_paper_list_help "List built-in paper sizes")
    set(expected_paper_id_help "built-in paper ID")
endif()
string(FIND "${help_out}" "${expected_paper_list_help}" paper_list_help_position)
if(paper_list_help_position EQUAL -1)
    message(FATAL_ERROR
        "--help omitted the compiled paper catalog description '${expected_paper_list_help}': ${help_out}")
endif()
string(FIND "${help_out}" "${expected_paper_id_help}" paper_id_help_position)
if(paper_id_help_position EQUAL -1)
    message(FATAL_ERROR
        "--help omitted the compiled paper ID description '${expected_paper_id_help}': ${help_out}")
endif()
string(FIND "${help_out}" "papers add" papers_add_help_position)
string(FIND "${help_out}" "papers delete" papers_delete_help_position)
if(SCANNER_HAVE_CLI_APP_PAPER_STORAGE)
    if(papers_add_help_position EQUAL -1 OR papers_delete_help_position EQUAL -1)
        message(FATAL_ERROR "--help omitted enabled custom paper persistence commands: ${help_out}")
    endif()
else()
    if(NOT papers_add_help_position EQUAL -1 OR NOT papers_delete_help_position EQUAL -1)
        message(FATAL_ERROR
            "--help exposed custom paper persistence commands without storage capability: ${help_out}")
    endif()
endif()

if(SCANNER_HAVE_MOCK)
    string(FIND "${help_out}" "mock-scan" mock_help_position)
    if(mock_help_position EQUAL -1)
        message(FATAL_ERROR "--help omitted the available mock backend")
    endif()
    if(NOT SCANNER_GPU_SUPPORTS_METAL)
        run_cli(metal_out metal_err metal_result mock-scan
                --output "${WORK_DIR}/unsupported-metal.png" --processing metal)
        if(metal_result EQUAL 0)
            message(FATAL_ERROR "unsupported Metal processing backend unexpectedly succeeded")
        endif()
        string(FIND "${metal_err}" "--processing requires ${expected_processing_choices}" metal_message_position)
        if(metal_message_position EQUAL -1)
            message(FATAL_ERROR "unsupported Metal processing diagnostic was incomplete: ${metal_err}")
        endif()
    endif()
    if(NOT SCANNER_GPU_SUPPORTS_VULKAN)
        run_cli(vulkan_out vulkan_err vulkan_result mock-scan
                --output "${WORK_DIR}/unsupported-vulkan.png" --processing vulkan)
        if(vulkan_result EQUAL 0)
            message(FATAL_ERROR "unsupported Vulkan processing backend unexpectedly succeeded")
        endif()
        string(FIND "${vulkan_err}" "--processing requires ${expected_processing_choices}" vulkan_message_position)
        if(vulkan_message_position EQUAL -1)
            message(FATAL_ERROR "unsupported Vulkan processing diagnostic was incomplete: ${vulkan_err}")
        endif()
    endif()
    if(SCANNER_GPU_SUPPORTS_METAL AND NOT SCANNER_HAVE_METAL)
        run_cli(metal_not_compiled_out metal_not_compiled_err metal_not_compiled_result mock-scan
                --output "${WORK_DIR}/metal-not-compiled.png" --processing metal)
        if(metal_not_compiled_result EQUAL 0)
            message(FATAL_ERROR "uncompiled Metal processing backend unexpectedly succeeded")
        endif()
        string(FIND "${metal_not_compiled_err}" "Metal GPU backend is not compiled" metal_compiled_message_position)
        string(FIND "${metal_not_compiled_err}" "[diagnostic 107]" metal_diagnostic_position)
        if(metal_compiled_message_position EQUAL -1 OR metal_diagnostic_position EQUAL -1)
            message(FATAL_ERROR "uncompiled Metal diagnostic was incomplete: ${metal_not_compiled_err}")
        endif()
    endif()
    if(SCANNER_GPU_SUPPORTS_VULKAN AND NOT SCANNER_HAVE_VULKAN)
        run_cli(vulkan_not_compiled_out vulkan_not_compiled_err vulkan_not_compiled_result mock-scan
                --output "${WORK_DIR}/vulkan-not-compiled.png" --processing vulkan)
        if(vulkan_not_compiled_result EQUAL 0)
            message(FATAL_ERROR "uncompiled Vulkan processing backend unexpectedly succeeded")
        endif()
        string(FIND "${vulkan_not_compiled_err}" "Vulkan GPU backend is not compiled" vulkan_compiled_message_position)
        string(FIND "${vulkan_not_compiled_err}" "[diagnostic 195]" vulkan_diagnostic_position)
        if(vulkan_compiled_message_position EQUAL -1 OR vulkan_diagnostic_position EQUAL -1)
            message(FATAL_ERROR "uncompiled Vulkan diagnostic was incomplete: ${vulkan_not_compiled_err}")
        endif()
    endif()
    run_cli(bad_out bad_err bad_result mock-scan --unknown-option)
    if(bad_result EQUAL 0)
        message(FATAL_ERROR "unknown option unexpectedly succeeded")
    endif()
    if(NOT bad_out STREQUAL "")
        message(FATAL_ERROR "unknown option wrote to stdout: ${bad_out}")
    endif()
    string(FIND "${bad_err}" "unknown option" unknown_position)
    if(unknown_position EQUAL -1)
        message(FATAL_ERROR "unknown option diagnostic was not printed on stderr: ${bad_err}")
    endif()
else()
    string(FIND "${help_out}" "mock-scan" mock_help_position)
    if(NOT mock_help_position EQUAL -1)
        message(FATAL_ERROR "--help exposed the unavailable mock backend")
    endif()
    run_cli(mock_out mock_err mock_result mock-scan --help)
    if(mock_result EQUAL 0)
        message(FATAL_ERROR "unavailable mock-scan unexpectedly succeeded")
    endif()
    string(FIND "${mock_out}" "mock-scan" mock_usage_position)
    if(NOT mock_usage_position EQUAL -1)
        message(FATAL_ERROR "unavailable mock command appeared in usage output")
    endif()
    string(FIND "${mock_err}" "unknown command: mock-scan" mock_unknown_position)
    if(mock_unknown_position EQUAL -1)
        message(FATAL_ERROR "unavailable mock-scan was not treated as unknown: ${mock_err}")
    endif()
endif()

set(SCANNER_EXPECT_NATIVE FALSE)
if(SCANNER_HAVE_LIBUSB OR SCANNER_HAVE_USBSCAN)
    set(SCANNER_EXPECT_NATIVE TRUE)
endif()

if(SCANNER_EXPECT_NATIVE)
    string(FIND "${help_out}" "  scan --output FILE" scan_help_position)
    if(scan_help_position EQUAL -1)
        message(FATAL_ERROR "--help omitted the available native transport backend")
    endif()
else()
    string(FIND "${help_out}" "  scan --output FILE" scan_help_position)
    if(NOT scan_help_position EQUAL -1)
        message(FATAL_ERROR "--help exposed an unavailable native transport backend")
    endif()
    run_cli(scan_out scan_err scan_result scan --output "${WORK_DIR}/unused.png")
    if(scan_result EQUAL 0)
        message(FATAL_ERROR "unavailable scan unexpectedly succeeded")
    endif()
    string(FIND "${scan_out}" "  scan --output FILE" scan_usage_position)
    if(NOT scan_usage_position EQUAL -1)
        message(FATAL_ERROR "unavailable native command appeared in usage output")
    endif()
    string(FIND "${scan_err}" "unknown command: scan" scan_unknown_position)
    if(scan_unknown_position EQUAL -1)
        message(FATAL_ERROR "unavailable scan was not treated as unknown: ${scan_err}")
    endif()
endif()

run_cli(papers_out papers_err papers_result papers list)
require_success("${papers_result}" "${papers_err}")
if(NOT papers_err STREQUAL "")
    message(FATAL_ERROR "papers list wrote to stderr: ${papers_err}")
endif()
string(FIND "${papers_out}" "builtin.a4" a4_position)
string(FIND "${papers_out}" "8.268x11.693 in" dimension_position)
if(a4_position EQUAL -1 OR dimension_position EQUAL -1)
    message(FATAL_ERROR "papers list output is malformed: ${papers_out}")
endif()
if(NOT SCANNER_HAVE_CLI_SYSTEM_PAPERS)
    string(FIND "${papers_out}" "\tsystem\t" system_row_position)
    if(NOT system_row_position EQUAL -1)
        message(FATAL_ERROR "papers list exposed system papers without system paper capability")
    endif()
endif()
if(NOT SCANNER_HAVE_CLI_APP_PAPER_STORAGE)
    string(FIND "${papers_out}" "\tcustom\t" custom_row_position)
    if(NOT custom_row_position EQUAL -1)
        message(FATAL_ERROR "papers list exposed custom papers without app paper storage capability")
    endif()
endif()

if(SCANNER_HAVE_CLI_APP_PAPER_STORAGE)
    run_cli(add_usage_out add_usage_err add_usage_result papers add)
    if(add_usage_result EQUAL 0)
        message(FATAL_ERROR "papers add without arguments unexpectedly succeeded")
    endif()
    string(FIND "${add_usage_err}" "usage: papers add NAME WIDTHxHEIGHT[mm|in]" add_usage_position)
    if(add_usage_position EQUAL -1)
        message(FATAL_ERROR "papers add was not dispatched to the storage capability: ${add_usage_err}")
    endif()
    run_cli(delete_usage_out delete_usage_err delete_usage_result papers delete)
    if(delete_usage_result EQUAL 0)
        message(FATAL_ERROR "papers delete without arguments unexpectedly succeeded")
    endif()
    string(FIND "${delete_usage_err}" "usage: papers delete ID" delete_usage_position)
    if(delete_usage_position EQUAL -1)
        message(FATAL_ERROR "papers delete was not dispatched to the storage capability: ${delete_usage_err}")
    endif()
else()
    run_cli(add_out add_err add_result papers add "Contract Paper" 100x200mm)
    if(add_result EQUAL 0)
        message(FATAL_ERROR "papers add unexpectedly succeeded without storage capability")
    endif()
    string(FIND "${add_err}" "unknown papers action: add" add_unknown_position)
    if(add_unknown_position EQUAL -1)
        message(FATAL_ERROR "papers add was not rejected as an absent command: ${add_err}")
    endif()
    run_cli(delete_out delete_err delete_result papers delete custom.contract)
    if(delete_result EQUAL 0)
        message(FATAL_ERROR "papers delete unexpectedly succeeded without storage capability")
    endif()
    string(FIND "${delete_err}" "unknown papers action: delete" delete_unknown_position)
    if(delete_unknown_position EQUAL -1)
        message(FATAL_ERROR "papers delete was not rejected as an absent command: ${delete_err}")
    endif()
endif()

if(SCANNER_HAVE_MOCK)
    set(gamma_recipe "${WORK_DIR}/gamma.v30")
    run_cli(
        gamma_out gamma_err gamma_result
        mock-scan
        --output "${WORK_DIR}/gamma.png"
        --width 64
        --height 64
        --processing cpu
        --gamma 0.00001
        --recipe-save "${gamma_recipe}"
    )
    require_success("${gamma_result}" "${gamma_err}")
    if(NOT gamma_out MATCHES "wrote .*gamma\\.png")
        message(FATAL_ERROR "gamma scan did not report output on stdout: ${gamma_out}")
    endif()
    string(FIND "${gamma_err}" "scan progress 100%" progress_position)
    if(progress_position EQUAL -1)
        message(FATAL_ERROR "gamma scan did not report progress on stderr: ${gamma_err}")
    endif()
    file(READ "${gamma_recipe}" gamma_recipe_text)
    extract_recipe_value("${gamma_recipe_text}" "gamma" persisted_gamma)
    if(persisted_gamma STREQUAL "0" OR persisted_gamma STREQUAL "0.0000")
        message(FATAL_ERROR "gamma was rounded to zero in recipe: ${persisted_gamma}")
    endif()
    run_cli(
        gamma_reload_out gamma_reload_err gamma_reload_result
        mock-scan
        --output "${WORK_DIR}/gamma_reloaded.png"
        --processing cpu
        --recipe-load "${gamma_recipe}"
    )
    require_success("${gamma_reload_result}" "${gamma_reload_err}")

    if(NOT SCANNER_GPU_SUPPORTS_METAL OR NOT SCANNER_GPU_SUPPORTS_VULKAN)
        if(NOT SCANNER_GPU_SUPPORTS_METAL)
            set(unsupported_processing_backend "metal")
        else()
            set(unsupported_processing_backend "vulkan")
        endif()
        string(REPLACE "processing.backend=cpu"
                       "processing.backend=${unsupported_processing_backend}"
                       unsupported_recipe_text "${gamma_recipe_text}")
        set(unsupported_recipe "${WORK_DIR}/unsupported-processing.v30")
        file(WRITE "${unsupported_recipe}" "${unsupported_recipe_text}")
        run_cli(
            unsupported_recipe_out unsupported_recipe_err unsupported_recipe_result
            mock-scan
            --output "${WORK_DIR}/unsupported-processing.png"
            --recipe-load "${unsupported_recipe}"
        )
        if(unsupported_recipe_result EQUAL 0)
            message(FATAL_ERROR "unsupported platform processing backend in recipe unexpectedly succeeded")
        endif()
        string(FIND "${unsupported_recipe_err}" "invalid recipe processing.backend" unsupported_recipe_message_position)
        if(unsupported_recipe_message_position EQUAL -1)
            message(FATAL_ERROR "unsupported platform processing recipe diagnostic was incomplete: ${unsupported_recipe_err}")
        endif()
    endif()

    set(background_recipe "${WORK_DIR}/background.v30")
    run_cli(
        background_out background_err background_result
        mock-scan
        --output "${WORK_DIR}/background.png"
        --width 64
        --height 64
        --processing cpu
        --background-normalization on
        --background-normalization-strength 0.75
        --background-scale 1.5
        --background-smoothing 0.4
        --background-ink-protection 0.6
        --background-color-tolerance 0.7
        --recipe-save "${background_recipe}"
    )
    require_success("${background_result}" "${background_err}")
    file(READ "${background_recipe}" background_recipe_text)
    extract_recipe_value("${background_recipe_text}" "background.enabled" persisted_bg_enabled)
    extract_recipe_value("${background_recipe_text}" "background.strength" persisted_bg_strength)
    extract_recipe_value("${background_recipe_text}" "background.scale" persisted_bg_scale)
    extract_recipe_value("${background_recipe_text}" "background.smoothing" persisted_bg_smoothing)
    extract_recipe_value("${background_recipe_text}" "background.ink_protection" persisted_bg_ink)
    extract_recipe_value("${background_recipe_text}" "background.color_tolerance" persisted_bg_color)
    if(NOT persisted_bg_enabled STREQUAL "1" OR NOT persisted_bg_strength STREQUAL "0.75" OR
       NOT persisted_bg_scale STREQUAL "1.5" OR NOT persisted_bg_smoothing STREQUAL "0.4" OR
       NOT persisted_bg_ink STREQUAL "0.6" OR NOT persisted_bg_color STREQUAL "0.7")
        message(FATAL_ERROR "background normalization recipe fields were not preserved")
    endif()
    run_cli(
        background_reload_out background_reload_err background_reload_result
        mock-scan
        --output "${WORK_DIR}/background_reloaded.png"
        --processing cpu
        --recipe-load "${background_recipe}"
    )
    require_success("${background_reload_result}" "${background_reload_err}")

    set(crop_recipe "${WORK_DIR}/crop.v30")
    run_cli(
        crop_out crop_err crop_result
        mock-scan
        --output "${WORK_DIR}/crop.png"
        --width 64
        --height 64
        --processing cpu
        --crop 0,0,0.00001,1
        --recipe-save "${crop_recipe}"
    )
    require_success("${crop_result}" "${crop_err}")
    file(READ "${crop_recipe}" crop_recipe_text)
    extract_recipe_value("${crop_recipe_text}" "crop.width" persisted_crop_width)
    if(persisted_crop_width STREQUAL "0" OR persisted_crop_width STREQUAL "0.0000")
        message(FATAL_ERROR "crop width was rounded to zero in recipe: ${persisted_crop_width}")
    endif()
    run_cli(
        crop_reload_out crop_reload_err crop_reload_result
        mock-scan
        --output "${WORK_DIR}/crop_reloaded.png"
        --processing cpu
        --recipe-load "${crop_recipe}"
    )
    require_success("${crop_reload_result}" "${crop_reload_err}")

    string(REPLACE "gamma=${persisted_gamma}" "gamma=0" broken_gamma_recipe "${gamma_recipe_text}")
    set(broken_gamma_path "${WORK_DIR}/broken_gamma.v30")
    file(WRITE "${broken_gamma_path}" "${broken_gamma_recipe}")
    run_cli(
        broken_gamma_out broken_gamma_err broken_gamma_result
        mock-scan
        --output "${WORK_DIR}/broken_gamma.png"
        --processing cpu
        --recipe-load "${broken_gamma_path}"
    )
    if(broken_gamma_result EQUAL 0)
        message(FATAL_ERROR "invalid gamma recipe unexpectedly succeeded")
    endif()
    string(FIND "${broken_gamma_err}" "gamma is invalid" gamma_message_position)
    string(FIND "${broken_gamma_err}" "[diagnostic 70]" gamma_id_position)
    if(gamma_message_position EQUAL -1 OR gamma_id_position EQUAL -1)
        message(FATAL_ERROR "gamma diagnostic is incomplete: ${broken_gamma_err}")
    endif()

    string(REPLACE "crop.width=${persisted_crop_width}" "crop.width=0" broken_crop_recipe "${crop_recipe_text}")
    set(broken_crop_path "${WORK_DIR}/broken_crop.v30")
    file(WRITE "${broken_crop_path}" "${broken_crop_recipe}")
    run_cli(
        broken_crop_out broken_crop_err broken_crop_result
        mock-scan
        --output "${WORK_DIR}/broken_crop.png"
        --processing cpu
        --recipe-load "${broken_crop_path}"
    )
    if(broken_crop_result EQUAL 0)
        message(FATAL_ERROR "invalid crop recipe unexpectedly succeeded")
    endif()
    string(FIND "${broken_crop_err}" "normalized crop rectangle is invalid" crop_message_position)
    string(FIND "${broken_crop_err}" "[diagnostic 59]" crop_id_position)
    if(crop_message_position EQUAL -1 OR crop_id_position EQUAL -1)
        message(FATAL_ERROR "crop diagnostic is incomplete: ${broken_crop_err}")
    endif()

    set(inline_one_recipe "${WORK_DIR}/inline_one.v30")
    set(inline_two_recipe "${WORK_DIR}/inline_two.v30")
    run_cli(
        inline_one_out inline_one_err inline_one_result
        mock-scan
        --output "${WORK_DIR}/inline_one.png"
        --width 64
        --height 64
        --processing cpu
        --paper 1.001x1.001
        --recipe-save "${inline_one_recipe}"
    )
    require_success("${inline_one_result}" "${inline_one_err}")
    run_cli(
        inline_two_out inline_two_err inline_two_result
        mock-scan
        --output "${WORK_DIR}/inline_two.png"
        --width 64
        --height 64
        --processing cpu
        --paper 1.002x1.002
        --recipe-save "${inline_two_recipe}"
    )
    require_success("${inline_two_result}" "${inline_two_err}")
    file(READ "${inline_one_recipe}" inline_one_text)
    file(READ "${inline_two_recipe}" inline_two_text)
    string(REGEX MATCH "scan\\.paper\\.id=([A-Za-z0-9._-]+)" inline_one_match "${inline_one_text}")
    string(REGEX MATCH "scan\\.paper\\.id=([A-Za-z0-9._-]+)" inline_two_match "${inline_two_text}")
    if(inline_one_match STREQUAL "" OR inline_two_match STREQUAL "")
        message(FATAL_ERROR "inline paper IDs were not written to recipes")
    endif()
    if(inline_one_match STREQUAL inline_two_match)
        message(FATAL_ERROR "distinct inline paper sizes collided: ${inline_one_match}")
    endif()
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
