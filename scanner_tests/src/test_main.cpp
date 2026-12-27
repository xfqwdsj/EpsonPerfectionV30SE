#include "test_cases.hpp"
#include "test_support.hpp"

#include "scanner/transport/mock_c_api.h"

#include <cstdio>
#include <exception>
#include <print>

auto main(const int argc, char* const* argv) -> int {
  try {
#if SCANNER_HAVE_CLI_COMMON
    if (const int fixture_result = run_paper_fixture_command(argc, argv); fixture_result >= 0) {
      return fixture_result;
    }
#else
    (void)argc;
    (void)argv;
#endif
    test_transport_registry_contract();
    (void)scanner_mock_install_transport_backend();
    test_little_endian_decoders();
    test_boundary_arithmetic_helpers();
    test_background_tile_refinement_contract();
    test_sha256_and_firmware();
    test_scan_options_and_plan();
    test_windows_official_plan_details();
    test_v30se_real_info_block_plan();
    test_mock_end_to_end();
    test_v30se_info_mock_wiring();
    test_image_pixel_transforms();
    test_image_encoding_and_layout();
    test_image_calibration_layout();
    test_image_enhancements();
    test_image_background_normalization();
    test_image_geometry();
    test_gpu_image_pipeline();
    test_gpu_image_large_dispatch();
    test_c_api_image_processing();
    test_c_api();
    test_c_api_diagnostics();
#if SCANNER_HAVE_CLI_COMMON
    test_cli_custom_paper_persistence();
#if SCANNER_HAVE_MOCK
    test_cli_recipe_persistence_and_diagnostics();
#endif
#endif

    if (scanner_test::test_counters().failures == 0) {
      std::println("scanner_tests: all {} checks passed", scanner_test::test_counters().checks);
      return 0;
    }
    std::println(stderr,
                 "scanner_tests: {} of {} checks failed",
                 scanner_test::test_counters().failures,
                 scanner_test::test_counters().checks);
    return 1;
  } catch (const std::exception& error) {
    return scanner_test::report_fatal("scanner_tests: fatal exception", error.what());
  } catch (...) {
    return scanner_test::report_fatal("scanner_tests", "fatal unknown exception");
  }
}
