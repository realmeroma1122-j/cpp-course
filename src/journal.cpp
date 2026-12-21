#include "lablog/journal.hpp"
#include <limits>

#include "lablog/checksum.hpp"
#include "lablog/error.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace lablog {

namespace {

constexpr std::uint8_t kMagic[4] = {'L', 'A', 'B', 'L'};

void append_u32_le(std::vector<std::byte> &out, std::uint32_t value) {
  out.push_back(static_cast<std::byte>(value & 0xFFu));
  out.push_back(static_cast<std::byte>((value >> 8) & 0xFFu));
  out.push_back(static_cast<std::byte>((value >> 16) & 0xFFu));
  out.push_back(static_cast<std::byte>((value >> 24) & 0xFFu));
}

std::uint32_t read_u32_le(const std::byte *data) noexcept {
  return static_cast<std::uint32_t>(std::to_integer<unsigned char>(data[0])) |
         (static_cast<std::uint32_t>(std::to_integer<unsigned char>(data[1]))
          << 8) |
         (static_cast<std::uint32_t>(std::to_integer<unsigned char>(data[2]))
          << 16) |
         (static_cast<std::uint32_t>(std::to_integer<unsigned char>(data[3]))
          << 24);
}

void write_all(int fd, std::span<const std::byte> data,
               const fault_injection *fault = nullptr) {
  std::size_t written = 0;
  std::size_t limit = data.size();
  if (fault && fault->fail_after_bytes && *fault->fail_after_bytes < limit) {
    limit = *fault->fail_after_bytes;
  }

  while (written < limit) {
    const ssize_t n = ::write(fd, data.data() + written, limit - written);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      throw io_error(
          "ошибка записи в файл: " + std::string(std::strerror(errno)), errno);
    }
    written += static_cast<std::size_t>(n);
  }

  if (fault && fault->fail_after_bytes &&
      *fault->fail_after_bytes < data.size()) {
    throw io_error("инъецированный обрыв записи", EIO);
  }
}

std::size_t pread_some(int fd, std::byte *buf, std::size_t count,
                       std::size_t offset) {
  std::size_t total = 0;
  while (total < count) {
    const ssize_t n = ::pread(fd, buf + total, count - total,
                              static_cast<off_t>(offset + total));
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      throw io_error(
          "ошибка чтения файла: " + std::string(std::strerror(errno)), errno);
    }
    if (n == 0) {
      break;
    }
    total += static_cast<std::size_t>(n);
  }
  return total;
}

bool decode_payload(std::span<const std::byte> payload, journal_record &out) {
  if (payload.empty()) {
    return false;
  }
  const auto op = std::to_integer<std::uint8_t>(payload[0]);
  std::size_t pos = 1;

  if (pos + 4 > payload.size()) {
    return false;
  }
  const std::uint32_t key_len = read_u32_le(payload.data() + pos);
  pos += 4;
  if (key_len > payload.size() - pos) {
    return false;
  }
  out.key.assign(reinterpret_cast<const char *>(payload.data() + pos), key_len);
  pos += key_len;

  if (op == kOpRecord) {
    if (pos + 4 > payload.size()) {
      return false;
    }
    const std::uint32_t val_len = read_u32_le(payload.data() + pos);
    pos += 4;
    if (val_len > payload.size() - pos) {
      return false;
    }
    out.value.assign(reinterpret_cast<const char *>(payload.data() + pos),
                     val_len);
    pos += val_len;
    if (pos != payload.size()) {
      return false;
    }
    out.op = kOpRecord;
    return true;
  }
  if (op == kOpErase) {
    if (pos != payload.size()) {
      return false;
    }
    out.op = kOpErase;
    out.value.clear();
    return true;
  }
  return false;
}

} // namespace

std::vector<std::byte> encode_header() {
  std::vector<std::byte> header;
  header.reserve(kHeaderSize);
  for (std::uint8_t b : kMagic) {
    header.push_back(static_cast<std::byte>(b));
  }
  append_u32_le(header, kFormatVersion);
  header.resize(kHeaderSize, std::byte{0});
  return header;
}

void validate_header(std::span<const std::byte> header) {
  if (header.size() < kHeaderSize) {
    throw corrupt_error("заголовок файла обрезан", 0);
  }
  for (std::size_t i = 0; i < 4; ++i) {
    if (std::to_integer<std::uint8_t>(header[i]) != kMagic[i]) {
      throw corrupt_error("неверная магия заголовка файла", i);
    }
  }
  const std::uint32_t version = read_u32_le(header.data() + 4);
  if (version != kFormatVersion) {
    throw unknown_version(version, 4);
  }
}

