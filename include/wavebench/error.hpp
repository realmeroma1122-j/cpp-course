#pragma once

#include <cstddef>
#include <stdexcept>
#include <string>

namespace wavebench {

class error : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

class config_error : public error {
public:
  using error::error;
};

class numerics_error : public error {
public:
  numerics_error(const std::string &message, std::size_t region_id,
                 std::size_t step, std::size_t i, std::size_t j)
      : error(message), region_id_(region_id), step_(step), i_(i), j_(j) {}

  std::size_t region_id() const noexcept { return region_id_; }
  std::size_t step() const noexcept { return step_; }
  std::size_t i() const noexcept { return i_; }
  std::size_t j() const noexcept { return j_; }

private:
  std::size_t region_id_;
  std::size_t step_;
  std::size_t i_;
  std::size_t j_;
};

} // namespace wavebench
