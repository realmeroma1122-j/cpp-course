#include "lablog/logger.hpp"

#include "lablog/checksum.hpp"
#include "lablog/error.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace lablog {

namespace {

void sync_dir(const std::filesystem::path &dir) {
  const int dfd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY);
  if (dfd < 0) {
    throw io_error("не удалось открыть каталог для fsync: " +
                       std::string(std::strerror(errno)),
                   errno);
  }
  unique_fd guard(dfd);
  if (::fsync(guard.get()) != 0) {
    throw io_error("fsync каталога не удался: " +
                       std::string(std::strerror(errno)),
                   errno);
  }
}

void write_all_raw(int fd, std::span<const std::byte> data) {
  std::size_t written = 0;
  while (written < data.size()) {
    const ssize_t n = ::write(fd, data.data() + written, data.size() - written);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      throw io_error("ошибка записи в summary: " +
                         std::string(std::strerror(errno)),
                     errno);
    }
    written += static_cast<std::size_t>(n);
  }
}

journal_record read_record_from_file(const std::filesystem::path &path,
                                     std::size_t offset) {
  // Используем временное открытие без модификации файла.
  const int raw_fd = ::open(path.c_str(), O_RDONLY);
  if (raw_fd < 0) {
    throw io_error("не удалось открыть файл для чтения: " + path.string() +
                       ": " + std::strerror(errno),
                   errno);
  }
  unique_fd fd(raw_fd);

  auto pread_exact = [&](std::byte *buf, std::size_t count, std::size_t off) {
    std::size_t total = 0;
    while (total < count) {
      const ssize_t n = ::pread(fd.get(), buf + total, count - total,
                                static_cast<off_t>(off + total));
      if (n < 0) {
        if (errno == EINTR) {
          continue;
        }
        throw io_error("ошибка pread: " + std::string(std::strerror(errno)),
                       errno);
      }
      if (n == 0) {
        throw corrupt_error("неожиданный конец файла при чтении записи", off);
      }
      total += static_cast<std::size_t>(n);
    }
  };

  std::byte meta[8];
  pread_exact(meta, 8, offset);
  const auto payload_len =
      static_cast<std::uint32_t>(std::to_integer<unsigned char>(meta[0])) |
      (static_cast<std::uint32_t>(std::to_integer<unsigned char>(meta[1]))
       << 8) |
      (static_cast<std::uint32_t>(std::to_integer<unsigned char>(meta[2]))
       << 16) |
      (static_cast<std::uint32_t>(std::to_integer<unsigned char>(meta[3]))
       << 24);
  const auto expected_crc =
      static_cast<std::uint32_t>(std::to_integer<unsigned char>(meta[4])) |
      (static_cast<std::uint32_t>(std::to_integer<unsigned char>(meta[5]))
       << 8) |
      (static_cast<std::uint32_t>(std::to_integer<unsigned char>(meta[6]))
       << 16) |
      (static_cast<std::uint32_t>(std::to_integer<unsigned char>(meta[7]))
       << 24);

  std::vector<std::byte> payload(payload_len);
  pread_exact(payload.data(), payload_len, offset + 8);
  if (fletcher32(payload) != expected_crc) {
    throw corrupt_error("неверная контрольная сумма в summary.bin", offset);
  }

  auto read_u32 = [](const std::byte *p) -> std::uint32_t {
    return static_cast<std::uint32_t>(std::to_integer<unsigned char>(p[0])) |
           (static_cast<std::uint32_t>(std::to_integer<unsigned char>(p[1]))
            << 8) |
           (static_cast<std::uint32_t>(std::to_integer<unsigned char>(p[2]))
            << 16) |
           (static_cast<std::uint32_t>(std::to_integer<unsigned char>(p[3]))
            << 24);
  };

  if (payload.empty() ||
      std::to_integer<std::uint8_t>(payload[0]) != kOpRecord) {
    throw corrupt_error("ожидалась запись record в summary.bin", offset);
  }
  std::size_t pos = 1;
  if (pos + 4 > payload.size()) {
    throw corrupt_error("обрезана длина ключа в summary.bin", offset);
  }
  const std::uint32_t klen = read_u32(payload.data() + pos);
  pos += 4;
  if (klen > payload.size() - pos) {
    throw corrupt_error("обрезан ключ в summary.bin", offset);
  }
  journal_record rec;
  rec.op = kOpRecord;
  rec.offset = offset;
  rec.key.assign(reinterpret_cast<const char *>(payload.data() + pos), klen);
  pos += klen;

  if (pos + 4 > payload.size()) {
    throw corrupt_error("обрезана длина значения в summary.bin", offset);
  }
  const std::uint32_t vlen = read_u32(payload.data() + pos);
  pos += 4;
  if (vlen > payload.size() - pos || pos + vlen != payload.size()) {
    throw corrupt_error("обрезано значение в summary.bin", offset);
  }
  rec.value.assign(reinterpret_cast<const char *>(payload.data() + pos), vlen);
  return rec;
}

} // namespace

