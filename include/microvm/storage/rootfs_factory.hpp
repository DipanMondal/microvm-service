
#pragma once

#include <microvm/storage/root_filesystem.hpp>
#include <microvm/storage/rootfs_config.hpp>

namespace microvm::storage {

class RootfsFactory final {
public:
    [[nodiscard]]
    static Result<RootFilesystem> create(
        const RootfsConfig& config
    );
};

} // namespace microvm::storage
