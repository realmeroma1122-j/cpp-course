#include "jilog/node.hpp"

#include <cmath>
#include <stdexcept>

namespace jilog {

namespace {

std::string format_syntax_error(position pos, const std::string& reason) {
  return "ЖИ-1: строка " + std::to_string(pos.line) + ", столбец " +
         std::to_string(pos.column) + ": " + reason;
}

const char* kind_name(node::kind k) {
  switch (k) {
  case node::kind::blank:
    return "пусто";
  case node::kind::flag:
    return "флаг";
  case node::kind::number:
    return "число";
  case node::kind::text:
    return "строка";
  case node::kind::list:
    return "список";
  case node::kind::table:
    return "таблица";
  }
  return "неизвестный";
}

} // namespace

syntax_error::syntax_error(position pos, const std::string& reason)
    : error(format_syntax_error(pos, reason), pos) {}

void node::table_type::set(std::string key, node value) {
  auto it = index.find(key);
  if (it != index.end()) {
    entries[it->second].second = std::move(value);
  } else {
    std::size_t pos = entries.size();
    index.emplace(key, pos);
    entries.emplace_back(std::move(key), std::move(value));
  }
}

bool node::table_type::contains(const std::string& key) const {
  return index.find(key) != index.end();
}

const node& node::table_type::at(const std::string& key) const {
  auto it = index.find(key);
  if (it == index.end()) {
    throw type_error("ключ отсутствует в таблице: " + key);
  }
  return entries[it->second].second;
}

node& node::table_type::at(const std::string& key) {
  auto it = index.find(key);
  if (it == index.end()) {
    throw type_error("ключ отсутствует в таблице: " + key);
  }
  return entries[it->second].second;
}

bool node::table_type::operator==(const table_type& other) const {
  // Порядок вставки важен по контракту C6.
  return entries == other.entries;
}

node::kind node::get_kind() const noexcept {
  return static_cast<kind>(data_.index());
}

bool node::as_flag() const {
  if (const auto* val = std::get_if<bool>(&data_)) {
    return *val;
  }
  throw type_error(std::string("ожидался флаг, получен тип: ") +
                   kind_name(get_kind()));
}

double node::as_number() const {
  if (const auto* val = std::get_if<double>(&data_)) {
    return *val;
  }
  throw type_error(std::string("ожидалось число, получен тип: ") +
                   kind_name(get_kind()));
}

const std::string& node::as_text() const {
  if (const auto* val = std::get_if<std::string>(&data_)) {
    return *val;
  }
  throw type_error(std::string("ожидалась строка, получен тип: ") +
                   kind_name(get_kind()));
}

const node::list_type& node::as_list() const {
  if (const auto* val = std::get_if<list_type>(&data_)) {
    return *val;
  }
  throw type_error(std::string("ожидался список, получен тип: ") +
                   kind_name(get_kind()));
}

node::list_type& node::as_list() {
  if (auto* val = std::get_if<list_type>(&data_)) {
    return *val;
  }
  throw type_error(std::string("ожидался список, получен тип: ") +
                   kind_name(get_kind()));
}

const node::table_type& node::as_table() const {
  if (const auto* val = std::get_if<table_type>(&data_)) {
    return *val;
  }
  throw type_error(std::string("ожидалась таблица, получен тип: ") +
                   kind_name(get_kind()));
}

node::table_type& node::as_table() {
  if (auto* val = std::get_if<table_type>(&data_)) {
    return *val;
  }
  throw type_error(std::string("ожидалась таблица, получен тип: ") +
                   kind_name(get_kind()));
}

const node& node::operator[](std::size_t idx) const {
  const auto& list = as_list();
  if (idx >= list.size()) {
    throw type_error("индекс вне диапазона списка");
  }
  return list[idx];
}

node& node::operator[](std::size_t idx) {
  auto& list = as_list();
  if (idx >= list.size()) {
    throw type_error("индекс вне диапазона списка");
  }
  return list[idx];
}

const node& node::operator[](const std::string& key) const {
  return as_table().at(key);
}

void node::push_back(node value) {
  as_list().push_back(std::move(value));
}

void node::insert_or_assign(std::string key, node value) {
  as_table().set(std::move(key), std::move(value));
}

bool node::contains(const std::string& key) const {
  return as_table().contains(key);
}

std::size_t node::size() const {
  if (is_list()) {
    return as_list().size();
  }
  if (is_table()) {
    return as_table().size();
  }
  throw type_error(std::string("size() недоступен для типа: ") +
                   kind_name(get_kind()));
}

bool node::operator==(const node& other) const {
  if (get_kind() != other.get_kind()) {
    return false;
  }
  switch (get_kind()) {
  case kind::blank:
    return true;
  case kind::flag:
    return as_flag() == other.as_flag();
  case kind::number: {
    double a = as_number();
    double b = other.as_number();
    if (a == 0.0 && b == 0.0) {
      return std::signbit(a) == std::signbit(b);
    }
    return a == b;
  }
  case kind::text:
    return as_text() == other.as_text();
  case kind::list:
    return as_list() == other.as_list();
  case kind::table:
    return as_table() == other.as_table();
  }
  return false;
}

} // namespace jilog
