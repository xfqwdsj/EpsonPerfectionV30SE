#ifndef SCANNER_TESTS_SRC_FAKE_LIBUSB_HPP
#define SCANNER_TESTS_SRC_FAKE_LIBUSB_HPP

#include <cstddef>
#include <cstdint>
#include <string>

namespace scanner_test::fake_libusb {

enum class ThrowMode : std::uint8_t {
  none,
  bad_alloc,
  runtime_error,
};

enum class ThrowPoint : std::uint8_t {
  none,
  init,
  get_device_list,
  get_device_descriptor,
  get_config_descriptor,
  open,
  get_string_descriptor,
  get_configuration,
  set_configuration,
  claim_interface,
};

struct DeviceSpec {
  std::uint16_t vendor_id{0x04B8};
  std::uint16_t product_id{0x0139};
  std::uint8_t bus_number{1};
  std::uint8_t address{2};
  std::uint8_t configuration_value{1};
  std::uint8_t interface_number{0};
  std::uint8_t bulk_in_endpoint{0x82};
  std::uint8_t bulk_out_endpoint{0x01};
  std::string product;
  std::string serial;
  bool has_bulk_endpoints{true};
};

struct Statistics {
  int context_init_count{0};
  int context_exit_count{0};
  int live_contexts{0};
  int invalid_context_exits{0};
  int device_list_alloc_count{0};
  int device_list_free_count{0};
  int live_device_lists{0};
  int invalid_device_list_frees{0};
  int wrong_unref_flags{0};
  int outstanding_device_refs{0};
  int open_count{0};
  int close_count{0};
  int live_handles{0};
  int invalid_handle_closes{0};
  int claim_count{0};
  int release_count{0};
  int live_claims{0};
  int release_without_claim{0};
  int close_with_live_claim{0};
  int config_alloc_count{0};
  int config_free_count{0};
  int live_configs{0};
  int invalid_config_frees{0};
  std::uint64_t event_counter{0};
  std::uint64_t last_list_free_event{0};
  std::uint64_t last_handle_close_event{0};
  std::uint64_t last_config_free_event{0};
  std::uint64_t last_context_exit_event{0};
  std::uint64_t last_claim_event{0};
  std::size_t allocation_count_at_claim{0};
  bool exit_with_live_list{false};
  bool exit_with_live_handle{false};
  bool exit_with_live_claim{false};
};

void reset();
void reset_runtime();
void add_device(DeviceSpec spec);

void set_init_result(int result) noexcept;
void set_device_list_result(int result) noexcept;
void set_get_config_descriptor_result(int result) noexcept;
void set_open_result(int result) noexcept;
void set_get_configuration_result(int result) noexcept;
void set_set_configuration_result(int result) noexcept;
void set_claim_interface_result(int result) noexcept;
void set_active_configuration(int configuration) noexcept;
void set_throw(ThrowPoint point, ThrowMode mode) noexcept;
void clear_throw() noexcept;
void clear_overrides() noexcept;

[[nodiscard]] auto statistics() noexcept -> const Statistics&;

} // namespace scanner_test::fake_libusb

#endif
