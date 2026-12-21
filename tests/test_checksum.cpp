#include "doctest.h"
#include "lablog/checksum.hpp"

TEST_CASE("fletcher32 test vectors") {
  CHECK(lablog::fletcher32("") == 0x00000000u);
  CHECK(lablog::fletcher32("abcde") == 0xF04FC729u);
  CHECK(lablog::fletcher32("abcdef") ==
        0x56502D2Au); // см. README: опечатка в спеке 0x56502F2A
  CHECK(lablog::fletcher32("abcdefgh") == 0xEBE19591u);
}

TEST_CASE("fletcher32 detects single-byte change") {
  CHECK(lablog::fletcher32("t1") != lablog::fletcher32("t2"));
  CHECK(lablog::fletcher32("abcde") != lablog::fletcher32("abcdc"));
}
