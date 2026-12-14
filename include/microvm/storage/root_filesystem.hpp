#pragma once

#include <microvm/core/error.hpp>
#include <filesystem>

namespace microvm::storage {

class RootfsFactory;

class RootFilesystem final {
public:
    ~RootFilesystem() noexcept;
    RootFilesystem(const RootFilesystem&) = delete;
    RootFilesystem& operator=(const RootFilesystem&) = delete;
    RootFilesystem(RootFilesystem&& other) noexcept;
    RootFilesystem& operator=(RootFilesystem&&) = delete;

    [[nodiscard]] bool valid() const noexcept;
    [[nodiscard]] const std::filesystem::path& directory() const noexcept;
    [[nodiscard]] std::filesystem::path rootfs() const;
    [[nodiscard]] std::filesystem::path console_log() const;
    // Precondition: no running process uses this instance.
    [[nodiscard]] Result<void> cleanup();
    // Relinquish cleanup ownership without deleting anything.
    // Used only for quarantine / operator recovery.
    [[nodiscard]] std::filesystem::path preserve() noexcept;

private:
    friend class RootfsFactory;
    explicit RootFilesystem(std::filesystem::path directory) noexcept;
    std::filesystem::path directory_;
};

} // namespace microvm::storage
