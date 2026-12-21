#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace lablog {

class error : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

class io_error : public error {
public:
  io_error(const std::string &message, int err_code = 0)
      : error(message), err_code_(err_code) {}

  int err_code() const noexcept { return err_code_; }

private:
  int err_code_;
};

class corrupt_error : public error {
public:
  corrupt_error(const std::string &message, std::size_t offset = 0)
      : error(message), offset_(offset) {}

  std::size_t offset() const noexcept { return offset_; }

private:
  std::size_t offset_;
};

class unknown_version : public corrupt_error {
public:
  unknown_version(std::uint32_t version, std::size_t offset = 4)
      : corrupt_error("неизвестная версия формата: " + std::to_string(version),
                      offset),
        version_(version) {}

  std::uint32_t version() const noexcept { return version_; }

private:
  std::uint32_t version_;
};

} // namespace lablog
