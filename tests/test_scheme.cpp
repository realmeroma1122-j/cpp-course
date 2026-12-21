#include "doctest.h"
#include "oracle.hpp"
#include "wavebench/error.hpp"
#include "wavebench/scheme.hpp"

#include <cmath>
#include <numbers>
#include <vector>

namespace {

std::vector<double> run_library(const wavebench::scheme_params &p,
                                std::size_t steps) {
  std::vector<double> curr, prev;
  wavebench::init_fields(p, curr, prev);
  std::vector<double> next(curr.size(), 0.0);

  for (std::size_t s = 0; s < steps; ++s) {
    wavebench::step_region(p, curr, prev, next,
                           wavebench::rect{0, 0, p.grid_w, p.grid_h});
    prev.swap(curr);
    curr.swap(next);
  }
  return curr;
}

double kp_init(double x, double y) {
  return 0.1 * std::sin(std::numbers::pi * x) * std::sin(std::numbers::pi * y);
}

} // namespace

TEST_CASE("config validation rejects invalid params and accepts CFL limit") {
  wavebench::scheme_params p;
  p.grid_w = 12;
  p.grid_h = 9;
  p.initial = kp_init;

  // Валидная граница CFL: rho = 1/sqrt(2)
  p.rho = 1.0 / std::sqrt(2.0);
  CHECK_NOTHROW(wavebench::validate_params(p));

  // Превышение CFL
  p.rho = 1.0 / std::sqrt(2.0) + 1e-6;
  CHECK_THROWS_AS(wavebench::validate_params(p), wavebench::config_error);

  // Невалидные размеры сетки
  p.rho = 0.5;
  p.grid_w = 2;
  CHECK_THROWS_AS(wavebench::validate_params(p), wavebench::config_error);

  // Отсутствие initial
  p.grid_w = 12;
  p.initial = nullptr;
  CHECK_THROWS_AS(wavebench::validate_params(p), wavebench::config_error);
}

TEST_CASE("control run KP (§4.1) matches hand calculations") {
  wavebench::scheme_params p;
  p.grid_w = 12;
  p.grid_h = 9;
  p.rho = 0.5;
  p.gamma = 0.0;
  p.boundary = wavebench::boundary_mode::reflecting;
  p.initial = kp_init;

  std::vector<double> curr, prev;
  wavebench::init_fields(p, curr, prev);
  std::vector<double> next(curr.size(), 0.0);

  auto at = [&](const std::vector<double> &u, std::size_t i, std::size_t j) {
    return u[j * p.grid_w + i];
  };

  CHECK(at(curr, 5, 4) == doctest::Approx(0.098982144188).epsilon(1e-10));
  CHECK(at(curr, 0, 4) == doctest::Approx(0.0).epsilon(1e-12));

  wavebench::step_region(p, curr, prev, next, {0, 0, p.grid_w, p.grid_h});
  prev.swap(curr);
  curr.swap(next);
  CHECK(at(curr, 5, 4) == doctest::Approx(0.093210124481).epsilon(1e-10));
  CHECK(at(curr, 0, 4) == doctest::Approx(0.014086627842).epsilon(1e-10));

  wavebench::step_region(p, curr, prev, next, {0, 0, p.grid_w, p.grid_h});
  prev.swap(curr);
  curr.swap(next);
  CHECK(at(curr, 5, 4) == doctest::Approx(0.082002673162).epsilon(1e-10));
  CHECK(at(curr, 0, 4) == doctest::Approx(0.033858985206).epsilon(1e-10));
}

TEST_CASE("block decomposition matches single-region oracle bit-exact") {
  wavebench::scheme_params p;
  p.grid_w = 16;
  p.grid_h = 12;
  p.rho = 0.5;
  p.gamma = 0.0;
  p.boundary = wavebench::boundary_mode::reflecting;
  p.initial = kp_init;

  const auto expected = reference::run(p, 50);

  std::vector<double> curr, prev;
  wavebench::init_fields(p, curr, prev);
  std::vector<double> next(curr.size(), 0.0);
  const auto regions = wavebench::decompose_grid(
      p.grid_w, p.grid_h, 4, wavebench::decomposition_mode::blocks);

  for (std::size_t s = 0; s < 50; ++s) {
    for (const auto &r : regions) {
      wavebench::step_region(p, curr, prev, next, r);
    }
    prev.swap(curr);
    curr.swap(next);
  }
  CHECK(reference::same_bits(curr, expected));
}

