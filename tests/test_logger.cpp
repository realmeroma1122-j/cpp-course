#include "doctest.h"
#include "lablog/error.hpp"
#include "lablog/logger.hpp"
#include <fstream>

#include <filesystem>
#include <map>
#include <random>
#include <string>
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

} // namespace

TEST_CASE("logger basic CRUD and reopen with tombstone") {
  temp_dir dir("lablog_logger_basic");
  {
    lablog::logger log(dir.path);
    CHECK(log.size() == 0);
    CHECK_FALSE(log.read("t1").has_value());
    CHECK_FALSE(log.erase("missing").has_value());
    CHECK(log.size() == 0);

    CHECK_FALSE(log.record("t1", "42").has_value());
    CHECK(log.size() == 1);
    CHECK(log.read("t1") == "42");

    auto old = log.record("t1", "99");
    CHECK(old == "42");
    CHECK(log.read("t1") == "99");
    CHECK(log.size() == 1);

    log.record("t2", "hello");
    CHECK(log.size() == 2);

    auto erased = log.erase("t1");
    CHECK(erased == "99");
    CHECK(log.size() == 1);
    CHECK_FALSE(log.read("t1").has_value());
  }

  // Переоткрытие: t1 не воскресла, t2 сохранилась.
  lablog::logger reopened(dir.path);
  CHECK(reopened.size() == 1);
  CHECK_FALSE(reopened.read("t1").has_value());
  CHECK(reopened.read("t2") == "hello");
}

TEST_CASE("logger iterator order, snapshot semantics (C5), and prefix (S=0)") {
  temp_dir dir("lablog_logger_iter");
  lablog::logger log(dir.path);
  log.record("temp/2", "20");
  log.record("press/1", "100");
  log.record("temp/1", "10");

  std::vector<std::string> keys;
  for (auto [k, v] : log) {
    CHECK(v.has_value());
    keys.push_back(k);
  }
  CHECK(keys == std::vector<std::string>{"press/1", "temp/1", "temp/2"});

  // Семантика C5: итератор фиксирует набор ключей на момент создания.
  auto it = log.begin();
  log.erase("press/1");
  log.record("zzz", "1");
  auto [k0, v0] = *it;
  CHECK(k0 == "press/1");
  CHECK_FALSE(v0.has_value());

  // S = 0: префиксный просмотр.
  auto temps = log.by_prefix("temp/");
  REQUIRE(temps.size() == 2);
  CHECK(temps[0].first == "temp/1");
  CHECK(temps[1].first == "temp/2");
  CHECK(log.by_prefix("none/").empty());
}

TEST_CASE("logger summary and layered recovery") {
  temp_dir dir("lablog_logger_summary");
  {
    lablog::logger log(dir.path);
    for (int i = 0; i < 100; ++i) {
      log.record("k" + std::to_string(i), "v" + std::to_string(i));
    }
    log.summary();
    CHECK(fs::exists(dir.path / "summary.bin"));
    CHECK(log.journal_size() == lablog::kHeaderSize);

    // Стираем и перезаписываем поверх старой сводки ("слойка").
    log.erase("k10");
    log.record("k20", "updated");
    log.record("new_key", "nv");
  }

  lablog::logger reopened(dir.path);
  CHECK(reopened.size() == 100);
  CHECK_FALSE(reopened.read("k10").has_value());
  CHECK(reopened.read("k20") == "updated");
  CHECK(reopened.read("new_key") == "nv");
  CHECK(reopened.read("k0") == "v0");
  CHECK(reopened.read("k99") == "v99");
}

TEST_CASE("logger auto-compaction trigger T=1 at 128 ops") {
  temp_dir dir("lablog_logger_t1");
  lablog::logger log(dir.path);

  for (int i = 0; i < 127; ++i) {
    log.record("k" + std::to_string(i), "v");
  }
  CHECK(log.ops_in_journal() == 127);

  // 128-я операция должна запустить автоуплотнение.
  log.record("k127", "v");
  CHECK(log.ops_in_journal() == 0);
  CHECK(log.journal_size() == lablog::kHeaderSize);
  CHECK(fs::exists(dir.path / "summary.bin"));

  lablog::logger reopened(dir.path);
  CHECK(reopened.size() == 128);
}

TEST_CASE("logger FIFO eviction preserves data on disk (M=1, C7)") {
  temp_dir dir("lablog_logger_fifo");
  lablog::config cfg;
  cfg.ram_limit = 16; // поместятся только ~2 пары (k1 + val1)
  lablog::logger log(dir.path, cfg);

  log.record("k1", "value1"); // 8 байт
  log.record("k2", "value2"); // 8 байт -> всего 16
  CHECK(log.ram_entries() == 2);

  log.record("k3", "value3"); // вытесняет k1 (FIFO)
  CHECK(log.size() == 3);
  CHECK(log.ram_entries() == 2);
  CHECK(log.read("k1") == "value1"); // читается с диска
  CHECK(log.read("k2") == "value2");
  CHECK(log.read("k3") == "value3");
}

