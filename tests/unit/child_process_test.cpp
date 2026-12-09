
#include <microvm/platform/child_process.hpp>

#include <gtest/gtest.h>

#include <cerrno>
#include <string>
#include <type_traits>
#include <utility>

#include <signal.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace microvm::platform;

static_assert(
    !std::is_copy_constructible_v<ChildProcess>
);

static_assert(
    !std::is_copy_assignable_v<ChildProcess>
);

static_assert(
    std::is_nothrow_move_constructible_v<ChildProcess>
);

static_assert(
    std::is_nothrow_move_assignable_v<ChildProcess>
);

TEST(ChildProcessTest, SuccessfulExit)
{
    SpawnConfig config;

    config.executable = "/usr/bin/true";

    auto child = ChildProcess::spawn(config);

    ASSERT_TRUE(child.has_value());

    EXPECT_GT(child->pid(), 0);
    EXPECT_GE(child->pidfd(), 0);
    EXPECT_TRUE(child->valid());

    auto result = child->wait();

    ASSERT_TRUE(result.has_value());
    ASSERT_TRUE(result->has_value());

    EXPECT_EQ(
        (**result).kind,
        ExitKind::Exited
    );

    EXPECT_EQ((**result).status, 0);
    EXPECT_TRUE((**result).successful());

    EXPECT_FALSE(child->valid());
}

TEST(ChildProcessTest, NonzeroExit)
{
    SpawnConfig config;

    config.executable = "/bin/sh";
    config.arguments = {"-c", "exit 23"};

    auto child = ChildProcess::spawn(config);

    ASSERT_TRUE(child.has_value());

    auto result = child->wait();

    ASSERT_TRUE(result.has_value());
    ASSERT_TRUE(result->has_value());

    EXPECT_EQ(
        (**result).kind,
        ExitKind::Exited
    );

    EXPECT_EQ((**result).status, 23);
    EXPECT_FALSE((**result).successful());
}

TEST(ChildProcessTest, SignalTermination)
{
    SpawnConfig config;

    config.executable = "/usr/bin/sleep";
    config.arguments = {"30"};

    auto child = ChildProcess::spawn(config);

    ASSERT_TRUE(child.has_value());

    ASSERT_TRUE(
        child->send_signal(SIGKILL).has_value()
    );

    auto result = child->wait();

    ASSERT_TRUE(result.has_value());
    ASSERT_TRUE(result->has_value());

    EXPECT_EQ(
        (**result).kind,
        ExitKind::Signaled
    );

    EXPECT_EQ((**result).status, SIGKILL);

    EXPECT_EQ((**result).shell_status(), 137);
}

TEST(ChildProcessTest, NonblockingWait)
{
    SpawnConfig config;

    config.executable = "/usr/bin/sleep";
    config.arguments = {"30"};

    auto child = ChildProcess::spawn(config);

    ASSERT_TRUE(child.has_value());

    auto result = child->wait(true);

    ASSERT_TRUE(result.has_value());

    EXPECT_FALSE(result->has_value());
    EXPECT_TRUE(child->valid());

    // Destructor cleans up the outstanding child.
}

TEST(ChildProcessTest, MissingExecutable)
{
    SpawnConfig config;

    config.executable =
        "/nonexistent/microvm-executable";

    auto result = ChildProcess::spawn(config);

    ASSERT_FALSE(result.has_value());

    EXPECT_EQ(
        result.error().code.value(),
        ENOENT
    );
}

TEST(ChildProcessTest, MoveTransfersOwnership)
{
    SpawnConfig config;

    config.executable = "/usr/bin/sleep";
    config.arguments = {"30"};

    auto source = ChildProcess::spawn(config);

    ASSERT_TRUE(source.has_value());

    const pid_t original_pid = source->pid();

    const int original_pidfd = source->pidfd();

    ChildProcess destination{
        std::move(*source)
    };

    EXPECT_FALSE(source->valid());

    EXPECT_TRUE(destination.valid());

    EXPECT_EQ(
        destination.pid(),
        original_pid
    );

    EXPECT_EQ(
        destination.pidfd(),
        original_pidfd
    );
}

TEST(ChildProcessTest, DestructorReapsChild)
{
    pid_t pid{-1};

    {
        SpawnConfig config;

        config.executable = "/usr/bin/sleep";
        config.arguments = {"30"};

        auto child = ChildProcess::spawn(config);

        ASSERT_TRUE(child.has_value());

        pid = child->pid();
    }

    int status{};

    errno = 0;

    const auto result = ::waitpid(
        pid,
        &status,
        WNOHANG
    );

    const int error = errno;

    EXPECT_EQ(result, -1);
    EXPECT_EQ(error, ECHILD);
}

TEST(ChildProcessTest, ClosesInheritedDescriptors)
{
    UniqueFd source{
        ::open("/dev/null", O_RDONLY)
    };

    ASSERT_TRUE(source.valid());

    // Deliberately duplicate without FD_CLOEXEC.
    UniqueFd inherited{
        ::fcntl(source.get(), F_DUPFD, 100)
    };

    ASSERT_TRUE(inherited.valid());

    const std::string command =
        "test ! -e /proc/self/fd/" +
        std::to_string(inherited.get());

    SpawnConfig config;

    config.executable = "/bin/sh";
    config.arguments = {"-c", command};

    auto child = ChildProcess::spawn(config);

    ASSERT_TRUE(child.has_value());

    auto result = child->wait();

    ASSERT_TRUE(result.has_value());
    ASSERT_TRUE(result->has_value());

    EXPECT_TRUE((**result).successful());
}
