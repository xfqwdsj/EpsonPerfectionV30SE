#include "scanner/core/image.hpp"
#include "scanner/scanner_diagnostics.h"
#include "test_cases.hpp"
#include "test_fixtures.hpp"
#include "test_support.hpp"

#include "scanner/core/firmware.hpp"
#include "scanner/core/image_pipeline.hpp"
#include "scanner/core/scan_options.hpp"
#include "scanner/core/sha256.hpp"
#include "scanner/core/types.hpp"
#include "scanner/core/v30se_driver.hpp"
#include "scanner/transport/mock_transport.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <source_location>
#include <string>
#include <utility>
#include <vector>

using namespace scanner_test;

using scanner::core::BitDepth;
using scanner::core::ColorMode;
using scanner::core::CounterQueryMode;
using scanner::core::DriverOptions;
using scanner::core::MockScannerOptions;
using scanner::core::MockTransport;
using scanner::core::PipelineOptions;
using scanner::core::PixelFormat;
using scanner::core::ScanOptions;
using scanner::core::V30SeDevice;

// End-to-end mock scan assertions share one device fixture.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_mock_end_to_end() {
  EXPECT_EQ(DriverOptions{}.io_timeout.count(), std::int64_t{30000});
  auto const transport = std::make_shared<MockTransport>();
  DriverOptions driver_options;
  V30SeDevice device(transport, driver_options);
  EXPECT_FALSE(device.is_open());
  EXPECT_ERROR(device.scan(ScanOptions{}), SCANNER_STATUS_INVALID_ARGUMENT);

  auto const opened = device.open();
  EXPECT_OK(opened);
  if (!opened) {
    return;
  }
  EXPECT_TRUE(device.is_open());
  EXPECT_ERROR(device.open(), SCANNER_STATUS_INVALID_ARGUMENT);
  const auto& caps = device.capabilities();
  EXPECT_EQ(caps.vendor_id, std::uint16_t{0x04B8});
  EXPECT_EQ(caps.product_id, std::uint16_t{0x0139});
  EXPECT_EQ(caps.model_id, std::uint16_t{0x8B});
  EXPECT_EQ(caps.optical_dpi, std::uint16_t{4800});
  EXPECT_EQ(caps.expected_firmware_sha256, std::string(scanner::core::kV30SeWindowsFirmwareSha256));
  EXPECT_TRUE(device.status().firmware_loaded);
  EXPECT_EQ(device.status().counter_query_mode, CounterQueryMode::ack_1b25);
  const auto open_writes = transport->writes();
  EXPECT_TRUE(open_writes.size() >= 2);
  if (open_writes.size() >= 2) {
    EXPECT_EQ(open_writes.at(0), (std::vector{make_byte(0x1B), make_byte(0x03)}));
    EXPECT_EQ(open_writes.at(1), (std::vector{make_byte(0x1E), make_byte(0x93)}));
  }
  bool saw_init_token = false;
  for (std::size_t i = 0; i + 1 < open_writes.size(); ++i) {
    if (open_writes.at(i) == std::vector{make_byte(0x1E), make_byte(0x8E)} &&
        open_writes.at(i + 1).size() == 6) {
      saw_init_token =
        get_u8(open_writes.at(i + 1).at(0)) == 0x0B && get_u8(open_writes.at(i + 1).at(1)) == 0x00;
      break;
    }
  }
  EXPECT_TRUE(saw_init_token);

  std::atomic progress_calls{0};
  std::uint32_t last_rows = 0;
  std::uint64_t last_bytes = 0;
  double last_fraction = 0.0;
  bool monotonic = true;
  ScanOptions defaults;
  defaults.bit_depth = BitDepth::sixteen;
  defaults.width = 64;
  defaults.height = 64;
  auto scan = device.scan(defaults, [&](const scanner::core::ScanProgress& progress) -> void {
    if (progress.rows_received < last_rows || progress.bytes_received < last_bytes) {
      monotonic = false;
    }
    ++progress_calls;
    last_rows = progress.rows_received;
    last_bytes = progress.bytes_received;
    last_fraction = progress.fraction;
  });
  EXPECT_OK(scan);
  if (!scan) {
    return;
  }
  EXPECT_OK(scan->validate());
  EXPECT_EQ(scan->width, 64U);
  EXPECT_EQ(scan->height, 64U);
  EXPECT_EQ(scan->format, PixelFormat::rgb16);
  EXPECT_EQ(scan->pixels.size(), std::size_t{64U} * 64U * 6U);
  EXPECT_EQ(progress_calls.load(), 64);
  EXPECT_EQ(last_rows, 64U);
  EXPECT_EQ(last_fraction, 1.0);
  EXPECT_TRUE(monotonic);
  EXPECT_TRUE(!device.calibration_trace().empty());
  EXPECT_EQ(device.status().maintenance_counter, 0x9E4U);
  const auto row0 = scan->row(0);
  const auto row1 = scan->row(1);
  const auto row22 = scan->row(22);
  EXPECT_EQ(read_le16(std::span(row0).subspan(0, 2)), std::uint16_t{64});
  EXPECT_EQ(read_le16(std::span(row0).subspan(2, 2)), std::uint16_t{4160});
  EXPECT_EQ(read_le16(std::span(row0).subspan(4, 2)), std::uint16_t{8256});
  EXPECT_EQ(read_le16(std::span(row1).subspan(0, 2)), std::uint16_t{1088});
  EXPECT_EQ(read_le16(std::span(row22).subspan(0, 2)), std::uint16_t{6208});

  ScanOptions gray8_options;
  gray8_options.mode = ColorMode::grayscale;
  gray8_options.bit_depth = BitDepth::eight;
  gray8_options.width = 8;
  gray8_options.height = 4;
  auto gray8 = device.scan(gray8_options);
  EXPECT_OK(gray8);
  if (gray8) {
    EXPECT_OK(gray8->validate());
    EXPECT_EQ(gray8->format, PixelFormat::gray8);
    EXPECT_EQ(gray8->pixels.size(), std::size_t{32});
    EXPECT_EQ(get_u8(test_at(gray8->row(0), 0)), std::uint8_t{64});
  }

  ScanOptions gray16_options;
  gray16_options.mode = ColorMode::grayscale;
  gray16_options.bit_depth = BitDepth::sixteen;
  gray16_options.width = 4;
  gray16_options.height = 2;
  auto gray16 = device.scan(gray16_options);
  EXPECT_OK(gray16);
  if (gray16) {
    EXPECT_EQ(gray16->format, PixelFormat::gray16);
    EXPECT_EQ(read_le16(std::span(gray16->row(0))), std::uint16_t{4160});
    EXPECT_EQ(read_le16(std::span(gray16->row(1))), std::uint16_t{5184});
  }

  ScanOptions binary_options;
  binary_options.mode = ColorMode::binary;
  binary_options.width = 16;
  binary_options.height = 4;
  auto binary = device.scan(binary_options);
  EXPECT_OK(binary);
  if (binary) {
    EXPECT_OK(binary->validate());
    EXPECT_EQ(binary->format, PixelFormat::gray8);
    EXPECT_EQ(binary->stride(), std::size_t{16});
    EXPECT_EQ(binary->pixels.size(), std::size_t{64});
    EXPECT_EQ(get_u8(test_at(binary->row(0), 0)), std::uint8_t{64});
    PipelineOptions binary_pipeline;
    binary_pipeline.output_color_mode = ColorMode::binary;
    auto packed = scanner::core::apply_image_pipeline(std::move(*binary), binary_pipeline);
    EXPECT_OK(packed);
    if (packed) {
      EXPECT_EQ(packed->format, PixelFormat::binary1);
      EXPECT_EQ(packed->stride(), std::size_t{2});
    }
  }

  ScanOptions unaligned_100_options;
  unaligned_100_options.x_dpi = 100;
  unaligned_100_options.y_dpi = 100;
  unaligned_100_options.bit_depth = BitDepth::sixteen;
  unaligned_100_options.width = 8;
  unaligned_100_options.height = 4;
  auto unaligned_100 = device.scan(unaligned_100_options);
  EXPECT_OK(unaligned_100);
  if (unaligned_100) {
    EXPECT_EQ(unaligned_100->format, PixelFormat::rgb16);
    EXPECT_EQ(read_le16(std::span(unaligned_100->row(0))), std::uint16_t{64});
  }

  auto const mode0_transport = std::make_shared<MockTransport>(MockScannerOptions{
    .status_byte2 = 0x01,
  });
  V30SeDevice mode0_device(mode0_transport);
  EXPECT_OK(mode0_device.open());
  if (mode0_device.is_open()) {
    EXPECT_EQ(mode0_device.status().counter_query_mode, CounterQueryMode::status_1e86);
    ScanOptions mode0_options;
    mode0_options.bit_depth = BitDepth::sixteen;
    mode0_options.width = 8;
    mode0_options.height = 4;
    EXPECT_OK(mode0_device.scan(mode0_options));
    EXPECT_EQ(mode0_device.status().maintenance_counter, 0x9E4U);
    bool saw_1e86 = false;
    for (const auto& write : mode0_transport->writes()) {
      if (write == std::vector{make_byte(0x1E), make_byte(0x86)}) {
        saw_1e86 = true;
        break;
      }
    }
    EXPECT_TRUE(saw_1e86);
  }

  auto const short_transport = std::make_shared<MockTransport>(MockScannerOptions{
    .max_read_chunk = 13,
  });
  V30SeDevice short_device(short_transport);
  EXPECT_OK(short_device.open());
  ScanOptions short_options;
  short_options.bit_depth = BitDepth::sixteen;
  short_options.width = 16;
  short_options.height = 8;
  auto short_scan = short_device.scan(short_options);
  EXPECT_OK(short_scan);
  if (short_scan) {
    EXPECT_EQ(read_le16(std::span(short_scan->row(0))), std::uint16_t{64});
    EXPECT_EQ(read_le16(std::span(short_scan->row(1))), std::uint16_t{1088});
  }

  auto const error_transport = std::make_shared<MockTransport>(MockScannerOptions{
    .inject_protocol_error = true,
  });
  V30SeDevice error_device(error_transport);
  EXPECT_OK(error_device.open());
  auto error_options = defaults;
  error_options.width = 8;
  error_options.height = 4;
  EXPECT_ERROR(error_device.scan(error_options), SCANNER_STATUS_PROTOCOL);

  auto const cancel_transport = std::make_shared<MockTransport>();
  V30SeDevice cancel_device(cancel_transport);
  EXPECT_OK(cancel_device.open());
  std::atomic cancel_now{false};
  auto cancel_options = defaults;
  auto const cancelled_scan = cancel_device.scan(
    cancel_options,
    [&](const scanner::core::ScanProgress& progress) -> void {
      if (progress.rows_received >= 1) {
        cancel_now.store(true);
      }
    },
    [&] -> bool { return cancel_now.load(); });
  EXPECT_ERROR(cancelled_scan, SCANNER_STATUS_CANCELLED);
  bool saw_cancel_command = false;
  const std::vector cancel_command{make_byte(0x1E), make_byte(0x18)};
  for (const auto& entry : cancel_transport->writes()) {
    if (entry == cancel_command) {
      saw_cancel_command = true;
      break;
    }
  }
  EXPECT_TRUE(saw_cancel_command);
  EXPECT_OK(cancel_device.cancel());
  ScanOptions after_cancel_options;
  after_cancel_options.bit_depth = BitDepth::sixteen;
  after_cancel_options.width = 8;
  after_cancel_options.height = 4;
  EXPECT_OK(cancel_device.scan(after_cancel_options));

  auto const upload_transport = std::make_shared<MockTransport>(MockScannerOptions{
    .firmware_loaded = false,
    .force_firmware_upload_once = true,
  });
  DriverOptions missing_firmware_options;
  V30SeDevice missing_firmware_device(upload_transport, missing_firmware_options);
  EXPECT_ERROR(missing_firmware_device.open(), SCANNER_STATUS_FIRMWARE_REQUIRED);

  std::vector<Byte> firmware = make_synthetic_firmware();
  TempFile const firmware_file("firmware.bin");
  if (!write_bytes(firmware_file.path, firmware)) {
    report_failure(std::source_location::current(), "write firmware for upload test");
    return;
  }
  const std::string firmware_hash = scanner::core::sha256_hex(firmware);

  auto const mismatch_transport = std::make_shared<MockTransport>(MockScannerOptions{
    .firmware_loaded = false,
  });
  DriverOptions mismatch_options;
  mismatch_options.firmware_path = firmware_file.path;
  V30SeDevice mismatch_device(mismatch_transport, mismatch_options);
  EXPECT_ERROR(mismatch_device.open(), SCANNER_STATUS_FIRMWARE_MISMATCH);

  auto const upload_ok_transport = std::make_shared<MockTransport>(MockScannerOptions{
    .firmware_loaded = false,
    .force_firmware_upload_once = true,
  });
  DriverOptions upload_options;
  upload_options.firmware_path = firmware_file.path;
  upload_options.firmware_policy.allow_unverified = true;
  upload_options.firmware_policy.expected_sha256 = firmware_hash;
  V30SeDevice upload_device(upload_ok_transport, upload_options);
  EXPECT_OK(upload_device.open());
  if (upload_device.is_open()) {
    EXPECT_TRUE(upload_device.status().firmware_loaded);
    const auto upload_writes = upload_ok_transport->writes();
    EXPECT_TRUE(upload_writes.size() >= 2);
    if (upload_writes.size() >= 2) {
      EXPECT_EQ(upload_writes.at(0), (std::vector{make_byte(0x1B), make_byte(0x03)}));
      EXPECT_EQ(upload_writes.at(1), (std::vector{make_byte(0x1B), make_byte(0x06)}));
    }
    bool saw_start = false;
    bool saw_size = false;
    bool saw_body = false;
    bool saw_checksum = false;
    bool saw_end = false;
    bool saw_boot = false;
    const auto expected_checksum = synthetic_checksum(firmware);
    for (const auto& entry : upload_ok_transport->writes()) {
      if (entry == std::vector{make_byte(0x1B), make_byte(0x06)}) {
        saw_start = true;
      }
      if (entry.size() == 4 && read_le32(std::span(entry)) == 0x10001U) {
        saw_size = true;
      }
      if (entry.size() == 65536 && std::equal(entry.begin(), entry.end(), firmware.begin() + 0x100)) {
        saw_body = true;
      }
      if (entry.size() == 1 && get_u8(entry.at(0)) == expected_checksum) {
        saw_checksum = true;
      }
      if (entry == std::vector{make_byte(0x1B), make_byte(0x16)}) {
        saw_end = true;
      }
      if (entry == std::vector{make_byte(0x80)}) {
        saw_boot = true;
      }
    }
    EXPECT_TRUE(saw_start);
    EXPECT_TRUE(saw_size);
    EXPECT_TRUE(saw_body);
    EXPECT_TRUE(saw_checksum);
    EXPECT_TRUE(saw_end);
    EXPECT_TRUE(saw_boot);
    ScanOptions upload_scan_options;
    upload_scan_options.bit_depth = BitDepth::sixteen;
    upload_scan_options.width = 8;
    upload_scan_options.height = 4;
    auto upload_scan = upload_device.scan(upload_scan_options);
    EXPECT_OK(upload_scan);
    if (upload_scan) {
      EXPECT_EQ(read_le16(std::span(upload_scan->row(0))), std::uint16_t{64});
    }
  }

  auto const reference_transport = std::make_shared<MockTransport>(MockScannerOptions{
    .product_id = 0x0131,
  });
  V30SeDevice rejected_reference(reference_transport);
  EXPECT_ERROR(rejected_reference.open(), SCANNER_STATUS_DEVICE_MISMATCH);

  DriverOptions reference_options;
  reference_options.allow_reference_hardware = true;
  V30SeDevice reference_device(reference_transport, reference_options);
  EXPECT_OK(reference_device.open());
  if (reference_device.is_open()) {
    EXPECT_EQ(reference_device.capabilities().product_id, std::uint16_t{0x0131});
    EXPECT_EQ(reference_device.capabilities().expected_firmware_sha256,
              std::string(scanner::core::kReferenceGtf720LinuxFirmwareSha256));
    ScanOptions reference_scan_options;
    reference_scan_options.width = 8;
    reference_scan_options.height = 4;
    EXPECT_OK(reference_device.scan(reference_scan_options));
  }

  const auto writes_before_close = transport->writes();
  EXPECT_OK(device.close());
  const auto writes_after_close = transport->writes();
  EXPECT_EQ(writes_after_close.size(), writes_before_close.size() + 2);
  if (writes_after_close.size() >= 2) {
    EXPECT_EQ(writes_after_close.at(writes_after_close.size() - 2),
              (std::vector{make_byte(0x1E), make_byte(0x93)}));
    EXPECT_EQ(writes_after_close.back(), std::vector{make_byte(0x00)});
  }
  EXPECT_OK(device.close());
  EXPECT_EQ(transport->writes().size(), writes_after_close.size());
  EXPECT_FALSE(device.is_open());
  EXPECT_OK(device.open());
  EXPECT_TRUE(device.is_open());
  EXPECT_OK(device.close());
}