TEST_CASE("boundary modes T=0, T=1, T=2 behave as specified") {
  // T = 0: жёсткая заделка — крайние узлы остаются 0.
  {
    wavebench::scheme_params p;
    p.grid_w = 12;
    p.grid_h = 9;
    p.rho = 0.5;
    p.boundary = wavebench::boundary_mode::dirichlet;
    p.initial = [](double x, double y) {
      return std::sin(std::numbers::pi * x) * std::sin(std::numbers::pi * y);
    };
    const auto u = run_library(p, 10);
    for (std::size_t i = 0; i < p.grid_w; ++i) {
      CHECK(u[i] == 0.0);
      CHECK(u[(p.grid_h - 1) * p.grid_w + i] == 0.0);
    }
    for (std::size_t j = 0; j < p.grid_h; ++j) {
      CHECK(u[j * p.grid_w] == 0.0);
      CHECK(u[j * p.grid_w + (p.grid_w - 1)] == 0.0);
    }
  }

  // T = 1: отражающие — волна у левого края поднимает граничный узел.
  {
    wavebench::scheme_params p;
    p.grid_w = 12;
    p.grid_h = 9;
    p.rho = 0.5;
    p.boundary = wavebench::boundary_mode::reflecting;
    p.initial = kp_init;
    const auto u = run_library(p, 3);
    CHECK(u[4 * p.grid_w] > 0.0);
  }

  // T = 2: периодические — симметричный импульс у края проникает на
  // противоположный край.
  {
    wavebench::scheme_params p;
    p.grid_w = 12;
    p.grid_h = 9;
    p.rho = 0.5;
    p.boundary = wavebench::boundary_mode::periodic;
    p.initial = [](double x, double y) {
      return (x == 0.0 && std::abs(y - 4.0 / 9.0) < 1e-6) ? 1.0 : 0.0;
    };
    const auto u = run_library(p, 1);
    CHECK(u[4 * p.grid_w + (p.grid_w - 1)] > 0.0);
  }
}

TEST_CASE("symmetry and measured energy drift for standing wave H=0") {
  wavebench::scheme_params p;
  p.grid_w = 32;
  p.grid_h = 32;
  p.rho = 0.2;
  p.gamma = 0.0;
  p.boundary = wavebench::boundary_mode::reflecting;
  p.initial = [](double x, double y) {
    return 0.1 * std::cos(std::numbers::pi * x) *
           std::cos(std::numbers::pi * y);
  };

  std::vector<double> curr, prev;
  wavebench::init_fields(p, curr, prev);
  std::vector<double> next(curr.size(), 0.0);

  wavebench::step_region(p, curr, prev, next, {0, 0, p.grid_w, p.grid_h});
  const double e0 = wavebench::compute_energy(p, prev, curr, next);
  prev.swap(curr);
  curr.swap(next);

  double max_rel_drift = 0.0;
  for (std::size_t s = 1; s < 100; ++s) {
    wavebench::step_region(p, curr, prev, next, {0, 0, p.grid_w, p.grid_h});
    const double e = wavebench::compute_energy(p, prev, curr, next);
    const double rel = std::abs(e - e0) / e0;
    if (rel > max_rel_drift) {
      max_rel_drift = rel;
    }
    prev.swap(curr);
    curr.swap(next);
  }
  CHECK(max_rel_drift < 0.10); // фактический дрейф на 32x32, rho=0.2: ~0.067

  // Проверка симметрии после 100 шагов.
  for (std::size_t j = 0; j < p.grid_h; ++j) {
    for (std::size_t i = 0; i < p.grid_w; ++i) {
      const double a = curr[j * p.grid_w + i];
      const double b = curr[j * p.grid_w + (p.grid_w - 1 - i)];
      const double c = curr[(p.grid_h - 1 - j) * p.grid_w + i];
      CHECK(std::abs(a + b) < 1e-12);
      CHECK(std::abs(a + c) < 1e-12);
    }
  }
}

TEST_CASE("energy conservation H=0 over 1000 steps") {
  wavebench::scheme_params p;
  p.grid_w = 32;
  p.grid_h = 32;
  p.rho = 0.2;
  p.gamma = 0.0;
  p.boundary = wavebench::boundary_mode::reflecting;

  const double pi = std::numbers::pi;

  // Дискретная частота первой собственной моды.
  const double omega =
      2.0 * std::asin(p.rho * std::sin(pi / (2.0 * (p.grid_w - 1))));

  // Две ортогональные моды со сдвигом фаз pi/2.
  p.initial = [=](double x, double) { return 0.1 * std::cos(pi * x); };

  p.initial_prev = [=](double x, double y) {
    return 0.1 * (std::cos(pi * x) * std::cos(omega) -
                  std::cos(pi * y) * std::sin(omega));
  };

  std::vector<double> curr, prev;
  wavebench::init_fields(p, curr, prev);
  std::vector<double> next(curr.size(), 0.0);

  double e0 = 0.0;
  double max_rel_drift = 0.0;

  // Измеряем E^0, ..., E^1000.
  for (std::size_t n = 0; n <= 1000; ++n) {
    wavebench::step_region(p, curr, prev, next, {0, 0, p.grid_w, p.grid_h});

    const double energy = wavebench::compute_energy(p, prev, curr, next);

    REQUIRE(std::isfinite(energy));

    if (n == 0) {
      e0 = energy;
      REQUIRE(e0 > 0.0);
    }

    const double drift = std::abs(energy - e0) / e0;

    if (drift > max_rel_drift)
      max_rel_drift = drift;

    prev.swap(curr);
    curr.swap(next);
  }

  CAPTURE(max_rel_drift);
  CHECK(max_rel_drift <= 1e-6);
}
