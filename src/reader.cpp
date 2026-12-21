#include "jilog/reader.hpp"

#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <istream>
#include <iterator>
#include <string>

namespace jilog {

namespace {

void append_utf8(std::string &out, std::uint32_t cp) {
  if (cp <= 0x7F) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7FF) {
    out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp <= 0xFFFF) {
    out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

class parser {
public:
  parser(std::string_view input, parse_options opts)
      : input_(input), opts_(opts) {}

  node parse_document() {
    skip_ws_and_comments();
    if (eof()) {
      throw syntax_error(pos_, "недопустим пустой документ");
    }
    node result = parse_value(0);
    skip_ws_and_comments();
    if (!eof()) {
      throw syntax_error(pos_, "недопустим символ после значения");
    }
    return result;
  }

private:
  std::string_view input_;
  parse_options opts_;
  std::size_t idx_ = 0;
  position pos_{1, 1};

  bool eof() const noexcept { return idx_ >= input_.size(); }
  char peek() const noexcept { return eof() ? '\0' : input_[idx_]; }

  char get() noexcept {
    char ch = input_[idx_++];
    if (ch == '\r')
      return ch;
    if (ch == '\n') {
      ++pos_.line;
      pos_.column = 1;
    } else if ((static_cast<unsigned char>(ch) & 0xC0) != 0x80) {
      ++pos_.column;
    }
    return ch;
  }

  void read_utf8_char(std::string &out) {
    position start = pos_;
    unsigned char b0 = static_cast<unsigned char>(peek());
    if (b0 < 0x80) {
      out.push_back(get());
      return;
    }
    std::size_t len = 0;
    std::uint32_t cp = 0;
    if (b0 >= 0xC2 && b0 <= 0xDF) {
      len = 2;
      cp = b0 & 0x1F;
    } else if (b0 >= 0xE0 && b0 <= 0xEF) {
      len = 3;
      cp = b0 & 0x0F;
    } else if (b0 >= 0xF0 && b0 <= 0xF4) {
      len = 4;
      cp = b0 & 0x07;
    } else {
      throw syntax_error(start, "недопустим байт UTF-8");
    }
    if (idx_ + len > input_.size()) {
      throw syntax_error(start, "недопустим обрыв последовательности UTF-8");
    }
    for (std::size_t i = 1; i < len; ++i) {
      unsigned char bi = static_cast<unsigned char>(input_[idx_ + i]);
      if ((bi & 0xC0) != 0x80) {
        throw syntax_error(start, "недопустим код UTF-8");
      }
      cp = (cp << 6) | (bi & 0x3F);
    }
    if ((len == 3 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) ||
        (len == 4 && (cp < 0x10000 || cp > 0x10FFFF))) {
      throw syntax_error(start, "недопустим код UTF-8");
    }
    out.append(input_.data() + idx_, len);
    idx_ += len;
    ++pos_.column;
  }

  void skip_ws_and_comments() {
    while (!eof()) {
      char ch = peek();
      if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
        get();
      } else if (ch == '/' && idx_ + 1 < input_.size() &&
                 input_[idx_ + 1] == '/') {
        // C = 1: однострочный комментарий // до конца строки.
        get();
        get();
        while (!eof() && peek() != '\n' && peek() != '\r') {
          get();
        }
      } else {
        break;
      }
    }
  }

  node parse_value(std::size_t depth) {
    skip_ws_and_comments();
    if (eof()) {
      throw syntax_error(pos_, "ожидался элемент, достигнут конец ввода");
    }
    char ch = peek();
    if (ch == '{') {
      return parse_table(depth);
    }
    if (ch == '[') {
      return parse_list(depth);
    }
    if (ch == '"') {
      return node(parse_string());
    }
    if (ch == 't') {
      expect_literal("true");
      return node(true);
    }
    if (ch == 'f') {
      expect_literal("false");
      return node(false);
    }
    if (ch == 'n') {
      expect_literal("null");
      return node(nullptr);
    }
    if (ch == '-' || (ch >= '0' && ch <= '9')) {
      return node(parse_number());
    }
    if (static_cast<unsigned char>(ch) >= 0x80) {
      throw syntax_error(pos_, "недопустим байт вне ASCII вне строки");
    }
    throw syntax_error(pos_,
                       std::string("ожидался элемент, встречен '") + ch + "'");
  }

  void expect_literal(std::string_view lit) {
    position start = pos_;
    for (char expected : lit) {
      if (eof() || peek() != expected) {
        throw syntax_error(start, "ожидался литерал " + std::string(lit));
      }
      get();
    }
  }

  std::uint16_t parse_hex4(position err_pos) {
    std::uint16_t val = 0;
    for (int i = 0; i < 4; ++i) {
      if (eof()) {
        throw syntax_error(err_pos,
                           "недопустим обрыв escape-последовательности \\u");
      }
      char c = get();
      val <<= 4;
      if (c >= '0' && c <= '9') {
        val |= static_cast<std::uint16_t>(c - '0');
      } else if (c >= 'a' && c <= 'f') {
        val |= static_cast<std::uint16_t>(10 + (c - 'a'));
      } else if (c >= 'A' && c <= 'F') {
        val |= static_cast<std::uint16_t>(10 + (c - 'A'));
      } else {
        throw syntax_error(err_pos, "ожидался шестнадцатеричный разряд в \\u");
      }
    }
    return val;
  }

  std::string parse_string() {
    position start = pos_;
    get(); // открывающая '"'
    std::string out;
    while (!eof()) {
      char ch = peek();
      if (ch == '"') {
        get();
        return out;
      }
      if (static_cast<unsigned char>(ch) < 0x20) {
        throw syntax_error(
            pos_, "недопустим неэкранированный управляющий символ в строке");
      }
      if (ch == '\\') {
        position esc_pos = pos_;
        get();
        if (eof()) {
          throw syntax_error(esc_pos,
                             "недопустим обрыв escape-последовательности");
        }
        char esc = get();
        switch (esc) {
        case '"':
          out.push_back('"');
          break;
        case '\\':
          out.push_back('\\');
          break;
        case '/':
          out.push_back('/');
          break;
        case 'b':
          out.push_back('\b');
          break;
        case 'f':
          out.push_back('\f');
          break;
        case 'n':
          out.push_back('\n');
          break;
        case 'r':
          out.push_back('\r');
          break;
        case 't':
          out.push_back('\t');
          break;
        case 'u': {
          std::uint16_t code1 = parse_hex4(esc_pos);
          if (code1 >= 0xD800 && code1 <= 0xDBFF) {
            if (eof() || get() != '\\' || eof() || get() != 'u') {
              throw syntax_error(esc_pos, "ожидался младший суррогат \\u");
            }
            std::uint16_t code2 = parse_hex4(esc_pos);
            if (code2 < 0xDC00 || code2 > 0xDFFF) {
              throw syntax_error(esc_pos,
                                 "недопустим второй код суррогатной пары");
            }
            std::uint32_t cp =
                0x10000 + ((static_cast<std::uint32_t>(code1 - 0xD800) << 10) |
                           (code2 - 0xDC00));
            append_utf8(out, cp);
          } else if (code1 >= 0xDC00 && code1 <= 0xDFFF) {
            throw syntax_error(esc_pos,
                               "недопустим одиночный младший суррогат");
          } else {
            append_utf8(out, code1);
          }
          break;
        }
        default:
          throw syntax_error(esc_pos, std::string("недопустим escape-код '\\") +
                                          esc + "'");
        }
      } else {
        read_utf8_char(out);
      }
    }
    throw syntax_error(start, "недопустим обрыв строки");
  }

  double parse_number() {
    position start = pos_;
    std::size_t begin = idx_;
    if (peek() == '-') {
      get();
    }
    if (eof()) {
      throw syntax_error(pos_, "ожидался десятичный разряд числа");
    }
    if (peek() == '0') {
      get();
    } else if (peek() >= '1' && peek() <= '9') {
      while (!eof() && peek() >= '0' && peek() <= '9') {
        get();
      }
    } else {
      throw syntax_error(pos_, "ожидался десятичный разряд числа");
    }
    if (!eof() && peek() == '.') {
      get();
      if (eof() || peek() < '0' || peek() > '9') {
        throw syntax_error(pos_, "ожидался десятичный разряд числа");
      }
      while (!eof() && peek() >= '0' && peek() <= '9') {
        get();
      }
    }
    if (!eof() && (peek() == 'e' || peek() == 'E')) {
      get();
      if (!eof() && (peek() == '+' || peek() == '-')) {
        get();
      }
      if (eof() || peek() < '0' || peek() > '9') {
        throw syntax_error(pos_, "ожидался десятичный разряд числа");
      }
      while (!eof() && peek() >= '0' && peek() <= '9') {
        get();
      }
    }

    const char *first = input_.data() + begin;
    const char *last = input_.data() + idx_;
    double val = 0.0;
    auto [ptr, ec] = std::from_chars(first, last, val);
    if (ec == std::errc::result_out_of_range) {
      std::string tmp(first, last);
      errno = 0;
      char *endptr = nullptr;
      val = std::strtod(tmp.c_str(), &endptr);
      if (std::isinf(val)) {
        throw syntax_error(start,
                           "недопустим числовой литерал вне диапазона double");
      }
      return std::abs(val) < 2.2e-308 ? std::copysign(0.0, val) : val;
    }
    if (ec != std::errc() || ptr != last) {
      throw syntax_error(start,
                         "недопустим числовой литерал вне диапазона double");
    }
    return std::abs(val) < 2.2e-308 ? std::copysign(0.0, val) : val;
  }

  node parse_list(std::size_t depth) {
    if (depth >= opts_.max_depth) {
      throw syntax_error(pos_, "недопустим контейнер глубже max_depth");
    }
    get(); // '['
    node::list_type items;
    skip_ws_and_comments();
    if (!eof() && peek() == ']') {
      get();
      return node(std::move(items));
    }
    while (true) {
      items.push_back(parse_value(depth + 1));
      skip_ws_and_comments();
      if (eof()) {
        throw syntax_error(pos_, "ожидался разделитель ',' или ']'");
      }
      char ch = peek();
      if (ch == ',') {
        get();
        continue;
      }
      if (ch == ']') {
        get();
        return node(std::move(items));
      }
      throw syntax_error(
          pos_, std::string("ожидался разделитель ',' или ']', встречен '") +
                    ch + "'");
    }
  }

  node parse_table(std::size_t depth) {
    if (depth >= opts_.max_depth) {
      throw syntax_error(pos_, "недопустим контейнер глубже max_depth");
    }
    get(); // '{'
    node::table_type tbl;
    skip_ws_and_comments();
    if (!eof() && peek() == '}') {
      get();
      return node(std::move(tbl));
    }
    while (true) {
      skip_ws_and_comments();
      if (eof() || peek() != '"') {
        throw syntax_error(pos_, "ожидался ключ-строка в кавычках");
      }
      position key_pos = pos_;
      std::string key = parse_string();
      // B = 2: дубликат ключа — ошибка с координатой начала ключа-дубликата.
      if (tbl.contains(key)) {
        throw syntax_error(key_pos,
                           "недопустим дубликат ключа \"" + key + "\"");
      }
      skip_ws_and_comments();
      if (eof() || peek() != ':') {
        throw syntax_error(pos_, "ожидался разделитель ':' после ключа");
      }
      get(); // ':'
      node val = parse_value(depth + 1);
      tbl.set(std::move(key), std::move(val));
      skip_ws_and_comments();
      if (eof()) {
        throw syntax_error(pos_, "ожидался разделитель ',' или '}'");
      }
      char ch = peek();
      if (ch == ',') {
        get();
        continue;
      }
      if (ch == '}') {
        get();
        return node(std::move(tbl));
      }
      throw syntax_error(
          pos_, std::string("ожидался разделитель ',' или '}', встречен '") +
                    ch + "'");
    }
  }
};

} // namespace

node parse(std::string_view input, parse_options opts) {
  parser p(input, opts);
  return p.parse_document();
}

node parse(std::istream &in, parse_options opts) {
  std::string content((std::istreambuf_iterator<char>(in)),
                      std::istreambuf_iterator<char>());
  return parse(content, opts);
}

} // namespace jilog
