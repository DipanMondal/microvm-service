
#include <microvm/platform/process_supervisor.hpp>

#include <array>
#include <cerrno>
#include <cstdio>
#include <system_error>
#include <utility>

#include <signal.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>

namespace microvm::platform {

namespace {

constexpr ProcessId WakeEventId = 0;

constexpr int MaxEvents = 64;

// Safety fallback if the shutdown wakeup fails.
// Normal shutdown is woken immediately by eventfd.
constexpr int WaitTimeoutMs = 250;

std::unexpected<Error> failure(
    const char* operation,
    int error)
{
    return std::unexpected(Error{
        operation,
        std::error_code{
            error,
            std::generic_category()
        }
    });
}

} // anonymous namespace

ProcessSupervisor::ProcessSupervisor(
    UniqueFd epoll_fd,
    UniqueFd wake_fd) noexcept

    : epoll_fd_{std::move(epoll_fd)},
      wake_fd_{std::move(wake_fd)}
{
}

ProcessSupervisor::~ProcessSupervisor() noexcept
{
    shutdown();
}

Result<std::unique_ptr<ProcessSupervisor>>
ProcessSupervisor::create()
{
    // -----------------------------------------
    // Create the event multiplexer
    // -----------------------------------------

    UniqueFd epoll_fd{
        ::epoll_create1(EPOLL_CLOEXEC)
    };

    if (!epoll_fd) {
        return failure(
            "epoll_create1",
            errno
        );
    }

    // -----------------------------------------
    // Create the shutdown notification FD
    // -----------------------------------------

    UniqueFd wake_fd{
        ::eventfd(
            0,
            EFD_CLOEXEC | EFD_NONBLOCK
        )
    };

    if (!wake_fd) {
        return failure(
            "eventfd",
            errno
        );
    }

    epoll_event wake_event{};

    wake_event.events = EPOLLIN;
    wake_event.data.u64 = WakeEventId;

    if (::epoll_ctl(
            epoll_fd.get(),
            EPOLL_CTL_ADD,
            wake_fd.get(),
            &wake_event) == -1) {

        return failure(
            "Register eventfd",
            errno
        );
    }

    // -----------------------------------------
    // Construct supervisor
    // -----------------------------------------

    auto supervisor =
        std::unique_ptr<ProcessSupervisor>{
            new ProcessSupervisor{
                std::move(epoll_fd),
                std::move(wake_fd)
            }
        };

    try {
        supervisor->monitor_thread_ =
            std::thread{
                [instance = supervisor.get()] {
                    instance->monitor();
                }
            };

    } catch (const std::system_error& error) {

        return std::unexpected(Error{
            "Create supervisor thread",
            error.code()
        });
    }

    return supervisor;
}

Result<ProcessTicket> ProcessSupervisor::spawn(
    const SpawnConfig& config)
{
    std::lock_guard lock{mutex_};

    if (stopping_) {
        return failure(
            "Supervisor is stopping",
            ECANCELED
        );
    }

    if (next_id_ == WakeEventId) {
        return failure(
            "Process identifier exhausted",
            EOVERFLOW
        );
    }

    // -----------------------------------------
    // Spawn child
    // -----------------------------------------

    auto child = ChildProcess::spawn(config);

    if (!child) {
        return std::unexpected(
            std::move(child.error())
        );
    }

    const ProcessId id = next_id_++;
    const pid_t pid = child->pid();

    std::promise<Result<ProcessExit>> promise;

    auto future = promise.get_future();

    // -----------------------------------------
    // Register child in the ownership map
    // -----------------------------------------

    auto [iterator, inserted] =
        processes_.try_emplace(
            id,
            Entry{
                std::move(*child),
                std::move(promise)
            }
        );

    if (!inserted) {
        return failure(
            "Duplicate process identifier",
            EEXIST
        );
    }

    // -----------------------------------------
    // Register pidfd with epoll
    // -----------------------------------------

    epoll_event event{};

    event.events = EPOLLIN;
    event.data.u64 = id;

    if (::epoll_ctl(
            epoll_fd_.get(),
            EPOLL_CTL_ADD,
            iterator->second.child.pidfd(),
            &event) == -1) {

        const int error = errno;

        // Erasing the entry destroys ChildProcess,
        // terminating and reaping the child.
        processes_.erase(iterator);

        return failure(
            "Register child pidfd",
            error
        );
    }

    return ProcessTicket{
        id,
        pid,
        std::move(future)
    };
}

Result<void> ProcessSupervisor::send_signal(
    ProcessId id,
    int signal)
{
    std::lock_guard lock{mutex_};

    const auto iterator = processes_.find(id);

    if (iterator == processes_.end()) {
        return failure(
            "Unknown process identifier",
            ENOENT
        );
    }

    return iterator->second.child.send_signal(
        signal
    );
}

std::size_t ProcessSupervisor::active_count() const
{
    std::lock_guard lock{mutex_};

    return processes_.size();
}

void ProcessSupervisor::process_event(
    ProcessId id)
{
    std::lock_guard lock{mutex_};

    if (stopping_) {
        return;
    }

    const auto iterator = processes_.find(id);

    if (iterator == processes_.end()) {
        // Stale or already-processed event.
        return;
    }

    auto& entry = iterator->second;

    auto result = entry.child.wait(true);

    if (!result) {
        auto promise = std::move(
            entry.completion
        );

        auto error = std::move(result.error());

        processes_.erase(iterator);

        promise.set_value(
            std::unexpected(std::move(error))
        );

        return;
    }

    if (!result->has_value()) {
        // No exit status available yet.
        return;
    }

    const ProcessExit exit = **result;

    // Move the promise out before removing the record.
    auto promise = std::move(entry.completion);

    // The child has already been reaped.
    // Its pidfd was closed by ChildProcess::wait().
    processes_.erase(iterator);

    promise.set_value(
        Result<ProcessExit>{exit}
    );
}

void ProcessSupervisor::monitor() noexcept
{
    std::exception_ptr failure_state;

    try {
        std::array<epoll_event, MaxEvents> events{};

        while (true) {
            {
                std::lock_guard lock{mutex_};

                if (stopping_) {
                    break;
                }
            }

            const int count = ::epoll_wait(
                epoll_fd_.get(),
                events.data(),
                MaxEvents,
                WaitTimeoutMs
            );

            if (count == -1) {
                const int error = errno;

                if (error == EINTR) {
                    continue;
                }

                throw std::system_error{
                    error,
                    std::generic_category(),
                    "epoll_wait"
                };
            }

            for (int i = 0; i < count; ++i) {

                const auto index =
                    static_cast<std::size_t>(i);

                const ProcessId id =
                    events[index].data.u64;

                if (id == WakeEventId) {
                    // eventfd is used only for shutdown.
                    // The next loop observes stopping_.
                    break;
                }

                process_event(id);
            }
        }

    } catch (...) {
        // Never allow exceptions to escape
        // the monitoring thread.
        failure_state =
            std::current_exception();
    }

    finish_all(failure_state);
}

void ProcessSupervisor::finish_all(
    std::exception_ptr failure_state) noexcept
{
    Registry remaining;

    {
        std::lock_guard lock{mutex_};

        stopping_ = true;

        remaining.swap(processes_);
    }

    // First signal every outstanding child.
    // This avoids serializing their termination.
    for (auto& [id, entry] : remaining) {
        static_cast<void>(id);

        try {
            auto result =
                entry.child.send_signal(SIGKILL);

            if (!result &&
                result.error().code.value() != ESRCH) {

                std::fprintf(
                    stderr,
                    "Supervisor child signal failed: "
                    "errno=%d\n",
                    result.error().code.value()
                );
            }

        } catch (...) {
            // ChildProcess still owns the child.
            // Its destructor remains the fallback.
        }
    }

    // Then collect exit statuses.
    for (auto& [id, entry] : remaining) {
        static_cast<void>(id);

        try {
            auto result = entry.child.wait();

            if (failure_state) {
                entry.completion.set_exception(
                    failure_state
                );

            } else if (!result) {
                entry.completion.set_value(
                    std::unexpected(
                        std::move(result.error())
                    )
                );

            } else if (result->has_value()) {
                entry.completion.set_value(
                    Result<ProcessExit>{**result}
                );

            } else {
                entry.completion.set_value(
                    failure(
                        "Missing child exit status",
                        EPROTO
                    )
                );
            }

        } catch (...) {
            try {
                entry.completion.set_exception(
                    std::current_exception()
                );
            } catch (...) {
                // Promise may already be satisfied.
            }
        }
    }

    // Remaining entries are destroyed here.
    // ChildProcess performs fallback cleanup
    // if a wait operation failed.
}

void ProcessSupervisor::wake() noexcept
{
    const std::uint64_t value = 1;

    ssize_t result{};

    do {
        result = ::write(
            wake_fd_.get(),
            &value,
            sizeof(value)
        );
    } while (result == -1 && errno == EINTR);

    if (result == -1 && errno != EAGAIN) {
        std::fprintf(
            stderr,
            "Supervisor wake failed: errno=%d\n",
            errno
        );
    }
}

void ProcessSupervisor::shutdown() noexcept
{
    // Serialize concurrent shutdown calls.
    std::lock_guard shutdown_lock{
        shutdown_mutex_
    };

    {
        std::lock_guard lock{mutex_};

        stopping_ = true;
    }

    if (monitor_thread_.joinable()) {
        wake();

        monitor_thread_.join();
    }
}

} // namespace microvm::platform
