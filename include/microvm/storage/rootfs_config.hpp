
#pragma once

#include <filesystem>
#include <string>

namespace microvm::storage {

struct RootfsConfig {
    std::filesystem::path base_directory;

    std::filesystem::path busybox_binary;

    std::string workload_script;
};

} // namespace microvm::storage
