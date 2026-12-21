#pragma once

#include "wavebench/scheme.hpp"

#include <cstring>
#include <vector>

namespace reference {

using Field = std::vector<double>;

inline bool same_bits(const Field &a, const Field &b) {
  return a.size() == b.size() &&
         (a.empty() ||
          std::memcmp(a.data(), b.data(), a.size() * sizeof(double)) == 0);
}

// Независимая последовательная реализация схемы из §2.
template <class Params> Field run(const Params &p, std::size_t steps) {
  using Mode = wavebench::boundary_mode;

  const auto w = p.grid_w;
  const auto h = p.grid_h;
  const bool wrap = p.boundary == Mode::periodic;

  Field u(w * h), old(w * h);

  auto fixed = [&](auto x, auto y) {
    return p.boundary == Mode::dirichlet &&
           (x == 0 || y == 0 || x + 1 == w || y + 1 == h);
  };

  // Независимая инициализация двух временных слоёв.
  for (std::size_t k = 0; k < u.size(); ++k) {
    if (fixed(k % w, k / w))
      continue;

    double x = double(k % w) / (wrap ? w : w - 1);
    double y = double(k / w) / (wrap ? h : h - 1);

    u[k] = p.initial(x, y);
    old[k] = p.initial_prev ? p.initial_prev(x, y) : u[k];
  }

  // Последовательное вычисление без вызовов step_region.
  for (std::size_t t = 0; t < steps; ++t) {
    for (std::size_t k = 0; k < u.size(); ++k) {
      const auto x = k % w;
      const auto y = k / w;

      if (fixed(x, y))
        continue;

      // Индексы соседей с учётом граничных условий.
      const auto r = x + 1 < w ? k + 1 : (wrap ? k - (w - 1) : k - 1);
      const auto l = x > 0 ? k - 1 : (wrap ? k + w - 1 : k + 1);
      const auto d = y + 1 < h ? k + w : (wrap ? x : k - w);
      const auto a = y > 0 ? k - w : (wrap ? (h - 1) * w + x : k + w);

      const double lap = u[r] + u[l] + u[d] + u[a] - 4.0 * u[k];

      old[k] = 2.0 * u[k] - old[k] + p.rho * p.rho * lap -
               p.gamma * p.rho * (u[k] - old[k]);
    }

    u.swap(old);
  }

  return u;
}

} // namespace reference
