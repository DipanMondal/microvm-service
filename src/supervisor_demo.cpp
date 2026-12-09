
#include <microvm/platform/process_supervisor.hpp>

#include <exception>
#include <filesystem>
#include <iostream>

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

} // anonymous namespace

int main(int argc, char* argv[])
{
    using namespace microvm::platform;

    namespace fs = std::filesystem;

    if (argc != 3) {
        std::cerr
            << "Usage: "
            << argv[0]
            << " <rootfs> <console-log>\n";

        return 1;
    }

    try {
        // Locate the existing vm_runner executable
        // beside this demonstration executable.
        const auto executable =
            fs::read_symlink("/proc/self/exe");

        const auto runner =
            executable.parent_path() / "vm_runner";

        SpawnConfig config;

        config.executable = runner.string();

        config.arguments = {
            fs::absolute(argv[1]).string(),
            fs::absolute(argv[2]).string()
        };

        // Create parent process supervisor.
        auto supervisor = ProcessSupervisor::create();

        if (!supervisor) {
            return report_error(
                supervisor.error()
            );
        }

        std::cout
            << "[SUPERVISOR] Initialized\n"
            << std::flush;

        // Spawn VM runner child process.
        auto ticket = (*supervisor)->spawn(config);

        if (!ticket) {
            return report_error(
                ticket.error()
            );
        }

        std::cout
            << "[SUPERVISOR] Process ID: "
            << ticket->id
            << '\n'
            << "[SUPERVISOR] Child PID: "
            << ticket->pid
            << '\n'
            << std::flush;

        // This demo waits for one completion.
        // The supervisor continues asynchronously.
        auto result = ticket->completion.get();

        if (!result) {
            return report_error(
                result.error()
            );
        }

        std::cout
            << "[SUPERVISOR] Child reaped\n"
            << "[SUPERVISOR] Status: "
            << result->status
            << '\n';

        (*supervisor)->shutdown();

        std::cout
            << "[SUPERVISOR] Shutdown complete\n";

        // Propagate normal guest exit codes.
        return result->shell_status();

    } catch (const std::exception& error) {

        std::cerr
            << "[FATAL] "
            << error.what()
            << '\n';

        return 1;
    }
}
