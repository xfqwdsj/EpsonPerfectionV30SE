#ifndef SCANNER_TESTS_SRC_TEST_CASES_HPP
#define SCANNER_TESTS_SRC_TEST_CASES_HPP

void test_boundary_arithmetic_helpers();
void test_background_tile_refinement_contract();
void test_little_endian_decoders();
void test_sha256_and_firmware();
void test_scan_options_and_plan();
void test_windows_official_plan_details();
void test_v30se_real_info_block_plan();
void test_mock_end_to_end();
void test_v30se_info_mock_wiring();
void test_image_pixel_transforms();
void test_image_encoding_and_layout();
void test_image_calibration_layout();
void test_image_enhancements();
void test_image_background_normalization();
void test_image_geometry();
void test_gpu_image_pipeline();
void test_gpu_image_large_dispatch();
void test_c_api_image_processing();
void test_c_api();
void test_transport_registry_contract();
void test_c_api_diagnostics();

#if SCANNER_HAVE_CLI_COMMON
void test_cli_optional_paper_capabilities();
#if SCANNER_HAVE_CLI_APP_PAPER_STORAGE
void test_cli_custom_paper_persistence();
#endif
#if SCANNER_HAVE_MOCK
void test_cli_recipe_persistence_and_diagnostics();
#endif
#endif

#endif // SCANNER_TESTS_SRC_TEST_CASES_HPP
