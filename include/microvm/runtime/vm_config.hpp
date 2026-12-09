#pragma once

#include <microvm/core/error.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace microvm::runtime {

    struct VmConfig {
        std::uint8_t vcpus{1};
        std::uint32_t memory_mib{128};

        std::filesystem::path rootfs;
        std::filesystem::path console_log;

        std::string executable{"/bin/sh"};
        std::string workdir{"/"};

        std::vector<std::string> arguments;

        std::vector<std::string> environment{
            "PATH=/bin:/sbin",
            "HOME=/root",
            "TERM=dumb",
            "LANG=C"
        };

        bool networking_enabled{false};
    };

    [[nodiscard]] Result<void> validate(const VmConfig& config);

} // namespace microvm::runtime
