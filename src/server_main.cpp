#include <microvm/http/vm_api.hpp>
#include <microvm/platform/unique_fd.hpp>
#include <drogon/drogon.h>

#include <charconv>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string_view>
#include <system_error>
#include <utility>
#include <sys/stat.h>
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace microvm::service;

int main(int argc, char* argv[])
{
    if (argc != 3 && argc != 4) {
        std::cerr << "Usage: " << argv[0] << " <private-instance-base> <static-busybox> [port]\n";
        return 1;
    }
    if (::geteuid() == 0) {
        std::cerr << "Refusing root execution\n";
        return 1;
    }
    try {
        unsigned port = 8080;
        if (argc == 4) {
            const std::string_view text{argv[3]};
            const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), port);
            if (ec != std::errc{} || end != text.data() + text.size() || port < 1024 || port > 65535) {
                std::cerr << "Port must be 1024..65535\n";
                return 1;
            }
        }
        VmManagerConfig config;
        config.instance_base = fs::canonical(argv[1]);
        config.busybox_binary = fs::canonical(argv[2]);
        config.runner_binary = fs::read_symlink("/proc/self/exe").parent_path() / "vm_runner";
        microvm::platform::UniqueFd base_lock{
            ::open(config.instance_base.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW)
        };
        if (!base_lock || ::flock(base_lock.get(), LOCK_EX | LOCK_NB) != 0) {
            std::cerr << "Cannot lock instance base; ensure exclusive service ownership\n";
            return 1;
        }
        struct stat metadata{};
        if (::fstat(base_lock.get(), &metadata) != 0 ||
            !S_ISDIR(metadata.st_mode) || metadata.st_uid != ::geteuid() ||
            (metadata.st_mode & 0777) != 0700 || !fs::is_empty(config.instance_base)) {
            std::cerr << "Instance base must be empty, owned by caller, and mode 0700. Investigate orphaned files before restart.\n";
            return 1;
        }
        if (!fs::is_regular_file(config.busybox_binary) ||
            !fs::is_regular_file(config.runner_binary) ||
            ::access(config.runner_binary.c_str(), X_OK) != 0) {
            std::cerr << "Missing BusyBox or executable vm_runner\n";
            return 1;
        }
        // Conservative development policy. Logical reservations, not cgroup limits.
        config.limits = {.max_vms = 4, .max_vcpus = 4, .max_memory_mib = 512};
        config.workers = {.worker_count = 4, .queue_capacity = 16};
        config.max_records = 256;
        auto result = VmManager::create(std::move(config));
        if (!result) {
            std::cerr << result.error().operation << ": " << result.error().code.message() << '\n';
            return 1;
        }
        auto manager = std::shared_ptr<VmManager>{std::move(*result)};
        // Ensure shutdown occurs before releasing the directory lock even
        // if HTTP initialization or run() throws.
        struct ShutdownGuard {
            VmManager& manager;
            ~ShutdownGuard() { manager.shutdown(); }
        } shutdown_guard{*manager};
        // Drogon may create auxiliary upload directories in its working directory.
        ::umask(0077);
        auto& app = drogon::app();
        app.setThreadNum(2)
            .setClientMaxBodySize(512 * 1024)
            .setClientMaxMemoryBodySize(512 * 1024)
            .setMaxConnectionNum(128)
            .setFileTypes({})
            .addListener("127.0.0.1", static_cast<std::uint16_t>(port));
        microvm::http::register_vm_api(manager, static_cast<std::uint16_t>(port));
        std::cout << "[INFO] Local development API: http://127.0.0.1:" << port << std::endl;
        // Drogon's default SIGINT/SIGTERM handlers quit its event loop.
        app.run();
        manager->shutdown();
        std::cout << "[INFO] VM manager stopped\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[FATAL] " << error.what() << '\n';
        return 1;
    }
}