logger::iterator::iterator(const logger *owner, std::vector<std::string> keys,
                           std::size_t idx)
    : owner_(owner), keys_(std::move(keys)), idx_(idx) {}

logger::iterator::value_type logger::iterator::operator*() const {
  const std::string &key = keys_.at(idx_);
  return {key, owner_->read(key)};
}

logger::iterator &logger::iterator::operator++() {
  ++idx_;
  return *this;
}

logger::iterator logger::iterator::operator++(int) {
  iterator tmp = *this;
  ++(*this);
  return tmp;
}

bool logger::iterator::operator==(const iterator &other) const noexcept {
  return owner_ == other.owner_ && idx_ == other.idx_;
}

bool logger::iterator::operator!=(const iterator &other) const noexcept {
  return !(*this == other);
}

logger::logger(std::filesystem::path dir, config cfg)
    : dir_(std::move(dir)), summary_path_(dir_ / "summary.bin"), cfg_(cfg),
      journal_([&]() {
        std::error_code ec;
        std::filesystem::create_directories(dir_, ec);
        if (ec) {
          throw io_error("не удалось создать каталог " + dir_.string() + ": " +
                             ec.message(),
                         ec.value());
        }
        return dir_ / "journal.bin";
      }()) {
  load_summary();
  replay_journal();
}

void logger::load_summary() {
  if (!std::filesystem::exists(summary_path_)) {
    return;
  }
  journal sum(summary_path_);
  auto recs = sum.replay();
  for (auto &rec : recs) {
    if (rec.op != kOpRecord) {
      continue;
    }
    entry e;
    e.source = storage_file::summary_bin;
    e.offset = rec.offset;
    e.byte_size = rec.key.size() + rec.value.size();
    auto [it, inserted] = entries_.insert_or_assign(rec.key, std::move(e));
    (void)inserted;
    put_in_ram(it->first, it->second, rec.value);
  }
}

void logger::replay_journal() {
  auto recs = journal_.replay();
  ops_since_compact_ = recs.size();
  for (auto &rec : recs) {
    if (rec.op == kOpRecord) {
      auto it = entries_.find(rec.key);
      if (it == entries_.end()) {
        entry e;
        e.source = storage_file::journal_bin;
        e.offset = rec.offset;
        e.byte_size = rec.key.size() + rec.value.size();
        auto [nit, ok] = entries_.emplace(rec.key, std::move(e));
        (void)ok;
        put_in_ram(nit->first, nit->second, rec.value);
      } else {
        remove_from_ram(it->first, it->second);
        it->second.source = storage_file::journal_bin;
        it->second.offset = rec.offset;
        it->second.byte_size = rec.key.size() + rec.value.size();
        put_in_ram(it->first, it->second, rec.value);
      }
    } else if (rec.op == kOpErase) {
      auto it = entries_.find(rec.key);
      if (it != entries_.end()) {
        remove_from_ram(it->first, it->second);
        entries_.erase(it);
      }
    }
  }
}

value_t logger::read_from_disk(const entry &e) const {
  if (e.source == storage_file::journal_bin) {
    return journal_.read_at(e.offset).value;
  }
  return read_record_from_file(summary_path_, e.offset).value;
}

void logger::remove_from_ram(const std::string &key, entry &e) {
  if (!e.in_fifo) {
    return;
  }
  ram_used_ -= e.byte_size;
  e.cached_value.reset();
  e.in_fifo = false;
  auto it = std::find(fifo_queue_.begin(), fifo_queue_.end(), key);
  if (it != fifo_queue_.end()) {
    fifo_queue_.erase(it);
  }
}

void logger::put_in_ram(const std::string &key, entry &e,
                        const value_t &value) {
  if (e.in_fifo) {
    remove_from_ram(key, e);
  }
  e.byte_size = key.size() + value.size();
  e.cached_value = value;
  e.in_fifo = true;
  fifo_queue_.push_back(key);
  ram_used_ += e.byte_size;
  evict_fifo_if_needed();
}

void logger::evict_fifo_if_needed() {
  // M = 1: FIFO — вытесняем самые старые записи, пока превышаем ram_limit.
  while (ram_used_ > cfg_.ram_limit && !fifo_queue_.empty()) {
    const std::string oldest_key = std::move(fifo_queue_.front());
    fifo_queue_.pop_front();
    auto it = entries_.find(oldest_key);
    if (it != entries_.end() && it->second.in_fifo) {
      ram_used_ -= it->second.byte_size;
      it->second.cached_value.reset();
      it->second.in_fifo = false;
    }
  }
}

