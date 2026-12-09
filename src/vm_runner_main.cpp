
#include <microvm/runtime/vm_config.hpp>
#include <microvm/runtime/vm_runner.hpp>

#include <libkrun.h>

#include <exception>
#include <filesystem>
#include <iostream>
#include <system_error>
#include <utility>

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
    using microvm::runtime::VmConfig;
    using microvm::runtime::VmRunner;

    if (argc != 3) {
        std::cerr
            << "Usage: "
            << argv[0]
            << " <rootfs> <console-log>\n";

        return 1;
    }

    try {
        // ------------------------------
        // Initialize process-level logging
        // ------------------------------

        const auto log_result = krun_init_log(
            KRUN_LOG_TARGET_DEFAULT,
            KRUN_LOG_LEVEL_WARN,
            KRUN_LOG_STYLE_NEVER,
            KRUN_LOG_OPTION_NO_ENV
        );

        if (log_result != 0) {
            return report_error(microvm::Error{
                "krun_init_log",
                log_result < 0
                    ? std::error_code{
                        -log_result,
                        std::generic_category()
                    }
                    : std::make_error_code(
                        std::errc::protocol_error
                    )
            });
        }

        // ------------------------------
        // Construct VM configuration
        // ------------------------------

        VmConfig config;

        config.vcpus = 1;
        config.memory_mib = 128;

        config.rootfs =
            std::filesystem::absolute(argv[1]);

        config.console_log =
            std::filesystem::absolute(argv[2]);

        config.executable = "/bin/sh";
        config.workdir = "/";

        config.arguments = {
            "/smoke.sh"
        };

        config.networking_enabled = false;

        // ------------------------------
        // Construct and execute runner
        // ------------------------------

        VmRunner runner{std::move(config)};

        auto result = runner.run();

        if (!result) {
            return report_error(result.error());
        }

        // Successful VM execution should not return.
        std::cerr
            << "[ERROR] VM runner unexpectedly returned\n";

        return 1;

    } catch (const std::exception& error) {

        std::cerr
            << "[FATAL] "
            << error.what()
            << '\n';

        return 1;
    }
}
