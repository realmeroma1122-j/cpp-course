#pragma once

#include <cstddef>
#include <iosfwd>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace jilog {

struct position {
  std::size_t line = 1;
  std::size_t column = 1;

  bool operator==(const position &other) const = default;
};

class error : public std::runtime_error {
public:
  explicit error(const std::string &message, position pos = {0, 0})
      : std::runtime_error(message), pos_(pos) {}

  position pos() const noexcept { return pos_; }

private:
  position pos_;
};

class syntax_error : public error {
public:
  syntax_error(position pos, const std::string &reason);
};

class type_error : public error {
public:
  explicit type_error(const std::string &message) : error(message) {}
};

class node {
public:
  enum class kind { blank, flag, number, text, list, table };

  using list_type = std::vector<node>;
  using entry_type = std::pair<std::string, node>;

  struct table_type {
    std::vector<entry_type> entries;
    std::unordered_map<std::string, std::size_t> index;

    void set(std::string key, node value);
    bool contains(const std::string &key) const;
    const node &at(const std::string &key) const;
    node &at(const std::string &key);
    std::size_t size() const noexcept { return entries.size(); }
    bool empty() const noexcept { return entries.empty(); }

    bool operator==(const table_type &other) const;
  };

  node() noexcept : data_(std::monostate{}) {}
  node(std::nullptr_t) noexcept : data_(std::monostate{}) {}
  node(bool value) noexcept : data_(value) {}
  node(double value) noexcept : data_(value) {}
  node(int value) noexcept : data_(static_cast<double>(value)) {}
  node(std::string value) noexcept : data_(std::move(value)) {}
  node(const char *value) : data_(std::string(value)) {}
  node(list_type value) noexcept : data_(std::move(value)) {}
  node(table_type value) noexcept : data_(std::move(value)) {}

  node(const node &) = default;
  node &operator=(const node &) = default;

  node(node &&other) noexcept : data_(std::move(other.data_)) {
    other.data_ = std::monostate{};
  }
  node &operator=(node &&other) noexcept {
    if (this != &other) {
      data_ = std::move(other.data_);
      other.data_ = std::monostate{};
    }
    return *this;
  }

  ~node() = default;

  static node make_list(list_type items = {}) { return node(std::move(items)); }
  static node make_table() { return node(table_type{}); }

  kind get_kind() const noexcept;

  bool is_blank() const noexcept { return get_kind() == kind::blank; }
  bool is_flag() const noexcept { return get_kind() == kind::flag; }
  bool is_number() const noexcept { return get_kind() == kind::number; }
  bool is_text() const noexcept { return get_kind() == kind::text; }
  bool is_list() const noexcept { return get_kind() == kind::list; }
  bool is_table() const noexcept { return get_kind() == kind::table; }

  bool as_flag() const;
  double as_number() const;
  const std::string &as_text() const;
  const list_type &as_list() const;
  list_type &as_list();
  const table_type &as_table() const;
  table_type &as_table();

  const node &operator[](std::size_t idx) const;
  node &operator[](std::size_t idx);
  const node &operator[](const std::string &key) const;

  void push_back(node value);
  void insert_or_assign(std::string key, node value);
  bool contains(const std::string &key) const;
  std::size_t size() const;

  bool operator==(const node &other) const;

private:
  using storage_type = std::variant<std::monostate, bool, double, std::string,
                                    list_type, table_type>;
  storage_type data_;
};

std::ostream &operator<<(std::ostream &os, const node &n);

} // namespace jilog
