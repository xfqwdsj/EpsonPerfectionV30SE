#ifndef SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_SHA256_HPP
#define SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_SHA256_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace scanner::core {

inline constexpr std::size_t kSha256DigestBytes = 32U;
inline constexpr std::size_t kSha256BlockBytes = 64U;

/**
 * @brief Computes the SHA-256 digest of a byte buffer.
 * @param data Input bytes.
 * @return 32-byte digest.
 */
[[nodiscard]] auto sha256(std::span<const std::byte> data) -> std::array<std::uint8_t, kSha256DigestBytes>;

/**
 * @brief Computes a lowercase hexadecimal SHA-256 digest.
 * @param data Input bytes.
 * @return 64-character lowercase digest.
 */
[[nodiscard]] auto sha256_hex(std::span<const std::byte> data) -> std::string;

/**
 * @brief Encodes arbitrary bytes as a lowercase hexadecimal string.
 * @param data Input bytes.
 * @return Lowercase hexadecimal string.
 */
[[nodiscard]] auto hex_encode(std::span<const std::byte> data) -> std::string;

} // namespace scanner::core

#endif // SCANNER_SCANNER_CORE_INCLUDE_SCANNER_CORE_SHA256_HPP
