#include <microvm/platform/unique_fd.hpp>

#include <cerrno>
#include <cstdio>
#include <utility>
#include <unistd.h>

namespace microvm::platform {

UniqueFd::UniqueFd(int fd) noexcept : fd_{fd >= 0 ? fd : -1} {}

UniqueFd::~UniqueFd() noexcept {
    reset();
}

UniqueFd::UniqueFd(UniqueFd&& other) noexcept : fd_{std::exchange(other.fd_, -1)} {}

UniqueFd& UniqueFd::operator=(UniqueFd&& other) noexcept {
    if (this != &other) {
        reset(other.release());
    }

    return *this;
}

int UniqueFd::get() const noexcept {
    return fd_;
}

bool UniqueFd::valid() const noexcept {
    return fd_ >= 0;
}

int UniqueFd::release() noexcept {
    return std::exchange(fd_, -1);
}

void UniqueFd::reset(int fd) noexcept {
    const int new_fd = fd >= 0 ? fd : -1;

    if (fd_ == new_fd) {
        return;
    }

    const int old_fd = std::exchange(fd_, new_fd);

    if (old_fd >= 0) {
        const int saved_errno = errno;

        if (::close(old_fd) == -1) {
            const int close_error = errno;

            std::fprintf(
                stderr,
                "close(%d) failed: errno=%d\n",
                old_fd,
                close_error
            );
        }

        errno = saved_errno;
    }
}

UniqueFd::operator bool() const noexcept {
    return valid();
}

} // namespace microvm::platform
