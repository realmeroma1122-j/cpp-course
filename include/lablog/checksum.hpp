#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace lablog {

// Fletcher-32 по 16-битным little-endian словам (нечётный последний байт
// дополняется 0x00). Выбор LE зафиксирован в README для совпадения с
// эталонными векторами спецификации.
std::uint32_t fletcher32(std::span<const std::byte> data) noexcept;

inline std::uint32_t fletcher32(std::string_view text) noexcept {
  return fletcher32(std::as_bytes(std::span{text.data(), text.size()}));
}

} // namespace lablog
