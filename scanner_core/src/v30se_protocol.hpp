#ifndef SCANNER_SCANNER_CORE_SRC_V30SE_PROTOCOL_HPP
#define SCANNER_SCANNER_CORE_SRC_V30SE_PROTOCOL_HPP

#include <array>
#include <cstddef>
#include <cstdint>

namespace scanner::core::detail {

// Frame-level bytes shared by the 8B native protocol, official traces, and mock transport.

inline constexpr std::uint8_t kEscPrefix = 0x1B;    // ESC/I command prefix
inline constexpr std::uint8_t kNativePrefix = 0x1E; // Native 8B command prefix
inline constexpr std::uint8_t kAckByte = 0x06;
inline constexpr std::uint8_t kErrorReplyByte = 0x15; // Error/NACK reply in the reference trace and mock
inline constexpr std::uint8_t kFirmwareBootByte = 0x80;

// ESC/I command codes (second byte after kEscPrefix).

inline constexpr std::uint8_t kEscStatus = 0x03;              // 1B 03: two-byte device status reply
inline constexpr std::uint8_t kEscFirmwareUploadBegin = 0x06; // 1B 06: start firmware upload
inline constexpr std::uint8_t kEscFirmwareUploadEnd = 0x16;   // 1B 16: finish firmware upload
inline constexpr std::uint8_t kEscCounterQuery = 0x25;        // 1B 25: counter-query handshake
inline constexpr std::uint8_t kEscSoftwareReset = 0x40;       // 1B 40: ESC @ software reset

// Native 8B command codes (second byte after kNativePrefix). Names describe the role verified in
// the official Windows interpreter trace and V30 SE exchanges; comments distinguish observable
// wire behavior from unnamed hardware register fields.

inline constexpr std::uint8_t kNativeVerticalConfig = 0x01;    // 1E 01: vertical-range/height payload
inline constexpr std::uint8_t kNativeReadinessQuery = 0x04;    // 1E 04: 0x02 while busy
inline constexpr std::uint8_t kNativeScanCheckpoint = 0x05;    // 1E 05: ACK-only scan checkpoint
inline constexpr std::uint8_t kNativeTimingConfig11 = 0x11;    // 1E 11: single-byte timing/config payload
inline constexpr std::uint8_t kNativeCancelScan = 0x18;        // 1E 18: scan cancel command
inline constexpr std::uint8_t kNativeTimingConfig21 = 0x21;    // 1E 21: 28-byte timing/config payload
inline constexpr std::uint8_t kNativeTimingConfig22 = 0x22;    // 1E 22: 12-byte timing/config payload
inline constexpr std::uint8_t kNativeWindowConfig = 0x41;      // 1E 41: 22-byte window/span config
inline constexpr std::uint8_t kNativeZeroConfig42 = 0x42;      // 1E 42: 18-byte zero payload
inline constexpr std::uint8_t kNativeScaleConfig43 = 0x43;     // 1E 43: fixed 12-byte scale payload
inline constexpr std::uint8_t kNativeReadinessRecovery = 0x45; // 1E 45: official 1E 04=0x03 recovery command
inline constexpr std::uint8_t kNativeTimingConfig46 = 0x46;    // 1E 46: 8-byte timing config
inline constexpr std::uint8_t kNativeReadChannel = 0x47; // 1E 47: geometry/calibration/image read channel
inline constexpr std::uint8_t kNativeReadChannelAlt =
  0x48;                                                 // 1E 48: alternate read channel in the reference mock
inline constexpr std::uint8_t kNativeDeviceInfo = 0x53; // 1E 53: 42-byte information block
inline constexpr std::uint8_t kNativeScanParameters = 0x57;   // 1E 57: 42-byte scan parameter block
inline constexpr std::uint8_t kNativeUploadTable = 0x84;      // 1E 84: calibration/LUT table upload
inline constexpr std::uint8_t kNativeCounterStatus = 0x86;    // 1E 86: four-byte counter in status mode
inline constexpr std::uint8_t kNativeQuery87 = 0x87;          // 1E 87: one-byte payload, ten-byte reply
inline constexpr std::uint8_t kNativeInitHandshake8E = 0x8E;  // 1E 8E: initialization handshake
inline constexpr std::uint8_t kNativeQuery92 = 0x92;          // 1E 92: twelve-byte query reply
inline constexpr std::uint8_t kNativeSessionControl93 = 0x93; // 1E 93: session control/close handshake
inline constexpr std::uint8_t kNativeQuery97 = 0x97;          // 1E 97: twelve-byte query reply
inline constexpr std::uint8_t kNativeZeroConfig99 = 0x99;     // 1E 99: four-byte zero payload
inline constexpr std::uint8_t kNativeQuery9B = 0x9B;          // 1E 9B: one-byte query reply
inline constexpr std::uint8_t kNativeQueryA1 = 0xA1;          // 1E A1: one-byte query reply
inline constexpr std::uint8_t kNativeControlA2 = 0xA2; // 1E A2: ACK followed by a one-byte control payload
inline constexpr std::uint8_t kNativeQuery4800 = 0xB0; // 1E B0: twenty-eight-byte query at 4800 DPI
inline constexpr std::uint8_t kNativeQueryFF = 0xFF;   // 1E FF: four-byte plus one-byte query reply

// Device identifiers for the primary V30 SE profile and the explicit reference profile.

// Shared payload and status conventions.

inline constexpr std::uint8_t kControlEnableByte = 0x01;     // Enable payload following 1E 93 or 1E A2.
inline constexpr std::uint8_t kControlDisableByte = 0x00;    // Close payload following 1E 93.
inline constexpr std::uint8_t kInfoToneTableSelector = 0x03; // info_block[29] selects the V30 SE tone table.
inline constexpr std::size_t kInfoToneTableSelectorOffset = 29;
inline constexpr std::size_t kInfoTailCalibrationOffset = 33; // Copied into final 1E 41 byte 16.
inline constexpr std::size_t kParamWidthOffset = 16;
inline constexpr std::size_t kParamColorOffset = 24;
inline constexpr std::size_t kParamDataFormatOffset = 25;
inline constexpr std::size_t kParamXDpiOffset = 0;
inline constexpr std::size_t kParamYDpiOffset = 4;
inline constexpr std::size_t kParamLeftOffset = 8;
inline constexpr std::size_t kParamTopOffset = 12;
inline constexpr std::size_t kParamHeightOffset = 20;
inline constexpr std::size_t kParamBlockLinesOffset = 28;
inline constexpr std::size_t kQuery87ReplyBytes = 10;
inline constexpr std::size_t kQuery92ReplyBytes = 12;
inline constexpr std::size_t kQuery97ReplyBytes = 12;
inline constexpr std::size_t kQuery4800ReplyBytes = 28;
inline constexpr std::size_t kVerticalRangePayloadBytes = 12;
inline constexpr std::size_t kCalibrationGroupMaxLines = 64;
inline constexpr std::uint32_t kNativeCoordinateBaseDpi = 2400;
inline constexpr std::size_t kWindowLineCountOffset = 4;
inline constexpr std::size_t kWindowModeOffset = 8;
inline constexpr std::size_t kWindowDeviceInfoTailOffset = 16;
inline constexpr std::size_t kWindowTransferLinesOffset = 18;
inline constexpr std::size_t kVerticalPayloadMarker6Offset = 6;
inline constexpr std::size_t kVerticalPayloadMarker8Offset = 8;
inline constexpr std::size_t kVerticalPayloadModeOffset = 10;
inline constexpr unsigned kTimingWordPairLowShift = 4;
inline constexpr unsigned kTimingWordPairHighShift = 12;
inline constexpr std::uint8_t kColorCodeRgb = 0x13;
inline constexpr std::uint8_t kColorCodeMonochrome = 0x00;
inline constexpr std::uint8_t kDataFormatBinary = 0x01;
inline constexpr std::uint8_t kDataFormat8Bit = 0x08;
inline constexpr std::uint8_t kDataFormat16Bit = 0x10;
// The official Windows interpreter splits large scan-plan table uploads (for example the 1E84
// zero table at wide high-DPI scans) into at most 0xFFF0-byte transfers; the device does not ACK
// a single larger transfer. The firmware upload path keeps its dedicated 65,536-byte body write.
inline constexpr std::uint32_t kUsbWriteChunkLimit = 65520;
inline constexpr std::uint32_t kUsbStreamLimit = 65535;
inline constexpr std::uint32_t kUsbStreamOverhead = 8;
inline constexpr std::uint8_t kStatusFirmwareLoadedMask = 0x10;
inline constexpr std::uint8_t kStatusBusyMask = 0x42;
inline constexpr std::uint8_t kStatusCounterModeMask = 0x07;
inline constexpr std::uint8_t kCounterStatusModeValue = 0x01;
inline constexpr std::uint8_t kReadinessBusy = 0x02;
inline constexpr std::uint8_t kReadinessUnexpected = 0x03;
inline constexpr std::uint8_t kReadinessRecoveryPayload = 0x10;
inline constexpr std::size_t kImageChunkTrailerBytes = 8;
inline constexpr std::size_t kImageStatusOffsetFromEnd = 4;
inline constexpr std::uint8_t kImageStatusErrorMask = 0xC0;
inline constexpr std::array<std::uint8_t, 3> kMaintenanceCounterKey{0x44, 0xF8, 0x37};
inline constexpr std::uint8_t kInitTokenPrefix = 0x0B;
inline constexpr std::size_t kInitTokenBytes = 6U;
inline constexpr std::size_t kCalibration1Lines = 16U;

// Vertical-range selector values and payload markers reconstructed from the official trace.

inline constexpr std::uint32_t kVerticalRangeFirstLimit = 0x82;
inline constexpr std::uint32_t kVerticalRangeSecondLimit = 0x402;
inline constexpr std::uint32_t kVerticalRangeBase = 0x80;
inline constexpr std::uint32_t kVerticalRangeMidBias = 0x80;
inline constexpr std::uint32_t kVerticalRangeHighBias = 0x200;
inline constexpr std::uint8_t kVerticalRangeMidMarker = 0x3F;
inline constexpr std::uint8_t kVerticalRangeHighMarker = 0xFF;
inline constexpr std::uint8_t kVerticalRangeDefaultMode = 0x18;
inline constexpr std::uint8_t kVerticalRangeHighMode = 0x10;

} // namespace scanner::core::detail

#endif // SCANNER_SCANNER_CORE_SRC_V30SE_PROTOCOL_HPP
