#pragma once

#include <expected>
#include <string>
#include <system_error>

namespace microvm {

  struct Error {
    std::string operation;
    std::error_code code;
  };

  template<typename T>
  using Result<T> = std::expected<T,Error>;

}
