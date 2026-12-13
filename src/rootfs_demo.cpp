
#include <microvm/storage/rootfs_factory.hpp>
#include <microvm/platform/process_supervisor.hpp>

#include <chrono>
#include <exception>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <optional>
#include <string>
#include <utility>

namespace fs = std::filesystem;

namespace {

int report_error(const microvm::Error& error)
{
    std::cerr
        << "[ERROR] "
        << error.operation
        << ": "
        << error.code.message()
        << " ("
        << error.code.value()
        << ")\n";

    return 1;
}

std::optional<std::string> read_line(
    const fs::path& path)
{
    std::ifstream input{path};

    std::string line;

    if (!std::getline(input, line)) {
        return std::nullopt;
    }

    return line;
}

} // anonymous namespace

int main(int argc, char* argv[])
{
    using namespace microvm::storage;
    using namespace microvm::platform;
    using namespace std::chrono_literals;

    if (argc != 4) {
        std::cerr
            << "Usage: "
            << argv[0]
            << " <instance-base>"
            << " <busybox-binary>"
            << " <expected-exit-code>\n";

        return 1;
    }

    try {
        const std::string requested_exit{
            argv[3]
        };

        if (requested_exit != "0" &&
            requested_exit != "23") {

            std::cerr
                << "Expected exit code must be 0 or 23\n";

            return 1;
        }

        const int expected_exit =
            std::stoi(requested_exit);

        // -------------------------------------
        // Prepare guest workload
        // -------------------------------------

        const std::string workload =
            "#!/bin/sh\n"
            "set -eu\n"
            "echo 'Hello from provisioned microVM!'\n"
            "uname -r > /guest-kernel\n"
            "uname -m > /guest-architecture\n"
            "printf 'GUEST_WORKLOAD_OK\\n' "
                "> /guest-result\n"
            "echo 'Guest workload completed'\n"
            "exit " + requested_exit + "\n";

        RootfsConfig rootfs_config{
            .base_directory =
                fs::absolute(argv[1]),

            .busybox_binary =
                fs::absolute(argv[2]),

            .workload_script =
                workload
        };

        // -------------------------------------
        // Provision filesystem
        // -------------------------------------

        const auto provisioning_start =
            std::chrono::steady_clock::now();

        auto filesystem =
            RootfsFactory::create(rootfs_config);

        if (!filesystem) {
            return report_error(
                filesystem.error()
            );
        }

        const auto provisioning_end =
            std::chrono::steady_clock::now();

        const auto provisioning_time =
            std::chrono::duration<double, std::milli>(
                provisioning_end - provisioning_start
            ).count();

        std::cout
            << "[PASS] Root filesystem provisioned\n"
            << "[INFO] Instance: "
            << filesystem->directory()
            << '\n'
            << "[INFO] Provisioning time: "
            << provisioning_time
            << " ms\n"
            << std::flush;

        // -------------------------------------
        // Locate VM runner executable
        // -------------------------------------

        const auto executable =
            fs::read_symlink("/proc/self/exe");

        const auto runner =
            executable.parent_path() / "vm_runner";

        SpawnConfig spawn_config;

        spawn_config.executable =
            runner.string();

        spawn_config.arguments = {
            filesystem->rootfs().string(),
            filesystem->console_log().string()
        };

        // -------------------------------------
        // Create process supervisor
        // -------------------------------------

        // IMPORTANT:
        // Construct the supervisor AFTER the
        // filesystem owner.
        //
        // Reverse destruction order ensures
        // the supervisor shuts down first.

        auto supervisor =
            ProcessSupervisor::create();

        if (!supervisor) {
            return report_error(
                supervisor.error()
            );
        }

        const auto execution_start =
            std::chrono::steady_clock::now();

        auto ticket =
            (*supervisor)->spawn(spawn_config);

        if (!ticket) {
            return report_error(
                ticket.error()
            );
        }

        std::cout
            << "[INFO] VM process ID: "
            << ticket->id
            << '\n'
            << "[INFO] Host PID: "
            << ticket->pid
            << '\n'
            << std::flush;

        // -------------------------------------
        // Wait for guest termination
        // -------------------------------------

        if (ticket->completion.wait_for(30s) !=
            std::future_status::ready) {

            std::cerr
                << "[ERROR] VM execution timed out\n";

            (*supervisor)->shutdown();

            return 1;
        }

        auto result =
            ticket->completion.get();

        const auto execution_end =
            std::chrono::steady_clock::now();

        // Ensure every child has been cleaned up
        // before accessing/removing its filesystem.
        (*supervisor)->shutdown();

        if (!result) {
            return report_error(
                result.error()
            );
        }

        const auto execution_time =
            std::chrono::duration<double, std::milli>(
                execution_end - execution_start
            ).count();

        if (result->kind != ExitKind::Exited ||
            result->status != expected_exit) {

            std::cerr
                << "[ERROR] Unexpected VM exit status: "
                << result->shell_status()
                << '\n';

            return 1;
        }

        std::cout
            << "[PASS] VM process reaped\n"
            << "[INFO] Guest exit code: "
            << result->status
            << '\n'
            << "[INFO] Spawn-to-reap time: "
            << execution_time
            << " ms\n";

        // -------------------------------------
        // Validate guest execution
        // -------------------------------------

        const auto marker = read_line(
            filesystem->rootfs() / "guest-result"
        );

        const auto kernel = read_line(
            filesystem->rootfs() / "guest-kernel"
        );

        const auto architecture = read_line(
            filesystem->rootfs() / "guest-architecture"
        );

        if (!marker ||
            *marker != "GUEST_WORKLOAD_OK" ||
            !kernel ||
            kernel->empty() ||
            !architecture ||
            *architecture != "x86_64") {

            std::cerr
                << "[ERROR] Guest validation failed\n";

            return 1;
        }

        std::cout
            << "[PASS] Guest workload completed\n"
            << "[PASS] Guest kernel: "
            << *kernel
            << '\n'
            << "[PASS] Guest architecture: "
            << *architecture
            << '\n';

        // -------------------------------------
        // Read guest console
        // -------------------------------------

        std::cout
            << "===== GUEST CONSOLE =====\n";

        {
            std::ifstream console{
                filesystem->console_log()
            };

            std::string line;

            while (std::getline(console, line)) {
                std::cout << line << '\n';
            }
        }

        std::cout
            << "=========================\n";

        // -------------------------------------
        // Explicit filesystem cleanup
        // -------------------------------------

        const auto instance_path =
            filesystem->directory();

        const auto cleanup_start =
            std::chrono::steady_clock::now();

        if (auto cleanup = filesystem->cleanup();
            !cleanup) {

            return report_error(
                cleanup.error()
            );
        }

        const auto cleanup_end =
            std::chrono::steady_clock::now();

        const auto cleanup_time =
            std::chrono::duration<double, std::milli>(
                cleanup_end - cleanup_start
            ).count();

        if (fs::exists(instance_path)) {
            std::cerr
                << "[ERROR] Instance directory remains\n";

            return 1;
        }

        std::cout
            << "[PASS] Instance directory removed\n"
            << "[INFO] Cleanup time: "
            << cleanup_time
            << " ms\n"
            << "PROVISIONED MICROVM TEST: PASSED\n";

        return 0;

    } catch (const std::exception& error) {

        std::cerr
            << "[FATAL] "
            << error.what()
            << '\n';

        return 1;
    }
}

