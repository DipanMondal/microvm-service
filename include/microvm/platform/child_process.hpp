
#pragma once

#include <microvm/core/error.hpp>
#include <microvm/platform/unique_fd.hpp>
#include <microvm/platform/spawn_config.hpp>
#include <microvm/platform/process_exit.hpp>

#include <optional>

#include <sys/types.h>

namespace microvm::platform {

class ChildProcess final {
public:
    [[nodiscard]] static Result<ChildProcess> spawn(
        const SpawnConfig& config
    );

    ~ChildProcess() noexcept;

    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;

    ChildProcess(ChildProcess&& other) noexcept;
    ChildProcess& operator=(ChildProcess&& other) noexcept;

    [[nodiscard]] pid_t pid() const noexcept;

    [[nodiscard]] int pidfd() const noexcept;

    [[nodiscard]] bool valid() const noexcept;

    [[nodiscard]] Result<void> send_signal(
        int signal
    ) const;

    [[nodiscard]] Result<std::optional<ProcessExit>>
    wait(bool nonblocking = false);

private:
    ChildProcess(
        pid_t pid,
        UniqueFd pidfd
    ) noexcept;

    void cleanup() noexcept;

    pid_t pid_{-1};

    UniqueFd pidfd_;
};

} // namespace microvm::platform
