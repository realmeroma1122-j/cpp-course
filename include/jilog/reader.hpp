#pragma once

#include "jilog/node.hpp"

#include <cstddef>
#include <iosfwd>
#include <string_view>

namespace jilog {

struct parse_options {
  std::size_t max_depth = 64; // E = 64 для варианта v = 7
};

node parse(std::string_view input, parse_options opts = {});
node parse(std::istream &in, parse_options opts = {});

} // namespace jilog
