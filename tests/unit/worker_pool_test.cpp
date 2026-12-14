
#include <microvm/concurrency/worker_pool.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <future>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

using namespace microvm::concurrency;
using namespace std::chrono_literals;

// ==========================================
// Configuration
// ==========================================

TEST(WorkerPoolTest, RejectsInvalidConfiguration)
{
    auto no_workers = WorkerPool::create({
        .worker_count = 0,
        .queue_capacity = 16
    });

    auto no_capacity = WorkerPool::create({
        .worker_count = 4,
        .queue_capacity = 0
    });

    ASSERT_FALSE(no_workers.has_value());
    ASSERT_FALSE(no_capacity.has_value());

    EXPECT_EQ(
        no_workers.error().code,
        std::errc::invalid_argument
    );

    EXPECT_EQ(
        no_capacity.error().code,
        std::errc::invalid_argument
    );
}

// ==========================================
// Return values and arguments
// ==========================================

TEST(WorkerPoolTest, ReturnsValues)
{
    auto pool = WorkerPool::create();

    ASSERT_TRUE(pool.has_value());

    auto result = (*pool)->submit(
        [](int a, int b) {
            return a + b;
        },
        20,
        22
    );

    ASSERT_TRUE(result.has_value());

    EXPECT_EQ(result->get(), 42);
}

// ==========================================
// Move-only tasks
// ==========================================

TEST(WorkerPoolTest, SupportsMoveOnlyTasks)
{
    auto pool = WorkerPool::create();

    ASSERT_TRUE(pool.has_value());

    auto resource = std::make_unique<int>(42);

    auto result = (*pool)->submit(
        [value = std::move(resource)] {
            return *value;
        }
    );

    ASSERT_TRUE(result.has_value());

    EXPECT_EQ(resource, nullptr);
    EXPECT_EQ(result->get(), 42);

    auto argument_result = (*pool)->submit(
        [](std::unique_ptr<int> value) {
            return *value;
        },
        std::make_unique<int>(100)
    );

    ASSERT_TRUE(argument_result.has_value());

    EXPECT_EQ(argument_result->get(), 100);
}

// ==========================================
// Exception propagation
// ==========================================

TEST(WorkerPoolTest, CapturesTaskExceptions)
{
    auto pool = WorkerPool::create({
        .worker_count = 1,
        .queue_capacity = 4
    });

    ASSERT_TRUE(pool.has_value());

    auto failing = (*pool)->submit(
        []() -> int {
            throw std::runtime_error("Task failure");
        }
    );

    ASSERT_TRUE(failing.has_value());

    EXPECT_THROW(
        failing->get(),
        std::runtime_error
    );

    // Verify the worker survived the exception.
    auto next = (*pool)->submit(
        [] {
            return 123;
        }
    );

    ASSERT_TRUE(next.has_value());

    EXPECT_EQ(next->get(), 123);
}

// ==========================================
// Queue saturation
// ==========================================

TEST(WorkerPoolTest, RejectsWhenQueueIsFull)
{
    auto pool = WorkerPool::create({
        .worker_count = 1,
        .queue_capacity = 1
    });

    ASSERT_TRUE(pool.has_value());

    std::promise<void> release;
    auto gate = release.get_future().share();

    std::promise<void> started;
    auto started_future = started.get_future();

    auto running = (*pool)->submit(
        [
            gate,
            signal = std::move(started)
        ]() mutable {

            signal.set_value();
            gate.wait();

            return 1;
        }
    );

    ASSERT_TRUE(running.has_value());

    ASSERT_EQ(
        started_future.wait_for(3s),
        std::future_status::ready
    );

    auto queued = (*pool)->submit(
        [] {
            return 2;
        }
    );

    ASSERT_TRUE(queued.has_value());

    auto rejected = (*pool)->submit(
        [] {
            return 3;
        }
    );

    EXPECT_FALSE(rejected.has_value());

    if (!rejected) {
        EXPECT_EQ(
            rejected.error().code,
            std::errc::resource_unavailable_try_again
        );
    }

    const auto stats = (*pool)->stats();

    EXPECT_EQ(stats.active, 1U);
    EXPECT_EQ(stats.queued, 1U);

    release.set_value();

    EXPECT_EQ(running->get(), 1);
    EXPECT_EQ(queued->get(), 2);
}

