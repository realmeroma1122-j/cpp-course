#pragma once

#include "lablog/journal.hpp"

#include <cstddef>
#include <deque>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lablog {

using label_t = std::string;
using value_t = std::string;

struct config {
  std::size_t ram_limit = 1024 * 1024; // лимит байт данных в ОЗУ (FIFO, M = 1)
  std::size_t compact_ops_threshold = 128; // T = 1: автоуплотнение >= 128 ops
  fault_injection *fault = nullptr;        // хук для краш-тестов (§6.3)
};

class logger {
public:
  class iterator {
  public:
    using value_type = std::pair<std::string, std::optional<std::string>>;
    using difference_type = std::ptrdiff_t;

    iterator() = default;
    value_type operator*() const;
    iterator &operator++();
    iterator operator++(int);
    bool operator==(const iterator &other) const noexcept;
    bool operator!=(const iterator &other) const noexcept;

  private:
    friend class logger;
    iterator(const logger *owner, std::vector<std::string> keys,
             std::size_t idx);

    const logger *owner_ = nullptr;
    std::vector<std::string> keys_;
    std::size_t idx_ = 0;
  };

  explicit logger(std::filesystem::path dir, config cfg = {});

  std::optional<value_t> record(label_t label, value_t value);
  std::optional<value_t> read(const label_t &label) const;
  std::optional<value_t> erase(const label_t &label);

  std::size_t size() const noexcept { return entries_.size(); }
  std::size_t journal_size() const noexcept { return journal_.size(); }
  std::size_t ops_in_journal() const noexcept { return ops_since_compact_; }

  // Для тестов вытеснения FIFO (M = 1): сколько меток сейчас в ОЗУ vs на диске.
  std::size_t ram_entries() const noexcept { return fifo_queue_.size(); }
  std::size_t ram_bytes_used() const noexcept { return ram_used_; }

  iterator begin() const;
  iterator end() const;

  // S = 0: диапазонный просмотр по префиксу строки (в отсортированном порядке).
  std::vector<std::pair<label_t, value_t>>
  by_prefix(std::string_view prefix) const;

  // Полный снимок состояния в summary.bin через temp -> fsync -> rename.
  void summary();

  // Уплотнение: снимает сводку и обрезает journal.bin до заголовка.
  void compact();

private:
  enum class storage_file : std::uint8_t { journal_bin, summary_bin };

  struct entry {
    std::optional<value_t> cached_value; // std::nullopt если вытеснено из ОЗУ
    storage_file source = storage_file::journal_bin;
    std::size_t offset = 0;
    std::size_t byte_size = 0; // key.size() + value.size()
    bool in_fifo = false;
  };

  void load_summary();
  void replay_journal();
  value_t read_from_disk(const entry &e) const;
  void put_in_ram(const std::string &key, entry &e, const value_t &value);
  void remove_from_ram(const std::string &key, entry &e);
  void evict_fifo_if_needed();
  void maybe_auto_compact();

  std::filesystem::path dir_;
  std::filesystem::path summary_path_;
  config cfg_;
  journal journal_;

  std::map<label_t, entry> entries_;
  std::deque<label_t> fifo_queue_;
  std::size_t ram_used_ = 0;
  std::size_t ops_since_compact_ = 0;
};

} // namespace lablog
