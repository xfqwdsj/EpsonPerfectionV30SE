#include "scanner/core/sha256.hpp"
#include "scanner/core/detail/numeric.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace scanner::core {
namespace {

constexpr std::size_t kSha256StateWords = 8U;
constexpr std::size_t kSha256BlockWords = 64U;
constexpr std::size_t kSha256MessageWords = 16U;
constexpr std::size_t kSha256ScheduleLag7 = 7U;
constexpr std::size_t kSha256WordA = 0U;
constexpr std::size_t kSha256WordB = 1U;
constexpr std::size_t kSha256WordC = 2U;
constexpr std::size_t kSha256WordD = 3U;
constexpr std::size_t kSha256WordE = 4U;
constexpr std::size_t kSha256WordF = 5U;
constexpr std::size_t kSha256WordG = 6U;
constexpr std::size_t kSha256WordH = 7U;

constexpr std::array kRoundConstants{
  0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
  0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
  0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
  0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
  0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
  0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
  0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
  0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
};
constexpr std::array kInitialHash{
  0x6a09e667U,
  0xbb67ae85U,
  0x3c6ef372U,
  0xa54ff53aU,
  0x510e527fU,
  0x9b05688cU,
  0x1f83d9abU,
  0x5be0cd19U,
};
constexpr std::byte kSha256PaddingByte{0x80};
constexpr std::array kSha256LengthShifts{
  56U,
  48U,
  40U,
  32U,
  24U,
  16U,
  8U,
  0U,
};

[[nodiscard]] constexpr auto rotr(const std::uint32_t x, const unsigned n) noexcept -> std::uint32_t {
  return (x >> n) | (x << (detail::kBitsPerU32 - n));
}

void transform(std::array<std::uint32_t, kSha256StateWords>& hash,
               const std::span<const std::byte, kSha256BlockBytes> block) {
  std::array<std::uint32_t, kSha256BlockWords> w{};
  for (std::size_t i = 0; i < kSha256MessageWords; ++i) {
    const auto word_bytes =
      block.subspan(i * detail::kBytesPerU32, detail::kBytesPerU32).first<detail::kBytesPerU32>();
    w.at(i) = std::byteswap(detail::load_u32_le(word_bytes));
  }
  for (std::size_t i = kSha256MessageWords; i < kSha256BlockWords; ++i) {
    const auto s0 = rotr(w.at(i - 15), 7) ^ rotr(w.at(i - 15), 18) ^ (w.at(i - 15) >> 3);
    const auto s1 = rotr(w.at(i - 2), 17) ^ rotr(w.at(i - 2), 19) ^ (w.at(i - 2) >> 10);
    w.at(i) = w.at(i - kSha256MessageWords) + s0 + w.at(i - kSha256ScheduleLag7) + s1;
  }

  auto a = hash.at(kSha256WordA);
  auto b = hash.at(kSha256WordB);
  auto c = hash.at(kSha256WordC);
  auto d = hash.at(kSha256WordD);
  auto e = hash.at(kSha256WordE);
  auto f = hash.at(kSha256WordF);
  auto g = hash.at(kSha256WordG);
  auto h = hash.at(kSha256WordH);
  for (std::size_t i = 0; i < kSha256BlockWords; ++i) {
    const auto s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
    const auto ch = (e & f) ^ (~e & g);
    const auto temp1 = h + s1 + ch + kRoundConstants.at(i) + w.at(i);
    const auto s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
    const auto maj = (a & b) ^ (a & c) ^ (b & c);
    const auto temp2 = s0 + maj;
    h = g;
    g = f;
    f = e;
    e = d + temp1;
    d = c;
    c = b;
    b = a;
    a = temp1 + temp2;
  }
  hash.at(kSha256WordA) += a;
  hash.at(kSha256WordB) += b;
  hash.at(kSha256WordC) += c;
  hash.at(kSha256WordD) += d;
  hash.at(kSha256WordE) += e;
  hash.at(kSha256WordF) += f;
  hash.at(kSha256WordG) += g;
  hash.at(kSha256WordH) += h;
}

} // namespace

auto sha256(const std::span<const std::byte> data) -> std::array<std::uint8_t, kSha256DigestBytes> {
  auto hash = kInitialHash;
  std::array<std::byte, kSha256BlockBytes> block{};
  std::size_t offset = 0;
  while (data.size() - offset >= kSha256BlockBytes) {
    transform(hash, data.subspan(offset, kSha256BlockBytes).first<kSha256BlockBytes>());
    offset += kSha256BlockBytes;
  }
  const std::size_t remaining = data.size() - offset;
  std::ranges::copy(data.subspan(offset), block.begin());
  block.at(remaining) = kSha256PaddingByte;
  if (remaining >= kSha256BlockBytes - detail::kBytesPerU64) {
    transform(hash, block);
    block.fill(std::byte{0});
  }
  const auto bit_length = static_cast<std::uint64_t>(data.size()) * detail::kBitsPerByte;
  const auto length_byte = [bit_length](const unsigned shift) noexcept -> std::byte {
    return std::byte{static_cast<std::uint8_t>((bit_length >> shift) & detail::kByteMask)};
  };
  for (std::size_t i = 0; i < kSha256LengthShifts.size(); ++i) {
    block.at(kSha256BlockBytes - detail::kBytesPerU64 + i) = length_byte(kSha256LengthShifts.at(i));
  }
  transform(hash, block);

  std::array<std::uint8_t, kSha256DigestBytes> digest{};
  for (std::size_t word_index = 0; word_index < hash.size(); ++word_index) {
    const auto word = hash.at(word_index);
    const auto base = word_index * detail::kBytesPerU32;
    digest.at(base) = static_cast<std::uint8_t>((word >> (3U * detail::kBitsPerByte)) & detail::kByteMask);
    digest.at(base + 1U) =
      static_cast<std::uint8_t>((word >> (2U * detail::kBitsPerByte)) & detail::kByteMask);
    digest.at(base + 2U) = static_cast<std::uint8_t>((word >> detail::kBitsPerByte) & detail::kByteMask);
    digest.at(base + 3U) = static_cast<std::uint8_t>(word & detail::kByteMask);
  }
  return digest;
}

auto hex_encode(const std::span<const std::byte> data) -> std::string {
  static constexpr std::string_view kHex = "0123456789abcdef";
  std::string out;
  out.resize(data.size() * 2);
  auto output = out.begin();
  for (const auto byte : data) {
    const auto value = std::to_integer<std::uint8_t>(byte);
    *output++ = kHex.at(value >> 4);
    *output++ = kHex.at(value & detail::kLowNibbleMask);
  }
  return out;
}

auto sha256_hex(const std::span<const std::byte> data) -> std::string {
  const auto digest = sha256(data);
  const auto bytes = std::bit_cast<std::array<std::byte, kSha256DigestBytes>>(digest);
  const std::span view(bytes);
  return hex_encode(view);
}

} // namespace scanner::core