TEST_CASE("logger crash injection mid-write leaves consistent state (C3)") {
  lablog::fault_injection fault;
  fault.fail_after_bytes = 5;

  temp_dir dir2("lablog_logger_crash2");
  {
    lablog::logger log(dir2.path);
    log.record("ok", "1");
  }
  {
    lablog::config cfg;
    cfg.fault = &fault;
    lablog::logger log(dir2.path, cfg);
    CHECK_THROWS_AS(log.record("broken", "2"), lablog::io_error);
    CHECK(log.size() == 1);
    CHECK_FALSE(log.read("broken").has_value());
  }
  {
    lablog::logger recovered(dir2.path);
    CHECK(recovered.size() == 1);
    CHECK(recovered.read("ok") == "1");
    CHECK_FALSE(recovered.read("broken").has_value());
  }
}

TEST_CASE("logger oracle test against std::map") {
  for (unsigned seed : {12345u, 42u, 2026u}) {
    CAPTURE(seed);
    temp_dir dir("lablog_logger_oracle");
    std::map<std::string, std::string> model;

    // Полное сравнение состояния регистратора с моделью.
    auto check_state = [&](lablog::logger &db) {
      REQUIRE(db.size() == model.size());

      auto it = model.begin();

      for (auto [key, value] : db) {
        REQUIRE(it != model.end());
        REQUIRE(key == it->first);
        REQUIRE(value == it->second);
        ++it;
      }

      REQUIRE(it == model.end());
    };

    std::mt19937 rng(seed);
    std::uniform_int_distribution<int> key_dist(0, 60);
    std::uniform_int_distribution<int> op_dist(0, 2);

    {
      lablog::config cfg;
      cfg.ram_limit = 128; // активно проверяем и вытеснение
      lablog::logger log(dir.path, cfg);

      for (int i = 0; i < 2000; ++i) {
        std::string k = "key_" + std::to_string(key_dist(rng));
        int op = op_dist(rng);
        if (op == 0) {
          std::string v = "val_" + std::to_string(i);
          auto got = log.record(k, v);
          auto it = model.find(k);
          if (it == model.end()) {
            CHECK_FALSE(got.has_value());
            model[k] = v;
          } else {
            CHECK(got == it->second);
            it->second = v;
          }
        } else if (op == 1) {
          auto got = log.erase(k);
          auto it = model.find(k);
          if (it == model.end()) {
            CHECK_FALSE(got.has_value());
          } else {
            CHECK(got == it->second);
            model.erase(it);
          }
        } else {
          auto got = log.read(k);
          auto it = model.find(k);
          if (it == model.end()) {
            CHECK_FALSE(got.has_value());
          } else {
            CHECK(got == it->second);
          }
        }
        CAPTURE(i);
        CAPTURE(k);

        auto pos = model.find(k);

        if (pos == model.end())
          REQUIRE_FALSE(log.read(k).has_value());
        else
          REQUIRE(log.read(k) == pos->second);

        check_state(log);
      }
    }

    lablog::logger reopened(dir.path);
    check_state(reopened);

    for (const auto &[key, value] : model)
      CHECK(reopened.read(key) == value);
  }
}

TEST_CASE("C3: unconfirmed overwrite is rolled back") {
  temp_dir dir("lablog_unconfirmed");
  lablog::fault_injection fault;

  SUBCASE("half record") {
    auto payload = lablog::encode_record_payload("k", "new");

    fault.fail_after_bytes = lablog::frame_record(payload).size() / 2;
  }

  SUBCASE("before fsync") { fault.fail_on_fsync = true; }

  SUBCASE("after fsync") { fault.fail_after_fsync = true; }

  // Создаём подтверждённую запись.
  {
    lablog::logger db(dir.path);
    db.record("k", "old");
  }

  // Имитируем отказ при перезаписи.
  {
    lablog::config cfg;
    cfg.fault = &fault;

    lablog::logger db(dir.path, cfg);

    const auto len = db.journal_size();

    REQUIRE_THROWS_AS(db.record("k", "new"), lablog::io_error);

    CHECK(db.read("k") == "old");

    CHECK(fs::file_size(dir.path / "journal.bin") == len);
  }

  // Проверяем восстановление после переоткрытия.
  lablog::logger restored(dir.path);

  CHECK(restored.size() == 1);
  CHECK(restored.read("k") == "old");
}

TEST_CASE("FIFO: reading the oldest key does not refresh its position") {
  temp_dir dir("lablog_fifo_order");

  lablog::config cfg;
  cfg.ram_limit = 7;

  lablog::logger db(dir.path, cfg);

  db.record("z", "111"); // 4 байта
  db.record("a", "22");  // 3 байта

  REQUIRE(db.ram_bytes_used() == 7);

  // Чтение не изменяет порядок FIFO.
  REQUIRE(db.read("z") == "111");

  // Вытесняется z: 7 + 2 - 4 = 5.
  db.record("m", "3");

  CHECK(db.ram_entries() == 2);
  CHECK(db.ram_bytes_used() == 5);

  // Вытесненная запись доступна с диска.
  CHECK(db.read("z") == "111");

  // Следующей вытесняется a: 5 + 4 - 3 = 6.
  db.record("b", "444");

  CHECK(db.ram_entries() == 2);
  CHECK(db.ram_bytes_used() == 6);

  CHECK(db.size() == 4);
  CHECK(db.read("a") == "22");
}

TEST_CASE("io_error when a regular file blocks the logger directory") {
  temp_dir dir("lablog_io_error");

  const auto file = dir.path / "blocker";

  {
    std::ofstream out(file);
    REQUIRE(out.is_open());
  }

  // Обычный файл нельзя использовать как каталог.
  CHECK_THROWS_AS((void)lablog::logger(file / "data"), lablog::io_error);
}