std::vector<std::byte> encode_record_payload(std::string_view key,
                                             std::string_view value) {
  constexpr auto limit = std::numeric_limits<std::uint32_t>::max();

  if (key.size() > limit - 9 || value.size() > limit - 9 - key.size())
    throw lablog::error("Превышен размер payload для u32");

  std::vector<std::byte> payload{static_cast<std::byte>(kOpRecord)};
  payload.reserve(1 + 4 + key.size() + 4 + value.size());
  append_u32_le(payload, static_cast<std::uint32_t>(key.size()));
  const auto key_bytes = std::as_bytes(std::span{key.data(), key.size()});
  payload.insert(payload.end(), key_bytes.begin(), key_bytes.end());
  append_u32_le(payload, static_cast<std::uint32_t>(value.size()));
  const auto val_bytes = std::as_bytes(std::span{value.data(), value.size()});
  payload.insert(payload.end(), val_bytes.begin(), val_bytes.end());
  return payload;
}

std::vector<std::byte> encode_erase_payload(std::string_view key) {
  constexpr auto limit = std::numeric_limits<std::uint32_t>::max();

  if (key.size() > limit - 5)
    throw lablog::error("Превышен размер payload для u32");

  std::vector<std::byte> payload{static_cast<std::byte>(kOpErase)};
  payload.reserve(1 + 4 + key.size());
  append_u32_le(payload, static_cast<std::uint32_t>(key.size()));
  const auto key_bytes = std::as_bytes(std::span{key.data(), key.size()});
  payload.insert(payload.end(), key_bytes.begin(), key_bytes.end());
  return payload;
}

std::size_t aligned_record_size(std::uint32_t payload_len) noexcept {
  const std::size_t raw = 8 + static_cast<std::size_t>(payload_len);
  const std::size_t rem = raw % 8;
  return rem == 0 ? raw : raw + (8 - rem);
}

std::vector<std::byte> frame_record(std::span<const std::byte> payload) {
  const auto payload_len = static_cast<std::uint32_t>(payload.size());
  const std::uint32_t crc = fletcher32(payload);
  const std::size_t total = aligned_record_size(payload_len);

  std::vector<std::byte> framed;
  framed.reserve(total);
  append_u32_le(framed, payload_len);
  append_u32_le(framed, crc);
  framed.insert(framed.end(), payload.begin(), payload.end());
  framed.resize(total, std::byte{0}); // R = 2: выравнивание нулями до 8 байт
  return framed;
}

unique_fd::~unique_fd() { reset(); }

unique_fd::unique_fd(unique_fd &&other) noexcept : fd_(other.fd_) {
  other.fd_ = -1;
}

unique_fd &unique_fd::operator=(unique_fd &&other) noexcept {
  if (this != &other) {
    reset();
    fd_ = other.fd_;
    other.fd_ = -1;
  }
  return *this;
}

void unique_fd::reset(int new_fd) noexcept {
  if (fd_ >= 0) {
    ::close(fd_);
  }
  fd_ = new_fd;
}

journal::journal(std::filesystem::path path) : path_(std::move(path)) {
  const int raw_fd = ::open(path_.c_str(), O_RDWR | O_CREAT, 0644);
  if (raw_fd < 0) {
    throw io_error("не удалось открыть журнал " + path_.string() + ": " +
                       std::strerror(errno),
                   errno);
  }
  fd_.reset(raw_fd);

  struct stat st{};
  if (::fstat(fd_.get(), &st) != 0) {
    throw io_error("fstat не удался: " + std::string(std::strerror(errno)),
                   errno);
  }
  size_ = static_cast<std::size_t>(st.st_size);

  if (size_ == 0) {
    const auto header = encode_header();
    write_all(fd_.get(), header);
    sync_file();
    size_ = kHeaderSize;
  } else {
    std::vector<std::byte> header(kHeaderSize);
    const std::size_t n = pread_some(fd_.get(), header.data(), kHeaderSize, 0);
    if (n < kHeaderSize) {
      throw corrupt_error("заголовок журнала обрезан", 0);
    }
    validate_header(header);
  }
}

void journal::sync_file() const {
  if (::fsync(fd_.get()) != 0) {
    throw io_error("fsync не удался: " + std::string(std::strerror(errno)),
                   errno);
  }
}

