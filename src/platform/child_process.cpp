
#include <microvm/platform/child_process.hpp>

#include <cerrno>
#include <cstdio>
#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <signal.h>
#include <spawn.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

namespace microvm::platform {

namespace {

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

bool contains_null(const std::string& value)
{
    return value.find('\0') != std::string::npos;
}

Result<void> validate_spawn_config(
    const SpawnConfig& config)
{
    if (config.executable.empty() ||
        config.executable.front() != '/' ||
        contains_null(config.executable)) {

        return failure(
            "Invalid executable path",
            EINVAL
        );
    }

    for (const auto& argument : config.arguments) {
        if (contains_null(argument)) {
            return failure(
                "Argument contains embedded null",
                EINVAL
            );
        }
    }

    for (const auto& entry : config.environment) {
        const auto separator = entry.find('=');

        if (contains_null(entry) ||
            separator == std::string::npos ||
            separator == 0) {

            return failure(
                "Invalid environment entry",
                EINVAL
            );
        }
    }

    return {};
}

Result<void> check_sigchld()
{
    struct sigaction action{};

    if (::sigaction(
            SIGCHLD,
            nullptr,
            &action) == -1) {

        return failure(
            "sigaction",
            errno
        );
    }

    if (action.sa_handler == SIG_IGN ||
        (action.sa_flags & SA_NOCLDWAIT) != 0) {

        return failure(
            "Automatic child reaping is enabled",
            EINVAL
        );
    }

    return {};
}

// POSIX spawn does not modify argument strings.
// Their owners must remain alive during the call.
std::vector<char*> make_argv(
    const SpawnConfig& config)
{
    std::vector<char*> result;

    result.reserve(config.arguments.size() + 2);

    result.push_back(
        const_cast<char*>(
            config.executable.c_str()
        )
    );

    for (const auto& argument : config.arguments) {
        result.push_back(
            const_cast<char*>(argument.c_str())
        );
    }

    result.push_back(nullptr);

    return result;
}

std::vector<char*> make_envp(
    const SpawnConfig& config)
{
    std::vector<char*> result;

    result.reserve(config.environment.size() + 1);

    for (const auto& entry : config.environment) {
        result.push_back(
            const_cast<char*>(entry.c_str())
        );
    }

    result.push_back(nullptr);

    return result;
}

// Last-resort ownership cleanup.
//
// If pidfd acquisition failed during spawning,
// the numeric PID is safe only under our exclusive
// child-reaping contract.
void kill_and_reap(pid_t pid, int fd) noexcept
{
    if (pid <= 0) {
        return;
    }

    const int saved_errno = errno;

    int status{};
    pid_t result{};

    // First check whether the child already exited.
    do {
        result = ::waitpid(
            pid,
            &status,
            WNOHANG
        );
    } while (result == -1 && errno == EINTR);

    if (result == 0) {

        long signal_result{};

        if (fd >= 0) {
            signal_result = ::syscall(
                SYS_pidfd_send_signal,
                fd,
                SIGKILL,
                nullptr,
                0
            );
        } else {
            signal_result = ::kill(pid, SIGKILL);
        }

        if (signal_result == -1 &&
            errno != ESRCH) {

            std::fprintf(
                stderr,
                "Child cleanup signal failed: "
                "pid=%ld errno=%d\n",
                static_cast<long>(pid),
                errno
            );
        }

        // Reap the child.
        do {
            result = ::waitpid(
                pid,
                &status,
                0
            );
        } while (result == -1 && errno == EINTR);
    }

    if (result == -1 && errno != ECHILD) {
        std::fprintf(
            stderr,
            "Child cleanup wait failed: "
            "pid=%ld errno=%d\n",
            static_cast<long>(pid),
            errno
        );
    }

    errno = saved_errno;
}

} // anonymous namespace

ChildProcess::ChildProcess(
    pid_t pid,
    UniqueFd pidfd) noexcept

    : pid_{pid},
      pidfd_{std::move(pidfd)}
{
}

ChildProcess::~ChildProcess() noexcept
{
    cleanup();
}

ChildProcess::ChildProcess(
    ChildProcess&& other) noexcept