std::optional<value_t> logger::record(label_t label, value_t value) {
  std::optional<value_t> prev = read(label);

  // C1: сначала запись в журнал (+ fsync при F = 0), затем изменение памяти.
  const std::size_t off = journal_.append_record(label, value, cfg_.fault);

  auto it = entries_.find(label);
  if (it == entries_.end()) {
    entry e;
    e.source = storage_file::journal_bin;
    e.offset = off;
    e.byte_size = label.size() + value.size();
    auto [nit, ok] = entries_.emplace(std::move(label), std::move(e));
    (void)ok;
    put_in_ram(nit->first, nit->second, value);
  } else {
    remove_from_ram(it->first, it->second);
    it->second.source = storage_file::journal_bin;
    it->second.offset = off;
    put_in_ram(it->first, it->second, value);
  }

  ++ops_since_compact_;
  maybe_auto_compact();
  return prev;
}

std::optional<value_t> logger::read(const label_t &label) const {
  auto it = entries_.find(label);
  if (it == entries_.end()) {
    return std::nullopt;
  }
  if (it->second.cached_value.has_value()) {
    return it->second.cached_value;
  }
  // C7: вытесненная из ОЗУ метка читается с диска.
  return read_from_disk(it->second);
}

std::optional<value_t> logger::erase(const label_t &label) {
  std::optional<value_t> prev = read(label);
  if (!prev.has_value()) {
    return std::nullopt;
  }

  // C1 + C2: сначала tombstone в журнал, потом удаление из памяти.
  journal_.append_erase(label, cfg_.fault);

  auto it = entries_.find(label);
  if (it != entries_.end()) {
    remove_from_ram(it->first, it->second);
    entries_.erase(it);
  }

  ++ops_since_compact_;
  maybe_auto_compact();
  return prev;
}

logger::iterator logger::begin() const {
  std::vector<std::string> keys;
  keys.reserve(entries_.size());
  for (const auto &[k, _] : entries_) {
    keys.push_back(k); // C6: std::map уже отсортирован лексикографически
  }
  return iterator(this, std::move(keys), 0);
}

logger::iterator logger::end() const {
  return iterator(this, {}, entries_.size());
}

std::vector<std::pair<label_t, value_t>>
logger::by_prefix(std::string_view prefix) const {
  std::vector<std::pair<label_t, value_t>> result;
  for (auto it = entries_.lower_bound(std::string(prefix));
       it != entries_.end(); ++it) {
    if (!it->first.starts_with(prefix)) {
      break;
    }
    value_t v = it->second.cached_value.has_value()
                    ? *it->second.cached_value
                    : read_from_disk(it->second);
    result.emplace_back(it->first, std::move(v));
  }
  return result;
}

void logger::summary() {
  const std::filesystem::path tmp_path = dir_ / "summary.bin.tmp";
  const int raw_fd =
      ::open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (raw_fd < 0) {
    throw io_error("не удалось создать временный файл summary: " +
                       std::string(std::strerror(errno)),
                   errno);
  }
  unique_fd tmp_fd(raw_fd);

  const auto header = encode_header();
  write_all_raw(tmp_fd.get(), header);

  std::size_t current_offset = kHeaderSize;
  std::map<label_t, std::size_t> new_offsets;

  for (const auto &[k, e] : entries_) {
    value_t v =
        e.cached_value.has_value() ? *e.cached_value : read_from_disk(e);
    const auto payload = encode_record_payload(k, v);
    const auto framed = frame_record(payload);
    write_all_raw(tmp_fd.get(), framed);
    new_offsets[k] = current_offset;
    current_offset += framed.size();
  }

  if (::fsync(tmp_fd.get()) != 0) {
    throw io_error("fsync временного summary не удался: " +
                       std::string(std::strerror(errno)),
                   errno);
  }
  tmp_fd.reset();

  if (::rename(tmp_path.c_str(), summary_path_.c_str()) != 0) {
    throw io_error("rename summary не удался: " +
                       std::string(std::strerror(errno)),
                   errno);
  }
  sync_dir(dir_);

  journal_.truncate_to_header();
  ops_since_compact_ = 0;

  for (auto &[k, e] : entries_) {
    e.source = storage_file::summary_bin;
    e.offset = new_offsets.at(k);
  }
}

void logger::compact() { summary(); }

void logger::maybe_auto_compact() {
  // T = 1: автоуплотнение при числе операций >= compact_ops_threshold (128).
  if (cfg_.compact_ops_threshold > 0 &&
      ops_since_compact_ >= cfg_.compact_ops_threshold) {
    compact();
  }
}

} // namespace lablog
