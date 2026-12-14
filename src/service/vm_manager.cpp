#include <microvm/service/vm_manager.hpp>
#include <microvm/storage/rootfs_factory.hpp>

#include <algorithm>
#include <exception>
#include <cerrno>
#include <cstdio>
#include <future>
#include <new>
#include <system_error>
#include <utility>
#include <signal.h>

namespace microvm::service {
namespace {
using namespace std::chrono_literals;
constexpr std::size_t MaxScriptBytes = 64 * 1024;
constexpr auto CollectInterval = 10ms;

std::unexpected<Error> fail(const char* operation, std::errc code)
{
    return std::unexpected(Error{operation, std::make_error_code(code)});
}

bool absolute_path(const std::filesystem::path& path)
{
    return path.is_absolute() &&
        path.native().find('\0') == std::filesystem::path::string_type::npos;
}
}

VmManager::VmManager(VmManagerConfig config,
    std::unique_ptr<concurrency::WorkerPool> pool,
    std::unique_ptr<platform::ProcessSupervisor> supervisor)
    : config_{std::move(config)}, resources_{config_.limits},
      supervisor_{std::move(supervisor)}, pool_{std::move(pool)} {}

VmManager::~VmManager() noexcept { shutdown(); }

Result<std::unique_ptr<VmManager>> VmManager::create(VmManagerConfig config)
{
    if (!absolute_path(config.instance_base) ||
        !absolute_path(config.busybox_binary) ||
        !absolute_path(config.runner_binary) ||
        config.limits.max_vms == 0 || config.limits.max_vcpus == 0 ||
        config.limits.max_memory_mib < 128 || config.max_records == 0) {
        return fail("Invalid VM manager configuration", std::errc::invalid_argument);
    }
    auto pool = concurrency::WorkerPool::create(config.workers);
    if (!pool) return std::unexpected(std::move(pool.error()));
    auto supervisor = platform::ProcessSupervisor::create();
    if (!supervisor) return std::unexpected(std::move(supervisor.error()));

    auto manager = std::unique_ptr<VmManager>{new VmManager{
        std::move(config), std::move(*pool), std::move(*supervisor)}};
    try {
        manager->collector_ = std::thread{[self = manager.get()] { self->collect(); }};
    } catch (const std::system_error& error) {
        return std::unexpected(Error{"Start completion collector", error.code()});
    }
    return manager;
}

Result<VmId> VmManager::create_vm(CreateVmRequest request)
{
    if (request.workload_script.empty() || request.workload_script.size() > MaxScriptBytes ||
        request.workload_script.find('\0') != std::string::npos) {
        return fail("Invalid workload script", std::errc::invalid_argument);
    }
    std::lock_guard lock{mutex_};
    if (!accepting_) return fail("VM manager is closed", std::errc::operation_canceled);
    if (records_.size() >= config_.max_records) {
        return fail("VM registry is full", std::errc::resource_unavailable_try_again);
    }
    if (next_id_ == 0) return fail("VM ID space exhausted", std::errc::value_too_large);

    const auto id = next_id_++;
    const auto requested = request.resources;
    if (auto reserved = resources_.reserve(requested); !reserved) {
        return std::unexpected(std::move(reserved.error()));
    }
    try {
        auto [it, inserted] = records_.try_emplace(id);
        if (!inserted) std::terminate(); // IDs are never reused.
        it->second.info.id = id;
        it->second.info.resources = requested;

        // The worker cannot access the record until this lock is released.
        auto submitted = pool_->submit([this, id, request = std::move(request)]() mutable {
            launch(id, std::move(request));
        });
        if (!submitted) {
            records_.erase(id);
            resources_.release(requested);
            return std::unexpected(std::move(submitted.error()));
        }
        // The worker records its own outcome. No worker future is needed.
    } catch (...) {
        records_.erase(id);
        resources_.release(requested);
        throw;
    }
    return id;
}

void VmManager::launch(VmId id, CreateVmRequest request) noexcept
{
    try {
        {
            std::lock_guard lock{mutex_};
            auto& vm = records_.at(id);
            if (vm.stop_requested) {
                complete(vm, VmState::Canceled);
                return;
            }
            vm.info.state = VmState::Provisioning;
            changed_.notify_all();
        }

        auto fs = storage::RootfsFactory::create({
            .base_directory = config_.instance_base,
            .busybox_binary = config_.busybox_binary,
            .workload_script = std::move(request.workload_script)
        });

        std::lock_guard lock{mutex_};
        auto& vm = records_.at(id);
        if (!fs) {
            complete(vm, VmState::Failed, fs.error().code);
            return;
        }
        vm.filesystem.emplace(std::move(*fs));
        if (vm.stop_requested) {
            complete(vm, VmState::Canceled);
            return;
        }

        platform::SpawnConfig spawn;
        spawn.executable = config_.runner_binary.string();
        spawn.arguments = {
            vm.filesystem->rootfs().string(),
            vm.filesystem->console_log().string(),
            std::to_string(request.resources.vcpus),
            std::to_string(request.resources.memory_mib)
        };
        // Keep the manager lock across spawn and registration: stop cannot
        // race between successful spawn and transfer of the process ticket.
        auto ticket = supervisor_->spawn(spawn);
        if (!ticket) {
            complete(vm, VmState::Failed, ticket.error().code);
            return;
        }
        vm.info.pid = ticket->pid;
        vm.ticket.emplace(std::move(*ticket));
        vm.info.state = VmState::Starting;
        changed_.notify_all();
    } catch (...) {
        const auto error = std::current_exception();
        std::error_code code = std::make_error_code(std::errc::io_error);
        try { std::rethrow_exception(error); }
        catch (const std::system_error& e) { code = e.code(); }
        catch (const std::bad_alloc&) { code = std::make_error_code(std::errc::not_enough_memory); }
        catch (...) {}
        std::lock_guard lock{mutex_};
        auto& vm = records_.at(id);
        // If a ticket exists, the collector must still confirm termination.
        if (vm.ticket) {
            vm.info.error = code;
            vm.info.state = VmState::Starting;
            changed_.notify_all();
        } else {
            complete(vm, VmState::Failed, code);
        }
    }
}

void VmManager::quarantine(Instance& vm, std::error_code error) noexcept
{
    if (vm.filesystem) {
        vm.info.retained_directory = vm.filesystem->preserve();
        vm.filesystem.reset();
    }
    vm.ticket.reset();
    vm.info.error = error;
    vm.info.state = VmState::Quarantined;
    // Deliberately retain reservation for operator investigation.
    std::fprintf(stderr, "VM %llu quarantined; retained path: %s\n",
        static_cast<unsigned long long>(vm.info.id), vm.info.retained_directory.c_str());
    changed_.notify_all();
}

void VmManager::complete(Instance& vm, VmState state, std::error_code error) noexcept
{
    // Only call after confirmed reaping, or before any child was spawned.
    vm.ticket.reset();
    vm.info.state = VmState::Cleaning;
    if (vm.filesystem) {
        try {
            auto result = vm.filesystem->cleanup();
            if (!result) {
                quarantine(vm, result.error().code);
                return;
            }
        } catch (...) {
            quarantine(vm, std::make_error_code(std::errc::io_error));
            return;
        }
        vm.filesystem.reset();
    }
    resources_.release(vm.info.resources);
    vm.info.error = error;
    vm.info.state = state;
    changed_.notify_all();
}

void VmManager::collect() noexcept
{
    std::unique_lock lock{mutex_};
    while (true) {
        for (auto& [id, vm] : records_) {
            (void)id;
            if (!vm.ticket) continue;
            try {
                if (vm.ticket->completion.wait_for(0ms) != std::future_status::ready) {
                    if (collector_stopping_) {
                        quarantine(vm, std::make_error_code(std::errc::state_not_recoverable));
                    }
                    continue;
                }
                auto result = vm.ticket->completion.get();
                if (!result) {
                    quarantine(vm, result.error().code);
                    continue;
                }
                vm.info.exit = *result;
                complete(vm, VmState::Exited, vm.info.error);
            } catch (...) {
                // A broken/exceptional future does not prove reaping.
                quarantine(vm, std::make_error_code(std::errc::state_not_recoverable));
            }
        }
        if (collector_stopping_) return;
        changed_.wait_for(lock, CollectInterval);
    }
}

Result<void> VmManager::stop(VmId id)
{
    std::lock_guard lock{mutex_};
    auto it = records_.find(id);
    if (it == records_.end()) return fail("Unknown VM", std::errc::no_such_file_or_directory);
    auto& vm = it->second;
    if (vm.info.state == VmState::Quarantined) {
        return fail("VM is quarantined", std::errc::state_not_recoverable);
    }
    if (terminal(vm.info.state) || vm.stop_requested) return {};
    if (vm.ticket) {
        auto result = supervisor_->send_signal(vm.ticket->id, SIGKILL);
        // The process may already have exited and been reaped by the supervisor.
        if (!result && result.error().code.value() != ESRCH &&
            result.error().code.value() != ENOENT) return result;
    }
    vm.stop_requested = true;
    vm.info.state = VmState::Stopping;
    changed_.notify_all();
    return {};
}

Result<VmInfo> VmManager::inspect(VmId id) const
{
    std::lock_guard lock{mutex_};
    const auto it = records_.find(id);
    if (it == records_.end()) return fail("Unknown VM", std::errc::no_such_file_or_directory);
    return it->second.info;
}

std::vector<VmInfo> VmManager::list() const
{
    std::lock_guard lock{mutex_};
    std::vector<VmInfo> result;
    result.reserve(records_.size());
    for (const auto& [id, vm] : records_) { (void)id; result.push_back(vm.info); }
    std::ranges::sort(result, {}, &VmInfo::id);
    return result;
}

ResourceUsage VmManager::usage() const
{
    std::lock_guard lock{mutex_};
    return resources_.usage();
}

Result<VmInfo> VmManager::wait_terminal(VmId id, std::chrono::milliseconds timeout)
{
    std::unique_lock lock{mutex_};
    if (!changed_.wait_for(lock, timeout, [this, id] {
        const auto it = records_.find(id);
        return it == records_.end() || terminal(it->second.info.state);
    })) return fail("VM completion deadline", std::errc::timed_out);
    const auto it = records_.find(id);
    if (it == records_.end()) return fail("Unknown VM", std::errc::no_such_file_or_directory);
    return it->second.info;
}

Result<void> VmManager::remove(VmId id)
{
    std::lock_guard lock{mutex_};
    const auto it = records_.find(id);
    if (it == records_.end()) return fail("Unknown VM", std::errc::no_such_file_or_directory);
    if (!terminal(it->second.info.state) || it->second.info.state == VmState::Quarantined) {
        return fail("VM is active or quarantined", std::errc::device_or_resource_busy);
    }
    records_.erase(it);
    changed_.notify_all();
    return {};
}

void VmManager::shutdown() noexcept
{
    std::lock_guard shutdown_lock{shutdown_mutex_};
    {
        std::lock_guard lock{mutex_};
        accepting_ = false;
    }
    // No manager mutex held while joining worker or supervisor threads.
    (void)pool_->shutdown(concurrency::ShutdownMode::Drain);
    supervisor_->shutdown();
    {
        std::lock_guard lock{mutex_};
        collector_stopping_ = true;
        changed_.notify_all();
    }
    if (collector_.joinable()) collector_.join();
}

} // namespace microvm::service
