
#include <microvm/concurrency/worker_pool.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <iomanip>
#include <iostream>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

using namespace microvm::concurrency;

int main()
{
    constexpr std::size_t TaskCount = 50'000;

    constexpr WorkerPoolConfig Config{
        .worker_count = 4,
        .queue_capacity = 1024
    };

    auto pool = WorkerPool::create(Config);

    if (!pool) {
        std::cerr
            << pool.error().operation
            << ": "
            << pool.error().code.message()
            << '\n';

        return 1;
    }

    std::vector<std::future<std::uint64_t>> futures;

    futures.reserve(TaskCount);

    std::size_t rejected_attempts{0};

    using Clock = std::chrono::steady_clock;

    const auto start = Clock::now();

    for (std::size_t i = 0; i < TaskCount;) {

        auto result = (*pool)->submit(
            [value = static_cast<std::uint64_t>(i)] {
                return value * value;
            }
        );

        if (!result) {

            if (result.error().code ==
                std::errc::resource_unavailable_try_again) {

                ++rejected_attempts;

                std::this_thread::yield();

                continue;
            }

            std::cerr
                << result.error().operation
                << '\n';

            return 1;
        }

        futures.push_back(
            std::move(*result)
        );

        ++i;
    }

    const auto submission_end = Clock::now();

    std::uint64_t checksum{0};

    for (auto& future : futures) {
        checksum += future.get();
    }

    auto shutdown = (*pool)->shutdown();

    if (!shutdown) {
        std::cerr
            << shutdown.error().operation
            << '\n';

        return 1;
    }

    const auto end = Clock::now();

    constexpr std::uint64_t n = TaskCount;

    constexpr std::uint64_t expected_checksum =
        n * (n - 1) * (2 * n - 1) / 6;

    if (checksum != expected_checksum) {
        std::cerr << "Invalid task checksum\n";

        return 1;
    }

    const double submission_seconds =
        std::chrono::duration<double>(
            submission_end - start
        ).count();

    const double total_seconds =
        std::chrono::duration<double>(
            end - start
        ).count();

    const double throughput =
        static_cast<double>(TaskCount) /
        total_seconds;

    std::cout
        << std::fixed
        << std::setprecision(3)
        << "========== WORKER POOL BENCHMARK ==========\n"
        << "Workers: "
        << Config.worker_count << '\n'
        << "Queue capacity: "
        << Config.queue_capacity << '\n'
        << "Completed tasks: "
        << TaskCount << '\n'
        << "Rejected submission attempts: "
        << rejected_attempts << '\n'
        << "Submission time: "
        << submission_seconds * 1000.0
        << " ms\n"
        << "Total time: "
        << total_seconds * 1000.0
        << " ms\n"
        << "Throughput: "
        << throughput
        << " tasks/sec\n"
        << "Amortized time per task: "
        << total_seconds * 1'000'000.0 /
            static_cast<double>(TaskCount)
        << " us\n"
        << "Checksum: "
        << checksum << '\n'
        << "BENCHMARK PASSED\n";

    return 0;
}
