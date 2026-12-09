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
  using Result = std::expected<T,Error>;

}
