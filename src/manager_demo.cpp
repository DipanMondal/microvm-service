#include <microvm/service/vm_manager.hpp>

#include <chrono>
#include <exception>
#include <filesystem>
#include <iostream>
#include <initializer_list>
#include <string>
#include <utility>

namespace fs = std::filesystem;
using namespace microvm::service;
using namespace std::chrono_literals;

namespace {
int report(const microvm::Error& error)
{
    std::cerr << "[ERROR] " << error.operation << ": " << error.code.message() << '\n';
    return 1;
}
}

int main(int argc, char* argv[])
{
    if (argc != 3) {
        std::cerr << "Usage: " << argv[0] << " <instance-base> <busybox>\n";
        return 1;
    }
    try {
        VmManagerConfig config;
        config.instance_base = fs::absolute(argv[1]);
        config.busybox_binary = fs::absolute(argv[2]);
        config.runner_binary = fs::read_symlink("/proc/self/exe").parent_path() / "vm_runner";
        config.limits = {2, 2, 256};
        config.workers = {2, 8};
        auto manager = VmManager::create(std::move(config));
        if (!manager) return report(manager.error());

        auto request = [](int code) -> CreateVmRequest {
            return {{1, 128}, "#!/bin/sh\nset -eu\n"
                "test \"$(uname -m)\" = x86_64\n"
                "uname -r\necho 'Managed microVM workload completed'\nexit " +
                std::to_string(code) + "\n"};
        };
        const auto start = std::chrono::steady_clock::now();
        auto a = (*manager)->create_vm(request(17));
        if (!a) return report(a.error());
        auto b = (*manager)->create_vm(request(23));
        if (!b) return report(b.error());
        for (const auto& [id, expected] : {std::pair{*a, 17}, std::pair{*b, 23}}) {
            auto info = (*manager)->wait_terminal(id, 30s);
            if (!info) return report(info.error());
            if (info->state != VmState::Exited || !info->exit ||
                info->exit->kind != microvm::platform::ExitKind::Exited ||
                info->exit->status != expected) {
                std::cerr << "[FAIL] VM " << id << " unexpected result; error="
                          << info->error.message() << '\n';
                return 1;
            }
            std::cout << "[PASS] VM " << id << " exited with " << expected << '\n';
            if (auto removed = (*manager)->remove(id); !removed) return report(removed.error());
        }
        (*manager)->shutdown();
        if ((*manager)->usage().vms != 0 || !(*manager)->list().empty()) return 1;
        const auto elapsed = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        std::cout << "[PASS] All reservations released\n"
                  << "[INFO] Two-VM submit-to-cleanup elapsed: " << elapsed << " ms\n"
                  << "MANAGED MICROVM TEST: PASSED\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[FATAL] " << error.what() << '\n';
        return 1;
    }
}
