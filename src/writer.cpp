#include "jilog/writer.hpp"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <sstream>

namespace jilog {

namespace {

constexpr double kMaxExactInt = 9007199254740992.0; // 2^53

void write_escaped_string(std::ostream &out, const std::string &s) {
  out << '"';
  for (unsigned char ch : s) {
    switch (ch) {
    case '"':
      out << "\\\"";
      break;
    case '\\':
      out << "\\\\";
      break;
    case '\b':
      out << "\\b";
      break;
    case '\f':
      out << "\\f";
      break;
    case '\n':
      out << "\\n";
      break;
    case '\r':
      out << "\\r";
      break;
    case '\t':
      out << "\\t";
      break;
    default:
      if (ch < 0x20) {
        static constexpr char kHex[] = "0123456789abcdef";
        out << "\\u00" << kHex[(ch >> 4) & 0xF] << kHex[ch & 0xF];
      } else {
        // D = 0: UTF-8 байты >= 0x80 выводятся как есть.
        out << static_cast<char>(ch);
      }
      break;
    }
  }
  out << '"';
}

void write_number(std::ostream &out, double value) {
  if (!std::isfinite(value)) {
    throw type_error(
        "недопустимое не-конечное число (NaN/Inf) при записи ЖИ-1");
  }
  // A = 1: -0 выводится как "-0".
  if (value == 0.0) {
    if (std::signbit(value)) {
      out << "-0";
    } else {
      out << "0";
    }
    return;
  }
  char buf[384];

  const auto [end, ec] =
      std::to_chars(buf, buf + sizeof(buf), value, std::chars_format::fixed);

  if (ec != std::errc{})
    throw type_error("ошибка форматирования числа");

  out.write(buf, end - buf);

  // A = 1: числа по модулю >= 2^53
  // записываются с дробной частью.
  if (std::fabs(value) >= kMaxExactInt)
    out.write(".0", 2);
}

void write_indent(std::ostream &out, int level, int indent) {
  for (int i = 0; i < level * indent; ++i) {
    out << ' ';
  }
}

void write_node(const node &n, std::ostream &out, int level, int indent) {
  switch (n.get_kind()) {
  case node::kind::blank:
    out << "null";
    break;
  case node::kind::flag:
    out << (n.as_flag() ? "true" : "false");
    break;
  case node::kind::number:
    write_number(out, n.as_number());
    break;
  case node::kind::text:
    write_escaped_string(out, n.as_text());
    break;
  case node::kind::list: {
    const auto &items = n.as_list();
    if (items.empty()) {
      out << "[]";
      break;
    }
    out << '[';
    if (indent > 0) {
      out << '\n';
    }
    for (std::size_t i = 0; i < items.size(); ++i) {
      if (indent > 0) {
        write_indent(out, level + 1, indent);
      }
      write_node(items[i], out, level + 1, indent);
      if (i + 1 < items.size()) {
        out << ',';
      }
      if (indent > 0) {
        out << '\n';
      }
    }
    if (indent > 0) {
      write_indent(out, level, indent);
    }
    out << ']';
    break;
  }
  case node::kind::table: {
    const auto &tbl = n.as_table();
    if (tbl.empty()) {
      out << "{}";
      break;
    }
    out << '{';
    if (indent > 0) {
      out << '\n';
    }
    for (std::size_t i = 0; i < tbl.entries.size(); ++i) {
      if (indent > 0) {
        write_indent(out, level + 1, indent);
      }
      write_escaped_string(out, tbl.entries[i].first);
      out << (indent > 0 ? ": " : ":");
      write_node(tbl.entries[i].second, out, level + 1, indent);
      if (i + 1 < tbl.entries.size()) {
        out << ',';
      }
      if (indent > 0) {
        out << '\n';
      }
    }
    if (indent > 0) {
      write_indent(out, level, indent);
    }
    out << '}';
    break;
  }
  }
}

} // namespace

void write(const node &value, std::ostream &out, write_options opts) {
  write_node(value, out, 0, opts.indent);
  if (opts.indent > 0) {
    out << '\n';
  }
}

std::string to_string(const node &value, write_options opts) {
  std::ostringstream oss;
  write(value, oss, opts);
  return oss.str();
}

std::ostream &operator<<(std::ostream &os, const node &n) {
  write(n, os, {});
  return os;
}

} // namespace jilog
