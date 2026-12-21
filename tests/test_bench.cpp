#include "doctest.h"
#include "wavebench/bench.hpp"
#include "wavebench/error.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <future>
#include <numbers>
#include <thread>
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

double init_wave(double x, double y) {
  return 0.1 * std::sin(std::numbers::pi * x) * std::sin(std::numbers::pi * y);
}

std::vector<double> serial_oracle(const wavebench::config &cfg,
                                  std::size_t steps) {
  wavebench::scheme_params p;
  p.grid_w = cfg.grid_w;
  p.grid_h = cfg.grid_h;
  p.rho = cfg.rho;
  p.gamma = cfg.gamma;
  p.boundary = cfg.boundary;
  p.initial = cfg.initial;
  p.initial_prev = cfg.initial_prev;

  std::vector<double> curr, prev;
  wavebench::init_fields(p, curr, prev);
  std::vector<double> next(curr.size(), 0.0);

  for (std::size_t s = 0; s < steps; ++s) {
    wavebench::step_region(p, curr, prev, next, {0, 0, p.grid_w, p.grid_h});
    prev.swap(curr);
    curr.swap(next);
  }
  return curr;
}

} // namespace

TEST_CASE("multithreaded bench matches serial oracle bit-exact (W=1,2,4,8)") {
  wavebench::config base;
  base.grid_w = 64;
  base.grid_h = 48;
  base.rho = 0.5;
  base.gamma = 0.0;
  base.boundary = wavebench::boundary_mode::reflecting;
  base.decomposition = wavebench::decomposition_mode::blocks;
  base.initial = init_wave;

  const auto expected = serial_oracle(base, 100);

  for (std::size_t threads :
       {std::size_t{1}, std::size_t{2}, std::size_t{4}, std::size_t{8}}) {
    auto cfg = base;
    cfg.num_threads = threads;
    cfg.num_regions = 4;
    wavebench::bench b(cfg);
    b.run(100);
    CHECK(b.steps_done() == 100);
    CHECK(b.field() == expected);
  }
}

TEST_CASE(
    "C8: regions > threads and threads > regions complete without deadlock") {
  auto run_case = [](std::size_t threads, std::size_t regions) {
    wavebench::config cfg;
    cfg.grid_w = 32;
    cfg.grid_h = 24;
    cfg.rho = 0.5;
    cfg.num_threads = threads;
    cfg.num_regions = regions;
    cfg.initial = init_wave;
    wavebench::bench b(cfg);
    b.run(40);
    return b.steps_done();
  };

  auto f1 = std::async(std::launch::async, run_case, 2, 9);
  REQUIRE(f1.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
  CHECK(f1.get() == 40);

  auto f2 = std::async(std::launch::async, run_case, 8, 3);
  REQUIRE(f2.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
  CHECK(f2.get() == 40);
}

TEST_CASE("C7: stop and resume run() matches continuous run bit-exact") {
  wavebench::config cfg;
  cfg.grid_w = 32;
  cfg.grid_h = 32;
  cfg.rho = 0.5;
  cfg.num_threads = 4;
  cfg.num_regions = 4;
  cfg.initial = init_wave;

  wavebench::bench continuous(cfg);
  continuous.run(60);

  wavebench::bench split(cfg);
  split.run(25);
  CHECK(split.steps_done() == 25);
  split.run(35);
  CHECK(split.steps_done() == 60);
  CHECK(split.field() == continuous.field());
}

TEST_CASE("C5: cooperative stop() terminates within timeout") {
  wavebench::config cfg;
  cfg.grid_w = 128;
  cfg.grid_h = 128;
  cfg.rho = 0.5;
  cfg.num_threads = 4;
  cfg.num_regions = 4;
  cfg.initial = init_wave;

  wavebench::bench b(cfg);
  auto fut = std::async(std::launch::async, [&]() { b.run(100000); });
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  b.stop();

  REQUIRE(fut.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
  CHECK(b.steps_done() > 0);
  CHECK(b.steps_done() < 100000);
}

TEST_CASE("S=1: early stop triggers when max|u| < eps_amp") {
  wavebench::config cfg;
  cfg.grid_w = 24;
  cfg.grid_h = 24;
  cfg.rho = 0.5;
  cfg.gamma = 0.2;
  cfg.num_threads = 4;
  cfg.num_regions = 4;
  cfg.eps_amp = 0.05;
  cfg.initial = init_wave;

  wavebench::bench b(cfg);
  b.run(1000);
  CHECK(b.steps_done() > 0);
  CHECK(b.steps_done() < 1000);
  CHECK(b.stats().last_max_amp < 0.05);
}

TEST_CASE("C4: NaN injection throws numerics_error without deadlock") {
  wavebench::config cfg;
  cfg.grid_w = 32;
  cfg.grid_h = 32;
  cfg.rho = 0.5;
  cfg.num_threads = 4;
  cfg.num_regions = 4;
  cfg.initial = init_wave;
  cfg.fault.enabled = true;
  cfg.fault.target_step = 7;
  cfg.fault.target_i = 20;
  cfg.fault.target_j = 18;

  auto fut = std::async(std::launch::async, [&]() {
    wavebench::bench b(cfg);
    b.run(50);
  });

  REQUIRE(fut.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
  try {
    fut.get();
    FAIL("ожидалось исключение numerics_error");
  } catch (const wavebench::numerics_error &ex) {
    CHECK(ex.step() == 7);
    CHECK(ex.i() == 20);
    CHECK(ex.j() == 18);
  }
}

TEST_CASE("snapshots: round-trip WBCH, unknown version error, interval K=16") {
  temp_dir dir("wavebench_snap_test");
  wavebench::config cfg;
  cfg.grid_w = 20;
  cfg.grid_h = 15;
  cfg.rho = 0.5;
  cfg.num_threads = 4;
  cfg.num_regions = 4;
  cfg.snapshot_interval = 16;
  cfg.snapshot_dir = dir.path;
  cfg.initial = init_wave;

  wavebench::bench b(cfg);
  b.run(33);

  CHECK(fs::exists(dir.path / "frame_0016.bin"));
  CHECK(fs::exists(dir.path / "frame_0032.bin"));
  CHECK_FALSE(fs::exists(dir.path / "frame_0033.bin"));

  const fs::path final_path = dir.path / "final.bin";
  b.snapshot(final_path);
  const auto loaded = wavebench::load_snapshot(final_path);
  CHECK(loaded.width == 20);
  CHECK(loaded.height == 15);
  CHECK(loaded.step == 33);
  CHECK(loaded.field == b.field());

  // Неизвестная версия WBCH -> error
  const fs::path bad_path = dir.path / "bad.bin";
  {
    std::ofstream out(bad_path, std::ios::binary);
    const unsigned char hdr[20] = {'W', 'B', 'C', 'H', 2, 0, 0, 0, 1, 0,
                                   0,   0,   1,   0,   0, 0, 0, 0, 0, 0};
    out.write(reinterpret_cast<const char *>(hdr), sizeof(hdr));
  }
  CHECK_THROWS_AS(wavebench::load_snapshot(bad_path), wavebench::error);
}
