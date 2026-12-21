#include "doctest.h"
#include "lablog/error.hpp"
#include "lablog/journal.hpp"
#include "lablog/logger.hpp"
#include <array>
#include <random>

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

namespace {
const std::vector<unsigned char> expected_cp1 = {
    0x4C, 0x41, 0x42, 0x4C, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0D, 0x00, 0x00, 0x00,
    0x64, 0xAC, 0xFF, 0xC2, 0x01, 0x02, 0x00, 0x00, 0x00, 0x74,
    0x31, 0x02, 0x00, 0x00, 0x00, 0x34, 0x32, 0x00, 0x00, 0x00};
}

TEST_CASE("control_seq_1") {
  temp_dir dir("lablog_cp1");

  {
    lablog::logger db(dir.path);
    db.record("t1", "42");
  }

  CHECK(read_all_bytes(dir.path / "journal.bin") == expected_cp1);
}

TEST_CASE("control_seq_2") {
  temp_dir dir("lablog_cp2");
  const auto jpath = dir.path / "journal.bin";

  {
    lablog::logger db(dir.path);
    db.record("t1", "42");
    REQUIRE(db.erase("t1") == "42");
  }

  std::vector<unsigned char> expected_cp2 = expected_cp1;
  const std::vector<unsigned char> rec2 = {0x07, 0x00, 0x00, 0x00, 0x33, 0x76,
                                           0x39, 0xF0, 0x02, 0x02, 0x00, 0x00,
                                           0x00, 0x74, 0x31, 0x00};
  expected_cp2.insert(expected_cp2.end(), rec2.begin(), rec2.end());
  CHECK(read_all_bytes(jpath) == expected_cp2);

  lablog::logger reopened(dir.path);
  CHECK_FALSE(reopened.read("t1").has_value());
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

TEST_CASE("random garbage journal: 100 seeds of 100 bytes") {
  temp_dir dir("lablog_random_garbage");
  const auto path = dir.path / "journal.bin";

  for (unsigned seed = 0; seed < 100; ++seed) {
    CAPTURE(seed);

    std::mt19937 rng(seed);
    std::uniform_int_distribution<int> byte_dist(0, 255);

    std::array<unsigned char, 100> garbage{};

    for (auto &byte : garbage) {
      byte = static_cast<unsigned char>(byte_dist(rng));
    }

    {
      std::ofstream out(path, std::ios::binary | std::ios::trunc);

      REQUIRE(out.is_open());

      out.write(reinterpret_cast<const char *>(garbage.data()), garbage.size());

      out.close();
      REQUIRE(out.good());
    }

    REQUIRE(fs::file_size(path) == 100);

    try {
      lablog::journal journal(path);
      const auto records = journal.replay();

      CHECK(journal.size() >= lablog::kHeaderSize);
      CHECK(journal.size() <= 100);
      CHECK(records.size() <= 100 / 8);

    } catch (const lablog::corrupt_error &) {
      // Допустимое поведение согласно §6.1.13.
      CHECK(true);
    }
  }
}

TEST_CASE("valid journal prefix survives random garbage tail") {
  temp_dir dir("lablog_random_tail");
  const auto path = dir.path / "journal.bin";

  for (unsigned seed = 0; seed < 100; ++seed) {
    CAPTURE(seed);

    fs::remove(path);

    std::size_t valid_size = 0;

    {
      lablog::journal journal(path);
      journal.append_record("sensor", "42");
      valid_size = journal.size();
    }

    std::mt19937 rng(seed);

    {
      std::ofstream out(path, std::ios::binary | std::ios::app);

      REQUIRE(out.is_open());

      for (int i = 0; i < 100; ++i) {
        out.put(static_cast<char>(rng() & 0xFF));
      }

      out.close();
      REQUIRE(out.good());
    }

    REQUIRE(fs::file_size(path) == valid_size + 100);

    {
      lablog::journal recovered(path);
      const auto records = recovered.replay();

      REQUIRE(records.size() == 1);
      CHECK(recovered.size() == valid_size);
      CHECK(fs::file_size(path) == valid_size);
    }

    {
      lablog::journal reopened(path);
      CHECK(reopened.replay().size() == 1);
    }
  }
}
