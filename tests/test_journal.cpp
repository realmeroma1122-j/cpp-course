#include "doctest.h"
#include "lablog/error.hpp"
#include "lablog/journal.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct temp_dir {
  fs::path path;
  explicit temp_dir(const char *name) : path(fs::temp_directory_path() / name) {
    fs::remove_all(path);
    fs::create_directories(path);
  }
  ~temp_dir() { fs::remove_all(path); }
};

std::vector<unsigned char> read_all_bytes(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  return std::vector<unsigned char>(std::istreambuf_iterator<char>(in), {});
}

} // namespace

TEST_CASE("control_seq_1 and control_seq_2 byte-exact") {
  temp_dir dir("lablog_test_cp");
  const fs::path jpath = dir.path / "journal.bin";

  {
    lablog::journal j(jpath);
    j.append_record("t1", "42");
  }

  const std::vector<unsigned char> expected_cp1 = {
      0x4C, 0x41, 0x42, 0x4C, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0D, 0x00, 0x00, 0x00,
      0x64, 0xAC, 0xFF, 0xC2, 0x01, 0x02, 0x00, 0x00, 0x00, 0x74,
      0x31, 0x02, 0x00, 0x00, 0x00, 0x34, 0x32, 0x00, 0x00, 0x00};
  CHECK(read_all_bytes(jpath) == expected_cp1);

  {
    lablog::journal j(jpath);
    j.append_erase("t1");
  }

  std::vector<unsigned char> expected_cp2 = expected_cp1;
  const std::vector<unsigned char> rec2 = {0x07, 0x00, 0x00, 0x00, 0x33, 0x76,
                                           0x39, 0xF0, 0x02, 0x02, 0x00, 0x00,
                                           0x00, 0x74, 0x31, 0x00};
  expected_cp2.insert(expected_cp2.end(), rec2.begin(), rec2.end());
  CHECK(read_all_bytes(jpath) == expected_cp2);
}

TEST_CASE("empty journal creates header and replays empty") {
  temp_dir dir("lablog_test_empty");
  const fs::path jpath = dir.path / "journal.bin";
  {
    std::ofstream out(jpath, std::ios::binary);
  }
  lablog::journal j(jpath);
  CHECK(j.size() == lablog::kHeaderSize);
  CHECK(j.replay().empty());
}

TEST_CASE("unknown version throws unknown_version") {
  temp_dir dir("lablog_test_ver");
  const fs::path jpath = dir.path / "journal.bin";
  {
    std::ofstream out(jpath, std::ios::binary);
    const unsigned char bad_hdr[16] = {'L', 'A', 'B', 'L', 2, 0, 0, 0,
                                       0,   0,   0,   0,   0, 0, 0, 0};
    out.write(reinterpret_cast<const char *>(bad_hdr), 16);
  }
  CHECK_THROWS_AS((void)lablog::journal(jpath), lablog::unknown_version);
}

TEST_CASE("truncated tail recovers valid prefix") {
  temp_dir dir("lablog_test_trunc");
  const fs::path jpath = dir.path / "journal.bin";

  {
    lablog::journal j(jpath);
    j.append_record("k1", "v1");
    j.append_record("k2", "v2");
  }

  auto bytes = read_all_bytes(jpath);
  const std::size_t orig_size = bytes.size();

  for (auto [cut, expected] : std::vector<std::pair<std::size_t, std::size_t>>{
           {1, 1}, {12, 1}, {24, 1}, {25, 0}}) {
    {
      std::ofstream out(jpath, std::ios::binary | std::ios::trunc);
      out.write(reinterpret_cast<const char *>(bytes.data()),
                static_cast<std::streamsize>(orig_size - cut));
    }
    lablog::journal j(jpath);
    auto recs = j.replay();
    REQUIRE(recs.size() == expected);
    if (expected == 1) {
      CHECK(recs[0].key == "k1");
      CHECK(recs[0].value == "v1");
    }
  }
}

TEST_CASE("corrupted byte inside payload drops that record and tail") {
  temp_dir dir("lablog_test_corrupt");
  const fs::path jpath = dir.path / "journal.bin";

  std::size_t off2 = 0;
  {
    lablog::journal j(jpath);
    j.append_record("k1", "v1");
    off2 = j.append_record("k2", "v2");
    j.append_record("k3", "v3");
  }

  auto bytes = read_all_bytes(jpath);
  bytes[off2 + 8] ^= 0xFF; // портим первый байт payload второй записи
  {
    std::ofstream out(jpath, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
  }

  lablog::journal j(jpath);
  auto recs = j.replay();
  REQUIRE(recs.size() == 1);
  CHECK(recs[0].key == "k1");
}

TEST_CASE("error hierarchy inherits lablog::error") {
  lablog::io_error ioe("io", 5);
  lablog::corrupt_error ce("corrupt", 12);
  lablog::unknown_version uv(2);

  CHECK(dynamic_cast<const lablog::error *>(&ioe) != nullptr);
  CHECK(dynamic_cast<const lablog::error *>(&ce) != nullptr);
  CHECK(dynamic_cast<const lablog::corrupt_error *>(&uv) != nullptr);
  CHECK(dynamic_cast<const lablog::error *>(&uv) != nullptr);
}
