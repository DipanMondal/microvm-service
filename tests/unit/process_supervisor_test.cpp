
#include <microvm/platform/process_supervisor.hpp>

#include <gtest/gtest.h>

#include <cerrno>
#include <chrono>
#include <future>
#include <string>
#include <utility>
#include <vector>

#include <signal.h>
#include <sys/wait.h>

using namespace microvm::platform;
using namespace std::chrono_literals;

namespace {

SpawnConfig sleep_config()
{
    SpawnConfig config;

    config.executable = "/usr/bin/sleep";
    config.arguments = {"30"};

    return config;
}

SpawnConfig exit_config(int code)
{
    SpawnConfig config;

    config.executable = "/bin/sh";

    config.arguments = {
        "-c",
        "exit " + std::to_string(code)
    };

    return config;
}

} // anonymous namespace

TEST(ProcessSupervisorTest, Creation)
{
    auto supervisor = ProcessSupervisor::create();

    ASSERT_TRUE(supervisor.has_value());

    EXPECT_EQ(
        (*supervisor)->active_count(),
        0U
    );
}

TEST(ProcessSupervisorTest, TracksNormalExit)
{
    auto supervisor = ProcessSupervisor::create();

    ASSERT_TRUE(supervisor.has_value());

    auto ticket = (*supervisor)->spawn(
        exit_config(23)
    );

    ASSERT_TRUE(ticket.has_value());

    ASSERT_EQ(
        ticket->completion.wait_for(3s),
        std::future_status::ready
    );

    auto result = ticket->completion.get();

    ASSERT_TRUE(result.has_value());

    EXPECT_EQ(result->kind, ExitKind::Exited);
    EXPECT_EQ(result->status, 23);

    EXPECT_EQ(
        (*supervisor)->active_count(),
        0U
    );
}

TEST(ProcessSupervisorTest, SendsTerminationSignal)
{
    auto supervisor = ProcessSupervisor::create();

    ASSERT_TRUE(supervisor.has_value());

    auto ticket = (*supervisor)->spawn(
        sleep_config()
    );

    ASSERT_TRUE(ticket.has_value());

    ASSERT_TRUE(
        (*supervisor)->send_signal(
            ticket->id,
            SIGKILL
        ).has_value()
    );

    ASSERT_EQ(
        ticket->completion.wait_for(3s),
        std::future_status::ready
    );

    auto result = ticket->completion.get();

    ASSERT_TRUE(result.has_value());

    EXPECT_EQ(
        result->kind,
        ExitKind::Signaled
    );

    EXPECT_EQ(result->status, SIGKILL);
}

TEST(ProcessSupervisorTest, TracksMultipleChildren)
{
    auto supervisor = ProcessSupervisor::create();

    ASSERT_TRUE(supervisor.has_value());

    constexpr int ChildCount = 32;

    std::vector<ProcessTicket> tickets;

    tickets.reserve(ChildCount);

    for (int i = 0; i < ChildCount; ++i) {

        auto ticket = (*supervisor)->spawn(
            exit_config(i)
        );

        ASSERT_TRUE(ticket.has_value());

        tickets.push_back(
            std::move(*ticket)
        );
    }

    for (int i = 0; i < ChildCount; ++i) {

        auto& ticket =
            tickets[static_cast<std::size_t>(i)];

        ASSERT_EQ(
            ticket.completion.wait_for(3s),
            std::future_status::ready
        );

        auto result = ticket.completion.get();

        ASSERT_TRUE(result.has_value());

        EXPECT_EQ(result->kind, ExitKind::Exited);

        EXPECT_EQ(result->status, i);
    }

    EXPECT_EQ(
        (*supervisor)->active_count(),
        0U
    );
}

TEST(ProcessSupervisorTest, ConcurrentCallers)
{
    auto supervisor = ProcessSupervisor::create();

    ASSERT_TRUE(supervisor.has_value());

    constexpr int CallerCount = 8;

    std::vector<
        std::future<microvm::Result<ProcessTicket>>
    > requests;

    for (int i = 0; i < CallerCount; ++i) {

        requests.push_back(
            std::async(
                std::launch::async,
                [instance = supervisor->get(), i] {
                    return instance->spawn(
                        exit_config(i)
                    );
                }
            )
        );
    }

    for (int i = 0; i < CallerCount; ++i) {

        auto& request =
            requests[static_cast<std::size_t>(i)];

        auto ticket = request.get();

        ASSERT_TRUE(ticket.has_value());

        ASSERT_EQ(
            ticket->completion.wait_for(3s),
            std::future_status::ready
        );

        auto result = ticket->completion.get();

        ASSERT_TRUE(result.has_value());

        EXPECT_EQ(result->status, i);
    }

    EXPECT_EQ(
        (*supervisor)->active_count(),
        0U
    );
}

TEST(ProcessSupervisorTest, ShutdownReapsChildren)
{
    auto supervisor = ProcessSupervisor::create();

    ASSERT_TRUE(supervisor.has_value());

    auto first = (*supervisor)->spawn(
        sleep_config()
    );

    auto second = (*supervisor)->spawn(
        sleep_config()
    );

    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(second.has_value());

    const pid_t first_pid = first->pid;

    (*supervisor)->shutdown();

    EXPECT_EQ(
        (*supervisor)->active_count(),
        0U
    );

    ASSERT_EQ(
        first->completion.wait_for(0s),
        std::future_status::ready
    );

    ASSERT_EQ(
        second->completion.wait_for(0s),
        std::future_status::ready
    );

    auto first_result = first->completion.get();

    auto second_result = second->completion.get();

    ASSERT_TRUE(first_result.has_value());
    ASSERT_TRUE(second_result.has_value());

    EXPECT_EQ(
        first_result->kind,
        ExitKind::Signaled
    );

    EXPECT_EQ(first_result->status, SIGKILL);

    EXPECT_EQ(
        second_result->kind,
        ExitKind::Signaled
    );

    EXPECT_EQ(second_result->status, SIGKILL);

    int status{};

    errno = 0;

    const auto result = ::waitpid(
        first_pid,
        &status,
        WNOHANG
    );

    const int error = errno;

    EXPECT_EQ(result, -1);
    EXPECT_EQ(error, ECHILD);
}

TEST(ProcessSupervisorTest, RejectsSpawnAfterShutdown)
{
    auto supervisor = ProcessSupervisor::create();

    ASSERT_TRUE(supervisor.has_value());

    (*supervisor)->shutdown();

    auto result = (*supervisor)->spawn(
        exit_config(0)
    );

    ASSERT_FALSE(result.has_value());

    EXPECT_EQ(
        result.error().code.value(),
        ECANCELED
    );

    // Shutdown must be idempotent.
    (*supervisor)->shutdown();
}

TEST(ProcessSupervisorTest, FailedSpawnLeavesNoEntry)
{
    auto supervisor = ProcessSupervisor::create();

    ASSERT_TRUE(supervisor.has_value());

    SpawnConfig config;

    config.executable =
        "/nonexistent/microvm-runner";

    auto result = (*supervisor)->spawn(config);

    ASSERT_FALSE(result.has_value());

    EXPECT_EQ(
        (*supervisor)->active_count(),
        0U
    );
}
