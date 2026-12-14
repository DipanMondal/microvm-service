#include <microvm/runtime/vm_config.hpp>
#include <microvm/runtime/vm_runner.hpp>
#include <libkrun.h>

#include <charconv>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string_view>
#include <system_error>
#include <utility>

namespace {
int report_error(const microvm::Error& error)
{
    std::cerr << "[ERROR] " << error.operation << ": "
              << error.code.message() << " (" << error.code.value() << ")\n";
    return 1;
}

bool parse_u32(std::string_view text, std::uint32_t& value)
{
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end == text.data() + text.size();
}
}

int main(int argc, char* argv[])
{
    using microvm::runtime::VmConfig;
    using microvm::runtime::VmRunner;
    if (argc != 3 && argc != 5) {
        std::cerr << "Usage: " << argv[0]
                  << " <rootfs> <console-log> [<vcpus> <memory-mib>]\n";
        return 1;
    }
    try {
        VmConfig config;
        if (argc == 5) {
            std::uint32_t vcpus{}, memory{};
            if (!parse_u32(argv[3], vcpus) || vcpus == 0 || vcpus > 255 ||
                !parse_u32(argv[4], memory) || memory < 128) {
                return report_error(microvm::Error{"Invalid VM resources",
                    std::make_error_code(std::errc::invalid_argument)});
            }
            config.vcpus = static_cast<std::uint8_t>(vcpus);
            config.memory_mib = memory;
        }
        const auto log_result = krun_init_log(KRUN_LOG_TARGET_DEFAULT,
            KRUN_LOG_LEVEL_WARN, KRUN_LOG_STYLE_NEVER, KRUN_LOG_OPTION_NO_ENV);
        if (log_result != 0) {
            return report_error(microvm::Error{"krun_init_log", log_result < 0
                ? std::error_code{-log_result, std::generic_category()}
                : std::make_error_code(std::errc::protocol_error)});
        }
        config.rootfs = std::filesystem::absolute(argv[1]);
        config.console_log = std::filesystem::absolute(argv[2]);
        config.executable = "/bin/sh";
        config.workdir = "/";
        config.arguments = {"/smoke.sh"};
        config.networking_enabled = false;
        VmRunner runner{std::move(config)};
        auto result = runner.run();
        if (!result) return report_error(result.error());
        std::cerr << "[ERROR] VM runner unexpectedly returned\n";
        return 1;
    } catch (const std::exception& error) {
        std::cerr << "[FATAL] " << error.what() << '\n';
        return 1;
    }
}
