#include "wavebench/scheme.hpp"

#include "wavebench/error.hpp"

#include <algorithm>
#include <cmath>

namespace wavebench {

void validate_params(const scheme_params &p) {
  if (p.grid_w < 3 || p.grid_h < 3) {
    throw config_error("размеры сетки должны быть не меньше 3x3");
  }
  if (!std::isfinite(p.rho) || p.rho <= 0.0) {
    throw config_error(
        "параметр Куранта rho должен быть положительным конечным числом");
  }
  const double cfl_limit = 1.0 / std::sqrt(2.0);
  if (p.rho > cfl_limit) {
    throw config_error("нарушено условие устойчивости CFL: rho > 1/sqrt(2)");
  }
  if (!std::isfinite(p.gamma) || p.gamma < 0.0) {
    throw config_error("коэффициент затухания gamma должен быть >= 0");
  }
  if (!p.initial) {
    throw config_error("не задана начальная функция initial");
  }
}

void init_fields(const scheme_params &p, std::vector<double> &curr,
                 std::vector<double> &prev) {
  const std::size_t n = p.grid_w * p.grid_h;
  curr.assign(n, 0.0);
  prev.assign(n, 0.0);

  const double denom_x = (p.boundary == boundary_mode::periodic)
                             ? static_cast<double>(p.grid_w)
                             : static_cast<double>(p.grid_w - 1);
  const double denom_y = (p.boundary == boundary_mode::periodic)
                             ? static_cast<double>(p.grid_h)
                             : static_cast<double>(p.grid_h - 1);

  for (std::size_t j = 0; j < p.grid_h; ++j) {
    const double y = static_cast<double>(j) / denom_y;
    for (std::size_t i = 0; i < p.grid_w; ++i) {
      const double x = static_cast<double>(i) / denom_x;
      const std::size_t idx = j * p.grid_w + i;
      if (p.boundary == boundary_mode::dirichlet &&
          (i == 0 || i + 1 == p.grid_w || j == 0 || j + 1 == p.grid_h)) {
        curr[idx] = 0.0;
        prev[idx] = 0.0;
      } else {
        const double v0 = p.initial(x, y);
        curr[idx] = v0;
        prev[idx] = p.initial_prev ? p.initial_prev(x, y) : v0;
      }
    }
  }
}

double sample_node(const std::vector<double> &u, std::size_t gw, std::size_t gh,
                   long long i, long long j, boundary_mode mode) noexcept {
  const auto w = static_cast<long long>(gw);
  const auto h = static_cast<long long>(gh);

  if (mode == boundary_mode::reflecting) {
    if (i < 0) {
      i = -i;
    } else if (i >= w) {
      i = 2 * (w - 1) - i;
    }
    if (j < 0) {
      j = -j;
    } else if (j >= h) {
      j = 2 * (h - 1) - j;
    }
  } else if (mode == boundary_mode::periodic) {
    i = ((i % w) + w) % w;
    j = ((j % h) + h) % h;
  } else {
    // dirichlet: за границей возвращаем 0 (хотя крайние узлы и так не
    // обновляются)
    if (i < 0 || i >= w || j < 0 || j >= h) {
      return 0.0;
    }
  }

  return u[static_cast<std::size_t>(j) * gw + static_cast<std::size_t>(i)];
}

void step_region(const scheme_params &p, const std::vector<double> &curr,
                 const std::vector<double> &prev, std::vector<double> &next,
                 const rect &r) {
  const std::size_t gw = p.grid_w;
  const std::size_t gh = p.grid_h;
  const double rho2 = p.rho * p.rho;
  const double damp = p.gamma * p.rho;

  for (std::size_t j = r.y0; j < r.y1; ++j) {
    for (std::size_t i = r.x0; i < r.x1; ++i) {
      const std::size_t idx = j * gw + i;
      if (p.boundary == boundary_mode::dirichlet &&
          (i == 0 || i + 1 == gw || j == 0 || j + 1 == gh)) {
        next[idx] = 0.0;
        continue;
      }

      const double c = curr[idx];
      const double pr = prev[idx];
      const auto ii = static_cast<long long>(i);
      const auto jj = static_cast<long long>(j);

      const double lap = sample_node(curr, gw, gh, ii + 1, jj, p.boundary) +
                         sample_node(curr, gw, gh, ii - 1, jj, p.boundary) +
                         sample_node(curr, gw, gh, ii, jj + 1, p.boundary) +
                         sample_node(curr, gw, gh, ii, jj - 1, p.boundary) -
                         4.0 * c;

      next[idx] = 2.0 * c - pr + rho2 * lap - damp * (c - pr);
    }
  }
}

double compute_energy(const scheme_params &p, const std::vector<double> &prev,
                      const std::vector<double> &curr,
                      const std::vector<double> &next) {
  const std::size_t gw = p.grid_w;
  const std::size_t gh = p.grid_h;
  const double inv_2dt = 1.0 / (2.0 * p.rho);
  double energy = 0.0;

  for (std::size_t j = 0; j < gh; ++j) {
    for (std::size_t i = 0; i < gw; ++i) {
      const std::size_t idx = j * gw + i;
      const double v = (next[idx] - prev[idx]) * inv_2dt;
      const auto ii = static_cast<long long>(i);
      const auto jj = static_cast<long long>(j);
      const double dx = sample_node(curr, gw, gh, ii + 1, jj, p.boundary) -
                        sample_node(curr, gw, gh, ii - 1, jj, p.boundary);
      const double dy = sample_node(curr, gw, gh, ii, jj + 1, p.boundary) -
                        sample_node(curr, gw, gh, ii, jj - 1, p.boundary);
      energy += 0.5 * v * v + 0.125 * (dx * dx + dy * dy);
    }
  }
  return energy;
}

std::vector<rect> decompose_grid(std::size_t gw, std::size_t gh,
                                 std::size_t num_regions,
                                 decomposition_mode mode) {
  if (num_regions == 0) {
    num_regions = 1;
  }
  std::vector<rect> regions;

  if (mode == decomposition_mode::stripes) {
    const std::size_t count = std::min(num_regions, gh);
    const std::size_t base = gh / count;
    const std::size_t rem = gh % count;
    std::size_t y = 0;
    for (std::size_t k = 0; k < count; ++k) {
      const std::size_t h = base + (k < rem ? 1 : 0);
      regions.push_back(rect{0, y, gw, y + h});
      y += h;
    }
    return regions;
  }

  // G = 1: прямоугольные блоки. Подбираем rx * ry >= num_regions максимально
  // квадратно.
  std::size_t ry =
      static_cast<std::size_t>(std::sqrt(static_cast<double>(num_regions)));
  if (ry == 0) {
    ry = 1;
  }
  while (num_regions % ry != 0 && ry > 1) {
    --ry;
  }
  std::size_t rx = num_regions / ry;

  rx = std::min(rx, gw);
  ry = std::min(ry, gh);

  const std::size_t base_w = gw / rx;
  const std::size_t rem_w = gw % rx;
  const std::size_t base_h = gh / ry;
  const std::size_t rem_h = gh % ry;

  std::size_t y = 0;
  for (std::size_t bj = 0; bj < ry; ++bj) {
    const std::size_t h = base_h + (bj < rem_h ? 1 : 0);
    std::size_t x = 0;
    for (std::size_t bi = 0; bi < rx; ++bi) {
      const std::size_t w = base_w + (bi < rem_w ? 1 : 0);
      regions.push_back(rect{x, y, x + w, y + h});
      x += w;
    }
    y += h;
  }
  return regions;
}

} // namespace wavebench
