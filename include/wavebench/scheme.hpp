#pragma once

#include <cstddef>
#include <functional>
#include <vector>

namespace wavebench {

enum class boundary_mode : int {
  dirichlet = 0,  // T = 0: жёсткая заделка (u = 0 на границе)
  reflecting = 1, // T = 1: отражающие (∂u/∂n = 0)
  periodic = 2    // T = 2: периодические (тор)
};

enum class decomposition_mode : int {
  stripes = 0, // G = 0: горизонтальные полосы
  blocks = 1   // G = 1: прямоугольные блоки (вариант 7)
};

struct rect {
  std::size_t x0 = 0;
  std::size_t y0 = 0;
  std::size_t x1 = 0; // не включая
  std::size_t y1 = 0; // не включая
};

using field_fn = std::function<double(double x, double y)>;

struct scheme_params {
  std::size_t grid_w = 256;
  std::size_t grid_h = 256;
  double rho = 0.5;
  double gamma = 0.0; // H = 0 (вариант 7)
  boundary_mode boundary = boundary_mode::reflecting;
  field_fn initial;
  field_fn initial_prev;
};

void validate_params(const scheme_params &p);

// Инициализация слоёв u^0 и u^{-1}.
void init_fields(const scheme_params &p, std::vector<double> &curr,
                 std::vector<double> &prev);

// Чтение узла с учётом краевого условия T.
double sample_node(const std::vector<double> &u, std::size_t gw, std::size_t gh,
                   long long i, long long j, boundary_mode mode) noexcept;

// Один шаг явной схемы «крест» внутри прямоугольной области r.
// Не модифицирует curr/prev — безопасно для параллельного вызова по разным r.
void step_region(const scheme_params &p, const std::vector<double> &curr,
                 const std::vector<double> &prev, std::vector<double> &next,
                 const rect &r);

// Энергия возбуждения (для тестов и метрик).
double compute_energy(const scheme_params &p, const std::vector<double> &prev,
                      const std::vector<double> &curr,
                      const std::vector<double> &next);

// Разбиение сетки на области по режиму G (0 — полосы, 1 — блоки).
std::vector<rect> decompose_grid(std::size_t gw, std::size_t gh,
                                 std::size_t num_regions,
                                 decomposition_mode mode);

} // namespace wavebench