// ==========================================
// Actual parallel worker execution
// ==========================================

TEST(WorkerPoolTest, ExecutesTasksConcurrently)
{
    auto pool = WorkerPool::create({
        .worker_count = 2,
        .queue_capacity = 4
    });

    ASSERT_TRUE(pool.has_value());

    std::promise<void> release;

    auto gate = release.get_future().share();

    std::promise<void> first_started;
    std::promise<void> second_started;

    auto first_ready = first_started.get_future();
    auto second_ready = second_started.get_future();

    auto first = (*pool)->submit(
        [
            gate,
            signal = std::move(first_started)
        ]() mutable {

            signal.set_value();
            gate.wait();
        }
    );

    auto second = (*pool)->submit(
        [
            gate,
            signal = std::move(second_started)
        ]() mutable {

            signal.set_value();
            gate.wait();
        }
    );

    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(second.has_value());

    EXPECT_EQ(
        first_ready.wait_for(3s),
        std::future_status::ready
    );

    EXPECT_EQ(
        second_ready.wait_for(3s),
        std::future_status::ready
    );

    EXPECT_EQ(
        (*pool)->stats().active,
        2U
    );

    release.set_value();

    first->get();
    second->get();
}

// ==========================================
// FIFO execution with a single worker
// ==========================================

TEST(WorkerPoolTest, PreservesFifoOrder)
{
    std::vector<int> execution_order;

    auto pool = WorkerPool::create({
        .worker_count = 1,
        .queue_capacity = 16
    });

    ASSERT_TRUE(pool.has_value());

    for (int i = 0; i < 10; ++i) {

        auto result = (*pool)->submit(
            [&execution_order, i] {
                execution_order.push_back(i);
            }
        );

        ASSERT_TRUE(result.has_value());
    }

    ASSERT_TRUE(
        (*pool)->shutdown().has_value()
    );

    ASSERT_EQ(
        execution_order.size(),
        10U
    );

    for (int i = 0; i < 10; ++i) {
        EXPECT_EQ(
            execution_order[
                static_cast<std::size_t>(i)
            ],
            i
        );
    }
}

// ==========================================
// Concurrent task submissions
// ==========================================

TEST(WorkerPoolTest, SupportsConcurrentProducers)
{
    auto pool = WorkerPool::create({
        .worker_count = 4,
        .queue_capacity = 64
    });

    ASSERT_TRUE(pool.has_value());

    std::vector<
        std::future<microvm::Result<
            std::future<int>
        >>
    > producers;

    for (int i = 0; i < 16; ++i) {

        producers.push_back(
            std::async(
                std::launch::async,
                [instance = pool->get(), i] {

                    return instance->submit(
                        [i] {
                            return i * i;
                        }
                    );
                }
            )
        );
    }

    for (int i = 0; i < 16; ++i) {

        auto result = producers[
            static_cast<std::size_t>(i)
        ].get();

        ASSERT_TRUE(result.has_value());

        EXPECT_EQ(result->get(), i * i);
    }
}

// ==========================================
// Graceful shutdown
// ==========================================

TEST(WorkerPoolTest, DrainCompletesAllAcceptedTasks)
{
    auto pool = WorkerPool::create({
        .worker_count = 4,
        .queue_capacity = 128
    });

    ASSERT_TRUE(pool.has_value());

    std::vector<std::future<int>> futures;

    for (int i = 0; i < 100; ++i) {

        auto result = (*pool)->submit(
            [i] {
                return i;
            }
        );

        ASSERT_TRUE(result.has_value());

        futures.push_back(
            std::move(*result)
        );
    }

    ASSERT_TRUE(
        (*pool)->shutdown(
            ShutdownMode::Drain
        ).has_value()
    );

    for (int i = 0; i < 100; ++i) {

        auto& future = futures[
            static_cast<std::size_t>(i)
        ];

        EXPECT_EQ(
            future.wait_for(0s),
            std::future_status::ready
        );

        EXPECT_EQ(future.get(), i);
    }

    const auto stats = (*pool)->stats();

    EXPECT_EQ(stats.active, 0U);
    EXPECT_EQ(stats.queued, 0U);
    EXPECT_FALSE(stats.accepting);
}

