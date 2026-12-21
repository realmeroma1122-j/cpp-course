#pragma once

#include "wavebench/scheme.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <semaphore>
#include <vector>

namespace wavebench {

// Хук для детерминированной инъекции NaN в тестах (§5.1.12).
struct fault_hook {
  std::size_t target_step = 0; // 1-индексированный шаг
  std::size_t target_i = 0;
  std::size_t target_j = 0;
  bool enabled = false;
};

struct step_gate {
  std::binary_semaphore ready{0}, resume{0};
};

struct config {
  std::size_t grid_w = 256;
  std::size_t grid_h = 256;
  double rho = 0.5;
  double gamma = 0.0;                                 // H = 0 (вариант 7)
  boundary_mode boundary = boundary_mode::reflecting; // T = 1
  decomposition_mode decomposition = decomposition_mode::blocks; // G = 1
  field_fn initial;
  field_fn initial_prev;

  std::size_t num_threads = 4; // W = 0: фиксированно 4 (поддерживается >= 1)
  std::size_t num_regions = 4; // может отличаться от num_threads (C8)

  std::optional<double> eps_amp; // S = 1: ранний останов при max|u| < eps_amp
  std::size_t snapshot_interval = 16; // K = 16 (0 — отключить автоснимки)
  std::filesystem::path snapshot_dir; // если пусто — автоснимки не пишутся

  fault_hook fault{};
  step_gate *test_gate = nullptr;
};

struct snapshot_data {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t step = 0;
  std::vector<double> field;
};

// Чтение файла кадра WBCH (§3.4). Бросает error при неверной
// магии/версии/размере.
snapshot_data load_snapshot(const std::filesystem::path &file);

class bench {
public:
  struct metrics {
    std::size_t steps = 0;
    std::size_t threads = 0;
    double last_energy = 0.0;
    double last_max_amp = 0.0;
  };

  explicit bench(config cfg);

  void run(std::size_t max_steps);
  void stop() noexcept;

  // Допустимо только вне активного run() (C6).
  void snapshot(const std::filesystem::path &file) const;
  const std::vector<double> &field() const;

  std::size_t steps_done() const noexcept;
  metrics stats() const;

private:
  void ensure_not_running() const;
  void write_snapshot_file(const std::filesystem::path &file,
                           const std::vector<double> &data,
                           std::size_t step_num) const;

  config cfg_;
  scheme_params params_;
  std::vector<rect> regions_;

  std::vector<double> prev_;
  std::vector<double> curr_;
  std::vector<double> next_;

  std::size_t steps_done_ = 0;
  double last_energy_ = 0.0;
  double last_max_amp_ = 0.0;

  std::atomic<bool> stop_requested_{false};
  std::atomic<bool> running_{false};
};

} // namespace wavebench
