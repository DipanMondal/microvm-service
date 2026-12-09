
#pragma once

#include <microvm/core/error.hpp>
#include <microvm/platform/child_process.hpp>
#include <microvm/platform/unique_fd.hpp>

#include <cstddef>
#include <cstdint>
#include <exception>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace microvm::platform {

using ProcessId = std::uint64_t;

struct ProcessTicket {
    ProcessId id{0};

    pid_t pid{-1};

    std::future<Result<ProcessExit>> completion;
};

class ProcessSupervisor final {
public:
    [[nodiscard]]
    static Result<std::unique_ptr<ProcessSupervisor>>
    create();

    ~ProcessSupervisor() noexcept;

    ProcessSupervisor(const ProcessSupervisor&) = delete;

    ProcessSupervisor& operator=(
        const ProcessSupervisor&
    ) = delete;

    ProcessSupervisor(ProcessSupervisor&&) = delete;

    ProcessSupervisor& operator=(
        ProcessSupervisor&&
    ) = delete;

    [[nodiscard]] Result<ProcessTicket> spawn(
        const SpawnConfig& config
    );

    [[nodiscard]] Result<void> send_signal(
        ProcessId id,
        int signal
    );

    [[nodiscard]] std::size_t active_count() const;

    void shutdown() noexcept;

private:
    struct Entry {
        ChildProcess child;

        std::promise<Result<ProcessExit>> completion;
    };

    using Registry =
        std::unordered_map<ProcessId, Entry>;

    ProcessSupervisor(
        UniqueFd epoll_fd,
        UniqueFd wake_fd
    ) noexcept;

    void monitor() noexcept;

    void process_event(ProcessId id);

    void finish_all(
        std::exception_ptr failure
    ) noexcept;

    void wake() noexcept;

    UniqueFd epoll_fd_;
    UniqueFd wake_fd_;

    mutable std::mutex mutex_;
    std::mutex shutdown_mutex_;

    Registry processes_;

    ProcessId next_id_{1};

    bool stopping_{false};

    std::thread monitor_thread_;
};

} // namespace microvm::platform

