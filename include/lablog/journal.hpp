#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lablog {

inline constexpr std::size_t kHeaderSize = 16;
inline constexpr std::uint32_t kFormatVersion = 1;
inline constexpr std::uint8_t kOpRecord = 0x01;
inline constexpr std::uint8_t kOpErase = 0x02;

struct journal_record {
  std::uint8_t op = kOpRecord;
  std::string key;
  std::string value;
  std::size_t offset = 0; // смещение начала записи в файле
};

// Параметры инъекции отказа для детерминированных краш-тестов (§6.3).
struct fault_injection {
  std::optional<std::size_t> fail_after_bytes;
  bool fail_on_fsync = false;
  bool fail_after_fsync = false;
};

// Кодирование/декодирование заголовка и записей (общие утилиты для журнала и
// сводки).
std::vector<std::byte> encode_header();
void validate_header(std::span<const std::byte> header);

std::vector<std::byte> encode_record_payload(std::string_view key,
                                             std::string_view value);
std::vector<std::byte> encode_erase_payload(std::string_view key);
std::vector<std::byte> frame_record(std::span<const std::byte> payload);

std::size_t aligned_record_size(std::uint32_t payload_len) noexcept;

class unique_fd {
public:
  unique_fd() noexcept = default;
  explicit unique_fd(int fd) noexcept : fd_(fd) {}
  ~unique_fd();

  unique_fd(const unique_fd &) = delete;
  unique_fd &operator=(const unique_fd &) = delete;
  unique_fd(unique_fd &&other) noexcept;
  unique_fd &operator=(unique_fd &&other) noexcept;

  int get() const noexcept { return fd_; }
  bool valid() const noexcept { return fd_ >= 0; }
  void reset(int new_fd = -1) noexcept;

private:
  int fd_ = -1;
};

class journal {
public:
  explicit journal(std::filesystem::path path);

  // Дописывает запись в конец файла и делает fsync (F = 0).
  // Возвращает смещение начала новой записи в файле.
  std::size_t append_record(std::string_view key, std::string_view value,
                            const fault_injection *fault = nullptr);
  std::size_t append_erase(std::string_view key,
                           const fault_injection *fault = nullptr);

  // Последовательно читает все валидные записи после заголовка.
  // При обрыве хвоста или битой контрольной сумме останавливается на
  // последней валидной записи (обрезка хвоста до valid_end_offset).
  std::vector<journal_record> replay();

  // Читает одну запись по известному смещению (для вытесненных меток FIFO).
  journal_record read_at(std::size_t offset) const;

  // Обрезает журнал до 16-байтного заголовка и делает fsync.
  void truncate_to_header();

  std::size_t size() const noexcept { return size_; }
  const std::filesystem::path &path() const noexcept { return path_; }

private:
  std::size_t append_framed(std::span<const std::byte> framed,
                            const fault_injection *fault);
  void sync_file() const;

  std::filesystem::path path_;
  unique_fd fd_;
  std::size_t size_ = 0;
};

} // namespace lablog