// Mock wiring exercises initialization, calibration, and scan phases in order.
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void test_v30se_info_mock_wiring() {
  const auto info = real_v30se_info_block();
  ScanOptions small_options;
  small_options.x_dpi = 100;
  small_options.y_dpi = 100;
  small_options.width = 16;
  small_options.height = 8;
  small_options.mode = ColorMode::grayscale;
  small_options.bit_depth = BitDepth::eight;

  MockScannerOptions real_options;
  real_options.firmware_loaded = true;
  real_options.info_block.assign(info.begin(), info.end());
  auto const real_transport = std::make_shared<MockTransport>(real_options);
  V30SeDevice real_device(real_transport, DriverOptions{});
  const auto real_opened = real_device.open();
  EXPECT_OK(real_opened);
  if (real_opened) {
    auto small_image = real_device.scan(small_options);
    EXPECT_OK(small_image);
    if (small_image) {
      EXPECT_EQ(small_image->width, std::uint32_t{16});
      EXPECT_EQ(small_image->height, std::uint32_t{8});
    }
    const auto real_writes = real_transport->writes();
    bool saw_real_info_field = false;
    std::size_t tone_tables = 0;
    for (const auto& write : real_writes) {
      if (write.size() == 42 && get_u8(write.at(29)) == 0x03 && get_u8(write.at(33)) == 0x80) {
        saw_real_info_field = true;
      }
      if (write.size() == 8192 &&
          scanner::core::sha256_hex(write) ==
            std::string("76c7790739e2661f8794891d3d4158ed6419cc27271a0ab5a852787c0eaa5b47")) {
        ++tone_tables;
      }
    }
    EXPECT_TRUE(saw_real_info_field);
    EXPECT_EQ(tone_tables, std::size_t{3});
  }

  MockScannerOptions startup_busy_options;
  startup_busy_options.firmware_loaded = true;
  startup_busy_options.status_byte = 0x18;
  startup_busy_options.startup_busy_status_polls = 2;
  startup_busy_options.busy_status_byte = 0x58;
  auto const startup_busy_transport = std::make_shared<MockTransport>(startup_busy_options);
  V30SeDevice startup_busy_device(startup_busy_transport, DriverOptions{});
  EXPECT_OK(startup_busy_device.open());
  if (startup_busy_device.is_open()) {
    EXPECT_EQ(startup_busy_device.status().status_byte, std::uint8_t{0x18});
    const auto startup_writes = startup_busy_transport->writes();
    const std::vector status_command{make_byte(0x1B), make_byte(0x03)};
    std::size_t leading_status_polls = 0;
    while (leading_status_polls < startup_writes.size() &&
           startup_writes.at(leading_status_polls) == status_command) {
      ++leading_status_polls;
    }
    EXPECT_EQ(leading_status_polls, std::size_t{3});
    if (leading_status_polls < startup_writes.size()) {
      EXPECT_EQ(startup_writes.at(leading_status_polls), (std::vector{make_byte(0x1E), make_byte(0x93)}));
    }
  }

  MockScannerOptions busy_options;
  busy_options.firmware_loaded = true;
  busy_options.busy_status_polls = 2;
  auto const busy_transport = std::make_shared<MockTransport>(busy_options);
  V30SeDevice busy_device(busy_transport, DriverOptions{});
  EXPECT_OK(busy_device.open());
  if (busy_device.is_open()) {
    EXPECT_OK(busy_device.scan(small_options));
    const auto busy_writes = busy_transport->writes();
    const std::vector status_command{make_byte(0x1B), make_byte(0x03)};
    bool saw_three_status_polls = false;
    for (std::size_t i = 0; i + 2 < busy_writes.size(); ++i) {
      if (busy_writes.at(i) == status_command && busy_writes.at(i + 1) == status_command &&
          busy_writes.at(i + 2) == status_command) {
        saw_three_status_polls = true;
        break;
      }
    }
    EXPECT_TRUE(saw_three_status_polls);
  }

  MockScannerOptions busy_1e04_options;
  busy_1e04_options.firmware_loaded = true;
  busy_1e04_options.busy_1e04_polls = 2;
  auto const busy_1e04_transport = std::make_shared<MockTransport>(busy_1e04_options);
  V30SeDevice busy_1e04_device(busy_1e04_transport, DriverOptions{});
  EXPECT_OK(busy_1e04_device.open());
  if (busy_1e04_device.is_open()) {
    EXPECT_OK(busy_1e04_device.scan(small_options));
    const auto writes = busy_1e04_transport->writes();
    const std::vector ready_command{make_byte(0x1E), make_byte(0x04)};
    bool saw_three_ready_polls = false;
    for (std::size_t i = 0; i + 2 < writes.size(); ++i) {
      if (writes.at(i) == ready_command && writes.at(i + 1) == ready_command &&
          writes.at(i + 2) == ready_command) {
        saw_three_ready_polls = true;
        break;
      }
    }
    EXPECT_TRUE(saw_three_ready_polls);
  }

  MockScannerOptions unexpected_1e04_options;
  unexpected_1e04_options.firmware_loaded = true;
  unexpected_1e04_options.unexpected_1e04_polls = 1;
  auto const unexpected_1e04_transport = std::make_shared<MockTransport>(unexpected_1e04_options);
  V30SeDevice unexpected_1e04_device(unexpected_1e04_transport, DriverOptions{});
  EXPECT_OK(unexpected_1e04_device.open());
  if (unexpected_1e04_device.is_open()) {
    EXPECT_ERROR(unexpected_1e04_device.scan(small_options), SCANNER_STATUS_PROTOCOL);
    const auto writes = unexpected_1e04_transport->writes();
    const std::vector recovery_command{make_byte(0x1E), make_byte(0x45)};
    const std::vector recovery_payload{make_byte(0x10)};
    bool saw_recovery = false;
    for (std::size_t i = 0; i + 1 < writes.size(); ++i) {
      if (writes.at(i) == recovery_command && writes.at(i + 1) == recovery_payload) {
        saw_recovery = true;
        break;
      }
    }
    EXPECT_TRUE(saw_recovery);
    EXPECT_OK(unexpected_1e04_device.scan(small_options));
  }
}
