
#pragma once

#include <microvm/core/error.hpp>

#include <condition_variable>
#include <concepts>
#include <cstddef>
#include <functional>
#include <future>
#include <list>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace microvm::concurrency {

struct WorkerPoolConfig {
    std::size_t worker_count{4};
    std::size_t queue_capacity{64};
};

enum class ShutdownMode {
    Drain,
    CancelPending
};

struct WorkerPoolStats {
    std::size_t worker_count{};
    std::size_t queue_capacity{};
    std::size_t queued{};
    std::size_t active{};
    bool accepting{};
};

class WorkerPool final {
public:
    [[nodiscard]]
    static Result<std::unique_ptr<WorkerPool>>
    create(WorkerPoolConfig config = {});

    ~WorkerPool() noexcept;

    WorkerPool(const WorkerPool&) = delete;
    WorkerPool& operator=(const WorkerPool&) = delete;

    WorkerPool(WorkerPool&&) = delete;
    WorkerPool& operator=(WorkerPool&&) = delete;

    template<class F, class... Args>
        requires std::invocable<
            std::decay_t<F>,
            std::decay_t<Args>...
        >
    [[nodiscard]]
    auto submit(F&& function, Args&&... args)
        -> Result<std::future<std::invoke_result_t<
            std::decay_t<F>,
            std::decay_t<Args>...
        >>>
    {
        using R = std::invoke_result_t<
            std::decay_t<F>,
            std::decay_t<Args>...
        >;

        auto bound = [
            fn = std::decay_t<F>(
                std::forward<F>(function)
            ),

            values = std::tuple<
                std::decay_t<Args>...
            >{
                std::forward<Args>(args)...
            }
        ]() mutable -> R {

            return std::apply(
                [&fn](auto&&... xs) -> R {
                    return std::invoke(
                        std::move(fn),
                        std::forward<decltype(xs)>(xs)...
                    );
                },
                std::move(values)
            );
        };

        std::packaged_task<R()> task{
            std::move(bound)
        };

        auto future = task.get_future();

        auto result = enqueue(Task{
            [task = std::move(task)]() mutable {
                task();
            }
        });

        if (!result) {
            return std::unexpected(
                std::move(result.error())
            );
        }

        return future;
    }

    [[nodiscard]]
    WorkerPoolStats stats() const;

    [[nodiscard]]
    Result<void> shutdown(
        ShutdownMode mode = ShutdownMode::Drain
    );

private:
    using Task = std::move_only_function<void()>;

    explicit WorkerPool(WorkerPoolConfig config);

    [[nodiscard]]
    Result<void> enqueue(Task task);

    void worker_loop(std::stop_token stop);

    inline static thread_local
        WorkerPool* current_pool_{nullptr};

    const WorkerPoolConfig config_;

    mutable std::mutex mutex_;

    std::condition_variable_any work_available_;

    std::mutex shutdown_mutex_;

    std::list<Task> queue_;

    std::size_t active_{0};

    bool accepting_{true};

    std::vector<std::jthread> workers_;
};

} // namespace microvm::concurrency
