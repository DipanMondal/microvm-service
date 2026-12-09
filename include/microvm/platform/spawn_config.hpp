
#pragma once

#include <string>
#include <vector>

namespace microvm::platform {

struct SpawnConfig {
    std::string executable;

    std::vector<std::string> arguments;

    std::vector<std::string> environment{
        "PATH=/usr/local/bin:/usr/bin:/bin",
        "LANG=C"
    };
};

} // namespace microvm::platform
