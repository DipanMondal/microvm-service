#pragma once

#include <microvm/concurrency/worker_pool.hpp>
#include <microvm/platform/process_supervisor.hpp>
#include <microvm/service/resource_manager.hpp>
#include <microvm/storage/root_filesystem.hpp>

#include <chrono>
#include <cstddef>
#include <system_error>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace microvm::service {

using VmId = std::uint64_t;

enum class VmState {
    Queued, Provisioning, Starting, Stopping, Cleaning,
    Exited, Failed, Canceled, Quarantined
};

[[nodiscard]] constexpr bool terminal(VmState state) noexcept
{
    return state == VmState::Exited || state == VmState::Failed ||
           state == VmState::Canceled || state == VmState::Quarantined;
}

struct CreateVmRequest {
    VmResources resources{};
    std::string workload_script;
};

struct VmManagerConfig {
    std::filesystem::path instance_base;
    std::filesystem::path busybox_binary;
    std::filesystem::path runner_binary;
    ResourceLimits limits{};
    concurrency::WorkerPoolConfig workers{};
    std::size_t max_records{256};
};

struct VmInfo {
    VmId id{};
    VmState state{VmState::Queued};
    VmResources resources{};
    pid_t pid{-1}; // Historical PID, never use for signaling.
    std::optional<platform::ProcessExit> exit;
    std::error_code error;
    std::filesystem::path retained_directory;
};

class VmManager final {
public:
    [[nodiscard]] static Result<std::unique_ptr<VmManager>>
    create(VmManagerConfig config);

    ~VmManager() noexcept;
    VmManager(const VmManager&) = delete;
    VmManager& operator=(const VmManager&) = delete;
    VmManager(VmManager&&) = delete;
    VmManager& operator=(VmManager&&) = delete;

    [[nodiscard]] Result<VmId> create_vm(CreateVmRequest request);
    [[nodiscard]] Result<void> stop(VmId id);
    [[nodiscard]] Result<VmInfo> inspect(VmId id) const;
    [[nodiscard]] std::vector<VmInfo> list() const;
    [[nodiscard]] ResourceUsage usage() const;
    [[nodiscard]] Result<VmInfo> wait_terminal(
        VmId id, std::chrono::milliseconds timeout);
    [[nodiscard]] Result<void> remove(VmId id);
    void shutdown() noexcept;

private:
    struct Instance {
        VmInfo info;
        bool stop_requested{false};
        std::optional<storage::RootFilesystem> filesystem;
        std::optional<platform::ProcessTicket> ticket;
    };

    VmManager(VmManagerConfig config,
        std::unique_ptr<concurrency::WorkerPool> pool,
        std::unique_ptr<platform::ProcessSupervisor> supervisor);

    void launch(VmId id, CreateVmRequest request) noexcept;
    void collect() noexcept;
    // These helpers require mutex_ to be held.
    void complete(Instance& vm, VmState state,
                  std::error_code error = {}) noexcept;
    void quarantine(Instance& vm, std::error_code error) noexcept;

    const VmManagerConfig config_;
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::mutex shutdown_mutex_;
    ResourceManager resources_;
    std::unordered_map<VmId, Instance> records_;
    VmId next_id_{1};
    bool accepting_{true};
    bool collector_stopping_{false};
    // Destruction order is pool, supervisor, then registry.
    std::unique_ptr<platform::ProcessSupervisor> supervisor_;
    std::unique_ptr<concurrency::WorkerPool> pool_;
    std::thread collector_;
};

} // namespace microvm::service
