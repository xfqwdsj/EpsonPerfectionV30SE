#ifndef SCANNER_CORE_DETAIL_V30SE_CONSTANTS_HPP
#define SCANNER_CORE_DETAIL_V30SE_CONSTANTS_HPP

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>

namespace scanner::core::detail {

inline constexpr std::uint16_t kV30SeVendorId = 0x04B8U;
inline constexpr std::uint16_t kV30SeProductId = 0x0139U;
inline constexpr std::uint16_t kReferenceProductId = 0x0131U;
inline constexpr std::uint16_t kV30SeModelId = 0x008BU;
inline constexpr std::uint32_t kOpticalDpi = 4800U;
inline constexpr std::uint32_t kMaxXBase = 40800U;
inline constexpr std::uint32_t kMaxYBase = 56160U;
inline constexpr std::uint16_t kDpi100 = 100U;
inline constexpr std::uint16_t kDpi200 = 200U;
inline constexpr std::uint16_t kDpi300 = 300U;
inline constexpr std::uint16_t kDpi600 = 600U;
inline constexpr std::uint16_t kDpi1200 = 1200U;
inline constexpr std::uint16_t kDpi2400 = 2400U;
inline constexpr std::uint16_t kDpi4800 = 4800U;
inline constexpr std::array kSupportedDpis{
  kDpi100,
  kDpi200,
  kDpi300,
  kDpi600,
  kDpi1200,
  kDpi2400,
  kDpi4800,
};
inline constexpr std::uint8_t kMaxBlockLines = 255U;
inline constexpr std::uint32_t kMaxScanCoordinate = 0xFFFFU;
inline constexpr std::uint8_t kMockReadyStatus = 0x10U;
inline constexpr std::uint8_t kMockBusyStatus = 0x58U;
inline constexpr std::size_t kDeviceInfoBlockSize = 42U;
inline constexpr std::size_t kInfoBlockPrefixWords = 6U;
inline constexpr std::size_t kInfoBlockPrefixBytes = 24U;
inline constexpr std::size_t kDeviceInfoColorOffset = 24U;
inline constexpr std::size_t kDeviceInfoDataFormatOffset = 25U;
inline constexpr std::size_t kDeviceInfoCalibrationSelectorOffset = 26U;
inline constexpr std::size_t kDeviceInfoToneTableSelectorOffset = 29U;
inline constexpr std::size_t kDeviceInfoTailCalibrationOffset = 33U;
inline constexpr std::size_t kFirmwareBodyBytes = 65536U;
inline constexpr std::chrono::milliseconds kTransportOpenTimeout{5000};
inline constexpr std::chrono::milliseconds kDriverIoTimeout{30000};

} // namespace scanner::core::detail

#endif // SCANNER_CORE_DETAIL_V30SE_CONSTANTS_HPP
