
#include <microvm/concurrency/worker_pool.hpp>

#include <exception>
#include <system_error>

namespace microvm::concurrency {

namespace {

std::unexpected<Error> failure(
    const char* operation,
    std::errc code)
{
    return std::unexpected(Error{
        operation,
        std::make_error_code(code)
    });
}

} // anonymous namespace

WorkerPool::WorkerPool(WorkerPoolConfig config)
    : config_{config}
{
}

Result<std::unique_ptr<WorkerPool>>
WorkerPool::create(WorkerPoolConfig config)
{
    if (config.worker_count == 0 ||
        config.queue_capacity == 0) {

        return failure(
            "Invalid worker pool configuration",
            std::errc::invalid_argument
        );
    }

    auto pool = std::unique_ptr<WorkerPool>{
        new WorkerPool{config}
    };

    pool->workers_.reserve(config.worker_count);

    try {
        for (std::size_t i = 0;
             i < config.worker_count;
             ++i) {

            pool->workers_.emplace_back(
                [instance = pool.get()](
                    std::stop_token stop
                ) {
                    instance->worker_loop(stop);
                }
            );
        }

    } catch (const std::system_error& error) {

        return std::unexpected(Error{
            "Create worker thread",
            error.code()
        });
    }

    return pool;
}

WorkerPool::~WorkerPool() noexcept
{
    // A pool must outlive every task running in it.
    if (current_pool_ == this) {
        std::terminate();
    }

    (void)shutdown();
}

Result<void> WorkerPool::enqueue(Task task)
{
    {
        std::lock_guard lock{mutex_};

        if (!accepting_) {
            return failure(
                "Worker pool is closed",
                std::errc::operation_canceled
            );
        }

        if (queue_.size() >= config_.queue_capacity) {
            return failure(
                "Worker queue is full",
                std::errc::resource_unavailable_try_again
            );
        }

        queue_.push_back(std::move(task));
    }

    work_available_.notify_one();

    return {};
}

void WorkerPool::worker_loop(
    std::stop_token stop)
{
    current_pool_ = this;

    while (true) {

        Task task;

        {
            std::unique_lock lock{mutex_};

            const bool ready = work_available_.wait(
                lock,
                stop,
                [this] {
                    return !queue_.empty() ||
                           !accepting_;
                }
            );

            if (!ready || queue_.empty()) {
                break;
            }

            task = std::move(queue_.front());

            queue_.pop_front();

            ++active_;
        }

        // User exceptions are captured by packaged_task.
        // Execute without holding the queue mutex.
        task();

        task = nullptr;

        {
            std::lock_guard lock{mutex_};

            --active_;
        }
    }

    current_pool_ = nullptr;
}

WorkerPoolStats WorkerPool::stats() const
{
    std::lock_guard lock{mutex_};

    return WorkerPoolStats{
        config_.worker_count,
        config_.queue_capacity,
        queue_.size(),
        active_,
        accepting_
    };
}

Result<void> WorkerPool::shutdown(
    ShutdownMode mode)
{
    // Joining the current worker would deadlock.
    if (current_pool_ == this) {
        return failure(
            "Worker cannot join its own pool",
            std::errc::resource_deadlock_would_occur
        );
    }

    // Serialize concurrent shutdown requests.
    std::lock_guard shutdown_lock{
        shutdown_mutex_
    };

    std::list<Task> canceled;

    {
        std::lock_guard lock{mutex_};

        accepting_ = false;

        if (mode == ShutdownMode::CancelPending) {
            canceled.splice(
                canceled.end(),
                queue_
            );
        }
    }

    work_available_.notify_all();

    if (mode == ShutdownMode::CancelPending) {

        for (auto& worker : workers_) {
            worker.request_stop();
        }
    }

    // Abandon queued packaged_tasks outside
    // the queue mutex.
    canceled.clear();

    // Join only after releasing the queue mutex.
    for (auto& worker : workers_) {

        if (worker.joinable()) {
            worker.join();
        }
    }

    return {};
}

} // namespace microvm::concurrency
