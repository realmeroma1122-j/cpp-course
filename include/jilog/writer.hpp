#pragma once

#include "jilog/node.hpp"

#include <ostream>
#include <string>

namespace jilog {

struct write_options {
  int indent = 0; // 0 = компактный вывод, > 0 = число пробелов на уровень
};

void write(const node &value, std::ostream &out, write_options opts = {});
std::string to_string(const node &value, write_options opts = {});

} // namespace jilog
