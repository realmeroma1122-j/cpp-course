#include "lablog/checksum.hpp"

namespace lablog {

std::uint32_t fletcher32(std::span<const std::byte> data) noexcept {
  std::uint32_t sum1 = 0;
  std::uint32_t sum2 = 0;

  std::size_t i = 0;
  while (i + 1 < data.size()) {
    const auto lo =
        static_cast<std::uint32_t>(std::to_integer<unsigned char>(data[i]));
    const auto hi =
        static_cast<std::uint32_t>(std::to_integer<unsigned char>(data[i + 1]));
    const std::uint32_t word = lo | (hi << 8);
    sum1 = (sum1 + word) % 65535u;
    sum2 = (sum2 + sum1) % 65535u;
    i += 2;
  }

  if (i < data.size()) {
    const auto lo =
        static_cast<std::uint32_t>(std::to_integer<unsigned char>(data[i]));
    sum1 = (sum1 + lo) % 65535u;
    sum2 = (sum2 + sum1) % 65535u;
  }

  return (sum2 << 16) | sum1;
}

} // namespace lablog
