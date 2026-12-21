#include "wavebench/bench.hpp"

#include "wavebench/error.hpp"

#include <algorithm>
#include <barrier>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <thread>

namespace wavebench {

namespace {

constexpr char kMagic[4] = {'W', 'B', 'C', 'H'};
constexpr std::uint32_t kVersion = 1;

void write_u32_le(std::ostream &out, std::uint32_t v) {
  const unsigned char b[4] = {
      static_cast<unsigned char>(v & 0xFFu),
      static_cast<unsigned char>((v >> 8) & 0xFFu),
      static_cast<unsigned char>((v >> 16) & 0xFFu),
      static_cast<unsigned char>((v >> 24) & 0xFFu),
  };
  out.write(reinterpret_cast<const char *>(b), 4);
}

std::uint32_t read_u32_le(std::istream &in) {
  unsigned char b[4]{};
  in.read(reinterpret_cast<char *>(b), 4);
  if (!in) {
    throw error("неожиданный конец файла кадра WBCH");
  }
  return static_cast<std::uint32_t>(b[0]) |
         (static_cast<std::uint32_t>(b[1]) << 8) |
         (static_cast<std::uint32_t>(b[2]) << 16) |
         (static_cast<std::uint32_t>(b[3]) << 24);
}

void write_double_le(std::ostream &out, double v) {
  std::uint64_t bits = 0;
  std::memcpy(&bits, &v, sizeof(bits));
  unsigned char b[8]{};
  for (int k = 0; k < 8; ++k) {
    b[k] = static_cast<unsigned char>((bits >> (8 * k)) & 0xFFu);
  }
  out.write(reinterpret_cast<const char *>(b), 8);
}

double read_double_le(std::istream &in) {
  unsigned char b[8]{};
  in.read(reinterpret_cast<char *>(b), 8);
  if (!in) {
    throw error("обрезаны данные кадра WBCH");
  }
  std::uint64_t bits = 0;
  for (int k = 0; k < 8; ++k) {
    bits |= static_cast<std::uint64_t>(b[k]) << (8 * k);
  }
  double v = 0.0;
  std::memcpy(&v, &bits, sizeof(v));
  return v;
}

std::string frame_filename(std::size_t step_num) {
  std::ostringstream oss;
  oss << "frame_" << std::setw(4) << std::setfill('0') << step_num << ".bin";
  return oss.str();
}

} // namespace

snapshot_data load_snapshot(const std::filesystem::path &file) {
  std::ifstream in(file, std::ios::binary);
  if (!in) {
    throw error("не удалось открыть файл кадра: " + file.string());
  }

  char magic[4]{};
  in.read(magic, 4);
  if (!in || std::memcmp(magic, kMagic, 4) != 0) {
    throw error("неверная магия файла кадра WBCH");
  }

  const std::uint32_t ver = read_u32_le(in);
  if (ver != kVersion) {
    throw error("неизвестная версия файла кадра: " + std::to_string(ver));
  }

  snapshot_data snap;
  snap.width = read_u32_le(in);
  snap.height = read_u32_le(in);
  snap.step = read_u32_le(in);

  const std::size_t count = static_cast<std::size_t>(snap.width) *
                            static_cast<std::size_t>(snap.height);
  snap.field.resize(count);
  for (std::size_t k = 0; k < count; ++k) {
    snap.field[k] = read_double_le(in);
  }
  return snap;
}

bench::bench(config cfg) : cfg_(std::move(cfg)) {
  params_.grid_w = cfg_.grid_w;
  params_.grid_h = cfg_.grid_h;
  params_.rho = cfg_.rho;
  params_.gamma = cfg_.gamma;
  params_.boundary = cfg_.boundary;
  params_.initial = cfg_.initial;
  params_.initial_prev = cfg_.initial_prev;

  validate_params(params_);

  if (cfg_.num_threads == 0) {
    throw config_error("число потоков должно быть >= 1");
  }
  if (cfg_.num_regions == 0) {
    throw config_error("число областей должно быть >= 1");
  }
  if (cfg_.eps_amp.has_value() &&
      (!std::isfinite(*cfg_.eps_amp) || *cfg_.eps_amp < 0.0)) {
    throw config_error("порог eps_amp должен быть конечным числом >= 0");
  }

  regions_ = decompose_grid(cfg_.grid_w, cfg_.grid_h, cfg_.num_regions,
                            cfg_.decomposition);
  init_fields(params_, curr_, prev_);
  next_.assign(curr_.size(), 0.0);

  if (!cfg_.snapshot_dir.empty()) {
    std::error_code ec;
    std::filesystem::create_directories(cfg_.snapshot_dir, ec);
    if (ec) {
      throw error("не удалось создать каталог снимков: " + ec.message());
    }
  }
}

void bench::ensure_not_running() const {
  if (running_.load(std::memory_order_acquire)) {
    throw error("операция недопустима во время активного run()");
  }
}

void bench::write_snapshot_file(const std::filesystem::path &file,
                                const std::vector<double> &data,
                                std::size_t step_num) const {
  std::ofstream out(file, std::ios::binary | std::ios::trunc);
  if (!out) {
    throw error("не удалось открыть файл для записи кадра: " + file.string());
  }
  out.write(kMagic, 4);
  write_u32_le(out, kVersion);
  write_u32_le(out, static_cast<std::uint32_t>(cfg_.grid_w));
  write_u32_le(out, static_cast<std::uint32_t>(cfg_.grid_h));
  write_u32_le(out, static_cast<std::uint32_t>(step_num));
  for (double v : data) {
    write_double_le(out, v);
  }
  if (!out) {
    throw error("ошибка записи файла кадра: " + file.string());
  }
}

void bench::snapshot(const std::filesystem::path &file) const {
  ensure_not_running();
  write_snapshot_file(file, curr_, steps_done_);
}

const std::vector<double> &bench::field() const {
  ensure_not_running();
  return curr_;
}

std::size_t bench::steps_done() const noexcept { return steps_done_; }

bench::metrics bench::stats() const {
  ensure_not_running();
  return metrics{steps_done_, cfg_.num_threads, last_energy_, last_max_amp_};
}

void bench::stop() noexcept {
  stop_requested_.store(true, std::memory_order_release);
}

void bench::run(std::size_t max_steps) {
  if (max_steps == 0) {
    return;
  }

  bool expected = false;
  if (!running_.compare_exchange_strong(expected, true,
                                        std::memory_order_acq_rel)) {
    throw error("run() уже выполняется");
  }

  struct running_guard {
    std::atomic<bool> &flag;
    ~running_guard() { flag.store(false, std::memory_order_release); }
  } guard{running_};

  stop_requested_.store(false, std::memory_order_release);

  const std::size_t n_regions = regions_.size();
  const std::size_t n_threads = std::min(cfg_.num_threads, n_regions);

  // Распределение областей между потоками (C8: областей может быть
  // больше/меньше потоков).
  std::vector<std::vector<std::size_t>> thread_regions(n_threads);
  for (std::size_t r = 0; r < n_regions; ++r) {
    thread_regions[r % n_threads].push_back(r);
  }

  // Пер-поточные результаты редукции без атомиков на поле (C3).
  std::vector<double> local_max(n_threads, 0.0);
  std::atomic<bool> abort_flag{false};
  std::atomic<bool> has_numerics_err{false};
  std::size_t err_region = 0;
  std::size_t err_step = 0;
  std::size_t err_i = 0;
  std::size_t err_j = 0;

  std::size_t done_in_run = 0;
  const std::size_t start_step = steps_done_;
  std::string snapshot_err_msg;

  // Барьер между шагами (C2, C3): completion-функция выполняется ровно одним
  // потоком, когда все рабочие потоки закончили текущий шаг.
  std::barrier sync_point(
      static_cast<std::ptrdiff_t>(n_threads), [&]() noexcept {
        // 1. Проверяем, не было ли численной аварии (NaN/Inf).
        if (has_numerics_err.load(std::memory_order_acquire)) {
          abort_flag.store(true, std::memory_order_release);
          return;
        }

        // 2. Вычисляем энергию (если нужно) и максимум амплитуды.
        double max_amp = 0.0;
        for (double m : local_max) {
          if (m > max_amp) {
            max_amp = m;
          }
        }
        last_max_amp_ = max_amp;
        last_energy_ = compute_energy(params_, prev_, curr_, next_);

        // 3. Ротация слоёв: теперь curr_ содержит новый завершённый шаг.
        prev_.swap(curr_);
        curr_.swap(next_);
        ++done_in_run;
        const std::size_t current_step = start_step + done_in_run;
        steps_done_ = current_step;
        if (cfg_.test_gate && current_step == 1) {
          cfg_.test_gate->ready.release();
          cfg_.test_gate->resume.acquire();
        }

        // 4. Снимок кадра каждые K шагов — строго вне параллельной части шага
        // (§3.3).
        if (cfg_.snapshot_interval > 0 && !cfg_.snapshot_dir.empty() &&
            (current_step % cfg_.snapshot_interval == 0)) {
          try {
            write_snapshot_file(cfg_.snapshot_dir /
                                    frame_filename(current_step),
                                curr_, current_step);
          } catch (const std::exception &ex) {
            snapshot_err_msg = ex.what();
            abort_flag.store(true, std::memory_order_release);
            return;
          }
        }

        // 5. Критерии останова: кнопка stop(), порог S=1 или лимит шагов.
        if (done_in_run >= max_steps ||
            stop_requested_.load(std::memory_order_acquire) ||
            (cfg_.eps_amp.has_value() && max_amp < *cfg_.eps_amp)) {
          abort_flag.store(true, std::memory_order_release);
        }
      });

  auto worker = [&](std::size_t tid) {
    std::size_t local_step = 0;
    while (!abort_flag.load(std::memory_order_acquire)) {
      ++local_step;
      const std::size_t global_step = start_step + local_step;
      double my_max = 0.0;

      for (std::size_t rid : thread_regions[tid]) {
        const rect &r = regions_[rid];
        step_region(params_, curr_, prev_, next_, r);

        // Инъекция NaN для теста аварии (C4).
        if (cfg_.fault.enabled && global_step == cfg_.fault.target_step &&
            cfg_.fault.target_i >= r.x0 && cfg_.fault.target_i < r.x1 &&
            cfg_.fault.target_j >= r.y0 && cfg_.fault.target_j < r.y1) {
          next_[cfg_.fault.target_j * cfg_.grid_w + cfg_.fault.target_i] =
              std::numeric_limits<double>::quiet_NaN();
        }

        // Проверка конечности значений и подсчёт локального максимума
        // амплитуды.
        for (std::size_t j = r.y0; j < r.y1; ++j) {
          for (std::size_t i = r.x0; i < r.x1; ++i) {
            const double val = next_[j * cfg_.grid_w + i];
            if (!std::isfinite(val)) {
              bool was_set = false;
              if (has_numerics_err.compare_exchange_strong(
                      was_set, true, std::memory_order_acq_rel)) {
                err_region = rid;
                err_step = global_step;
                err_i = i;
                err_j = j;
              }
            } else {
              const double av = std::abs(val);
              if (av > my_max) {
                my_max = av;
              }
            }
          }
        }
      }

      local_max[tid] = my_max;
      // Барьер: гарантирует завершение записи next_ всеми потоками до ротации.
      sync_point.arrive_and_wait();
    }
  };

  {
    std::vector<std::jthread> pool;
    pool.reserve(n_threads > 0 ? n_threads - 1 : 0);
    for (std::size_t tid = 1; tid < n_threads; ++tid) {
      pool.emplace_back(worker, tid);
    }
    worker(0);
    // pool join'ится автоматически (RAII).
  }

  if (has_numerics_err.load(std::memory_order_acquire)) {
    throw numerics_error(
        "численная авария (NaN/Inf) в области " + std::to_string(err_region) +
            " на шаге " + std::to_string(err_step) + " в узле (" +
            std::to_string(err_i) + ", " + std::to_string(err_j) + ")",
        err_region, err_step, err_i, err_j);
  }
  if (!snapshot_err_msg.empty()) {
    throw error(snapshot_err_msg);
  }
}

} // namespace wavebench
