
#include <microvm/storage/root_filesystem.hpp>

#include <cerrno>
#include <cstdio>
#include <utility>

namespace microvm::storage {

namespace fs = std::filesystem;

RootFilesystem::RootFilesystem(
    fs::path directory) noexcept

    : directory_{std::move(directory)}
{
}

RootFilesystem::RootFilesystem(
    RootFilesystem&& other) noexcept
{
    directory_.swap(other.directory_);
}

RootFilesystem::~RootFilesystem() noexcept
{
    const int saved_errno = errno;

    try {
        if (auto result = cleanup(); !result) {
            std::fprintf(
                stderr,
                "Rootfs cleanup failed: %s (error=%d)\n",
                directory_.c_str(),
                result.error().code.value()
            );
        }

    } catch (...) {
        std::fprintf(
            stderr,
            "Rootfs cleanup threw: %s\n",
            directory_.c_str()
        );
    }

    errno = saved_errno;
}

bool RootFilesystem::valid() const noexcept
{
    return !directory_.empty();
}

const fs::path&
RootFilesystem::directory() const noexcept
{
    return directory_;
}

fs::path RootFilesystem::rootfs() const
{
    return valid()
        ? directory_ / "rootfs"
        : fs::path{};
}

fs::path RootFilesystem::console_log() const
{
    return valid()
        ? directory_ / "console.log"
        : fs::path{};
}

Result<void> RootFilesystem::cleanup()
{
    if (!valid()) {
        return {};
    }

    std::error_code ec;

    fs::remove_all(directory_, ec);

    if (ec) {
        return std::unexpected(Error{
            "Remove instance directory",
            ec
        });
    }

    directory_.clear();

    return {};
}

} // namespace microvm::storage