    : pid_{std::exchange(other.pid_, -1)},
      pidfd_{std::move(other.pidfd_)}
{
}

ChildProcess& ChildProcess::operator=(
    ChildProcess&& other) noexcept
{
    if (this != &other) {
        cleanup();

        pid_ = std::exchange(other.pid_, -1);
        pidfd_ = std::move(other.pidfd_);
    }

    return *this;
}

Result<ChildProcess> ChildProcess::spawn(
    const SpawnConfig& config)
{
    if (auto result = validate_spawn_config(config);
        !result) {

        return std::unexpected(
            std::move(result.error())
        );
    }

    if (auto result = check_sigchld(); !result) {
        return std::unexpected(
            std::move(result.error())
        );
    }

    auto argv = make_argv(config);
    auto envp = make_envp(config);

    // -----------------------------------------
    // Configure child signal state
    // -----------------------------------------

    posix_spawnattr_t attributes{};

    int rc = ::posix_spawnattr_init(
        &attributes
    );

    if (rc != 0) {
        return failure(
            "posix_spawnattr_init",
            rc
        );
    }

    const std::unique_ptr<
        posix_spawnattr_t,
        decltype(&::posix_spawnattr_destroy)
    > attributes_guard{
        &attributes,
        &::posix_spawnattr_destroy
    };

    sigset_t signal_mask{};
    sigset_t signal_defaults{};

    ::sigemptyset(&signal_mask);
    ::sigemptyset(&signal_defaults);

    for (const int signal : {
            SIGINT,
            SIGTERM,
            SIGQUIT,
            SIGHUP,
            SIGPIPE,
            SIGCHLD
        }) {

        ::sigaddset(
            &signal_defaults,
            signal
        );
    }

    rc = ::posix_spawnattr_setsigmask(
        &attributes,
        &signal_mask
    );

    if (rc != 0) {
        return failure(
            "posix_spawnattr_setsigmask",
            rc
        );
    }

    rc = ::posix_spawnattr_setsigdefault(
        &attributes,
        &signal_defaults
    );

    if (rc != 0) {
        return failure(
            "posix_spawnattr_setsigdefault",
            rc
        );
    }

    rc = ::posix_spawnattr_setflags(
        &attributes,
        static_cast<short>(
            POSIX_SPAWN_SETSIGMASK |
            POSIX_SPAWN_SETSIGDEF
        )
    );

    if (rc != 0) {
        return failure(
            "posix_spawnattr_setflags",
            rc
        );
    }

    // -----------------------------------------
    // Prevent inherited descriptor leaks
    // -----------------------------------------

    posix_spawn_file_actions_t actions{};

    rc = ::posix_spawn_file_actions_init(
        &actions
    );

    if (rc != 0) {
        return failure(
            "posix_spawn_file_actions_init",
            rc
        );
    }

    const std::unique_ptr<
        posix_spawn_file_actions_t,
        decltype(&::posix_spawn_file_actions_destroy)
    > actions_guard{
        &actions,
        &::posix_spawn_file_actions_destroy
    };

    // Preserve stdin/stdout/stderr.
    // Close inherited descriptors numbered 3+.
    rc = ::posix_spawn_file_actions_addclosefrom_np(
        &actions,
        3
    );

    if (rc != 0) {
        return failure(
            "posix_spawn_file_actions_addclosefrom_np",
            rc
        );
    }

    // -----------------------------------------
    // Spawn host process
    // -----------------------------------------

    pid_t child_pid{-1};

    rc = ::posix_spawn(
        &child_pid,
        config.executable.c_str(),
        &actions,
        &attributes,
        argv.data(),
        envp.data()
    );

    if (rc != 0) {
        return failure(
            "posix_spawn",
            rc
        );
    }

    // -----------------------------------------
    // Acquire stable process descriptor
    // -----------------------------------------

    const long raw_pidfd = ::syscall(
        SYS_pidfd_open,
        child_pid,
        0
    );

    if (raw_pidfd == -1) {
        const int error = errno;

        // Spawning succeeded, so we still own
        // a child that must be cleaned up.
        kill_and_reap(child_pid, -1);

        return failure(
            "pidfd_open",
            error
        );
    }

    return ChildProcess{
        child_pid,
        UniqueFd{
            static_cast<int>(raw_pidfd)
        }
    };
}

pid_t ChildProcess::pid() const noexcept
{
    return pid_;
}

int ChildProcess::pidfd() const noexcept
{
    return pidfd_.get();
}

bool ChildProcess::valid() const noexcept
{
    return pid_ > 0 && pidfd_.valid();
}

Result<void> ChildProcess::send_signal(
    int signal) const
{
    if (!valid()) {
        return failure(
            "Invalid child process",
            EINVAL
        );
    }

    const long result = ::syscall(
        SYS_pidfd_send_signal,
        pidfd_.get(),
        signal,
        nullptr,
        0
    );

    if (result == -1) {
        return failure(
            "pidfd_send_signal",
            errno
        );
    }

    return {};
}

Result<std::optional<ProcessExit>>
ChildProcess::wait(bool nonblocking)
{
    if (!valid()) {
        return failure(
            "Invalid child process",
            EINVAL
        );
    }

    siginfo_t information{};

    const int options =
        WEXITED |
        (nonblocking ? WNOHANG : 0);

    int rc{};

    do {
        rc = ::waitid(
            P_PIDFD,
            static_cast<id_t>(pidfd_.get()),
            &information,
            options
        );
    } while (rc == -1 && errno == EINTR);

    if (rc == -1) {
        const int error = errno;

        if (error == ECHILD) {
            // No longer a waitable child.
            pid_ = -1;
            pidfd_.reset();
        }

        return failure(
            "waitid",
            error
        );
    }

    if (information.si_pid == 0) {
        // Nonblocking wait: child still running.
        return std::optional<ProcessExit>{};
    }

    // Successful waitid without WNOWAIT
    // has reaped the child.
    pid_ = -1;
    pidfd_.reset();

    ProcessExit exit{};

    switch (information.si_code) {
        case CLD_EXITED:
            exit.kind = ExitKind::Exited;
            break;

        case CLD_KILLED:
            exit.kind = ExitKind::Signaled;
            break;

        case CLD_DUMPED:
            exit.kind = ExitKind::CoreDumped;
            break;

        default:
            return failure(
                "Unexpected child termination state",
                EPROTO
            );
    }

    exit.status = information.si_status;

    return std::optional<ProcessExit>{exit};
}

void ChildProcess::cleanup() noexcept
{
    const pid_t old_pid =
        std::exchange(pid_, -1);

    if (old_pid > 0) {
        kill_and_reap(
            old_pid,
            pidfd_.get()
        );
    }

    pidfd_.reset();
}

} // namespace microvm::platform