// ==========================================
// Cancellation
// ==========================================

TEST(WorkerPoolTest, CancelPendingAbandonsQueuedTasks)
{
    auto pool = WorkerPool::create({
        .worker_count = 1,
        .queue_capacity = 4
    });

    ASSERT_TRUE(pool.has_value());

    std::promise<void> release;
    auto gate = release.get_future().share();

    std::promise<void> started;
    auto started_future = started.get_future();

    auto running = (*pool)->submit(
        [
            gate,
            signal = std::move(started)
        ]() mutable {

            signal.set_value();

            gate.wait();

            return 42;
        }
    );

    ASSERT_TRUE(running.has_value());

    ASSERT_EQ(
        started_future.wait_for(3s),
        std::future_status::ready
    );

    auto pending = (*pool)->submit(
        [] {
            return 100;
        }
    );

    ASSERT_TRUE(pending.has_value());

    auto shutdown = std::async(
        std::launch::async,
        [instance = pool->get()] {

            return instance->shutdown(
                ShutdownMode::CancelPending
            );
        }
    );

    // The pending future should become ready
    // even while the active worker is blocked.
    const auto pending_status =
        pending->wait_for(3s);

    EXPECT_EQ(
        pending_status,
        std::future_status::ready
    );

    // Release the running task before joining.
    release.set_value();

    ASSERT_TRUE(
        shutdown.get().has_value()
    );

    EXPECT_EQ(running->get(), 42);

    try {
        static_cast<void>(pending->get());

        ADD_FAILURE()
            << "Canceled task unexpectedly executed";

    } catch (const std::future_error& error) {

        EXPECT_EQ(
            error.code(),
            std::make_error_code(
                std::future_errc::broken_promise
            )
        );
    }

    EXPECT_EQ(
        (*pool)->stats().queued,
        0U
    );
}

// ==========================================
// Reject work after shutdown
// ==========================================

TEST(WorkerPoolTest, RejectsSubmissionAfterShutdown)
{
    auto pool = WorkerPool::create();

    ASSERT_TRUE(pool.has_value());

    ASSERT_TRUE(
        (*pool)->shutdown().has_value()
    );

    auto result = (*pool)->submit(
        [] {
            return 42;
        }
    );

    ASSERT_FALSE(result.has_value());

    EXPECT_EQ(
        result.error().code,
        std::errc::operation_canceled
    );
}

// ==========================================
// Prevent self-join deadlock
// ==========================================

TEST(WorkerPoolTest, RejectsShutdownFromWorker)
{
    auto pool = WorkerPool::create();

    ASSERT_TRUE(pool.has_value());

    auto result = (*pool)->submit(
        [instance = pool->get()] {

            return instance->shutdown();
        }
    );

    ASSERT_TRUE(result.has_value());

    auto shutdown_result = result->get();

    ASSERT_FALSE(shutdown_result.has_value());

    EXPECT_EQ(
        shutdown_result.error().code,
        std::errc::resource_deadlock_would_occur
    );

    EXPECT_TRUE(
        (*pool)->stats().accepting
    );
}

// ==========================================
// Concurrent shutdown requests
// ==========================================

TEST(WorkerPoolTest, ConcurrentShutdownIsSafe)
{
    auto pool = WorkerPool::create();

    ASSERT_TRUE(pool.has_value());

    auto first = std::async(
        std::launch::async,
        [instance = pool->get()] {
            return instance->shutdown();
        }
    );

    auto second = std::async(
        std::launch::async,
        [instance = pool->get()] {
            return instance->shutdown();
        }
    );

    EXPECT_TRUE(first.get().has_value());
    EXPECT_TRUE(second.get().has_value());

    EXPECT_FALSE(
        (*pool)->stats().accepting
    );

    EXPECT_TRUE(
        (*pool)->shutdown().has_value()
    );
}
