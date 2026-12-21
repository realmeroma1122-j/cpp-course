#include "jilog/node.hpp"
#include <ostream>

namespace jilog {

std::ostream& operator<<(std::ostream& os, const node&) {
  return os << "<node>";
}

} // namespace jilog