std::size_t journal::append_framed(std::span<const std::byte> framed,
                                   const fault_injection *fault) {
  const std::size_t offset = size_;
  if (::lseek(fd_.get(), static_cast<off_t>(offset), SEEK_SET) < 0) {
    throw io_error("lseek не удался: " + std::string(std::strerror(errno)),
                   errno);
  }

  try {
    write_all(fd_.get(), framed, fault);

    if (fault && fault->fail_on_fsync)
      throw io_error("сбой до fsync", EIO);

    sync_file();

    if (fault && fault->fail_after_fsync)
      throw io_error("сбой после fsync до подтверждения", EIO);

  } catch (const io_error &) {
    // Откат к последней подтверждённой границе.
    if (::ftruncate(fd_.get(), static_cast<off_t>(offset)) != 0)
      throw io_error("ошибка отката журнала", errno);

    sync_file();
    throw;
  }

  size_ += framed.size();
  return offset;
}

std::size_t journal::append_record(std::string_view key, std::string_view value,
                                   const fault_injection *fault) {
  const auto payload = encode_record_payload(key, value);
  const auto framed = frame_record(payload);
  return append_framed(framed, fault);
}

std::size_t journal::append_erase(std::string_view key,
                                  const fault_injection *fault) {
  const auto payload = encode_erase_payload(key);
  const auto framed = frame_record(payload);
  return append_framed(framed, fault);
}

std::vector<journal_record> journal::replay() {
  std::vector<journal_record> records;
  std::size_t offset = kHeaderSize;

  while (offset < size_) {
    if (offset + 8 > size_) {
      break; // обрыв заголовка записи в хвосте
    }
    std::byte meta[8];
    if (pread_some(fd_.get(), meta, 8, offset) != 8) {
      break;
    }
    const std::uint32_t payload_len = read_u32_le(meta);
    const std::uint32_t expected_crc = read_u32_le(meta + 4);
    const std::size_t total = aligned_record_size(payload_len);
    if (payload_len == 0 || total > size_ - offset) {
      break; // обрыв тела записи в хвосте
    }

    std::vector<std::byte> payload(payload_len);
    if (pread_some(fd_.get(), payload.data(), payload_len, offset + 8) !=
        payload_len) {
      break;
    }
    if (fletcher32(payload) != expected_crc) {
      break; // битая контрольная сумма — отбрасываем эту и последующие записи
    }

    journal_record rec;
    rec.offset = offset;
    if (!decode_payload(payload, rec)) {
      break;
    }
    records.push_back(std::move(rec));
    offset += total;
  }

  // Обрезаем невалидный хвост, чтобы следующие записи дописывались ровно.
  if (offset < size_) {
    if (::ftruncate(fd_.get(), static_cast<off_t>(offset)) != 0) {
      throw io_error(
          "ftruncate не удался: " + std::string(std::strerror(errno)), errno);
    }
    sync_file();
    size_ = offset;
  }
  return records;
}

journal_record journal::read_at(std::size_t offset) const {
  if (offset < kHeaderSize || offset + 8 > size_) {
    throw corrupt_error("смещение записи вне границ журнала", offset);
  }
  std::byte meta[8];
  if (pread_some(fd_.get(), meta, 8, offset) != 8) {
    throw corrupt_error("не удалось прочитать метаданные записи", offset);
  }
  const std::uint32_t payload_len = read_u32_le(meta);
  const std::uint32_t expected_crc = read_u32_le(meta + 4);
  const std::size_t total = aligned_record_size(payload_len);
  if (payload_len == 0 || total > size_ - offset) {
    throw corrupt_error("размер записи выходит за пределы журнала", offset);
  }
  std::vector<std::byte> payload(payload_len);
  if (pread_some(fd_.get(), payload.data(), payload_len, offset + 8) !=
      payload_len) {
    throw corrupt_error("не удалось прочитать payload записи", offset);
  }
  if (fletcher32(payload) != expected_crc) {
    throw corrupt_error("неверная контрольная сумма записи", offset);
  }
  journal_record rec;
  rec.offset = offset;
  if (!decode_payload(payload, rec)) {
    throw corrupt_error("повреждённый payload записи", offset);
  }
  return rec;
}

void journal::truncate_to_header() {
  if (::ftruncate(fd_.get(), static_cast<off_t>(kHeaderSize)) != 0) {
    throw io_error("ftruncate не удался: " + std::string(std::strerror(errno)),
                   errno);
  }
  sync_file();
  size_ = kHeaderSize;
}

} // namespace lablog
