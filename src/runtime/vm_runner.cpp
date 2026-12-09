
#include <microvm/runtime/vm_runner.hpp>

#include <libkrun.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <unistd.h>

namespace microvm::runtime {

namespace {

constexpr std::size_t MaxKrunArraySize = 4096;

using KrunStringArray =
    std::array<const char*, MaxKrunArraySize>;

Result<void> check_krun(
    std::string_view operation,
    std::int32_t result)
{
    if (result == 0) {
        return {};
    }

    const auto error_code = result < 0
        ? std::error_code{
            -result,
            std::generic_category()
        }
        : std::make_error_code(
            std::errc::protocol_error
        );

    return std::unexpected(Error{
        std::string{operation},
        error_code
    });
}

// The caller must keep the original strings alive
// until the libkrun API has consumed them.
KrunStringArray make_krun_array(
    const std::vector<std::string>& values)
{
    KrunStringArray result{};

    for (std::size_t i = 0; i < values.size(); ++i) {
        result[i] = values[i].c_str();
    }

    return result;
}

} // anonymous namespace

VmRunner::VmRunner(VmConfig config)
    : config_{std::move(config)}
{
}

Result<void> VmRunner::configure(
    KrunContext& context) const
{
    const auto id = context.id();

    // ------------------------------
    // CPU and RAM
    // ------------------------------

    if (auto result = check_krun(
            "krun_set_vm_config",
            krun_set_vm_config(
                id,
                config_.vcpus,
                config_.memory_mib
            ));
        !result) {

        return result;
    }

    // ------------------------------
    // Guest root filesystem
    // ------------------------------

    if (auto result = check_krun(
            "krun_set_root",
            krun_set_root(
                id,
                config_.rootfs.c_str()
            ));
        !result) {

        return result;
    }

    // ------------------------------
    // Working directory
    // ------------------------------

    if (auto result = check_krun(
            "krun_set_workdir",
            krun_set_workdir(
                id,
                config_.workdir.c_str()
            ));
        !result) {

        return result;
    }

    // ------------------------------
    // Disable implicit vsock
    // ------------------------------

    if (auto result = check_krun(
            "krun_disable_implicit_vsock",
            krun_disable_implicit_vsock(id));
        !result) {

        return result;
    }

    // ------------------------------
    // Prepare C-compatible arrays
    // ------------------------------

    const auto guest_args =
        make_krun_array(config_.arguments);

    const auto guest_env =
        make_krun_array(config_.environment);

    // ------------------------------
    // Guest executable
    // ------------------------------

    if (auto result = check_krun(
            "krun_set_exec",
            krun_set_exec(
                id,
                config_.executable.c_str(),
                guest_args.data(),
                guest_env.data()
            ));
        !result) {

        return result;
    }

    // ------------------------------
    // Guest console
    // ------------------------------

    if (auto result = check_krun(
            "krun_set_console_output",
            krun_set_console_output(
                id,
                config_.console_log.c_str()
            ));
        !result) {

        return result;
    }

    return {};
}

Result<void> VmRunner::run() const
{
    // Do not run the VMM as root.
    if (::geteuid() == 0) {
        return std::unexpected(Error{
            "VmRunner refuses root execution",
            std::make_error_code(
                std::errc::permission_denied
            )
        });
    }

    // Validate before acquiring libkrun resources.
    if (auto result = validate(config_); !result) {
        return result;
    }

    // Acquire a configuration context.
    auto context = KrunContext::create();

    if (!context) {
        return std::unexpected(
            std::move(context.error())
        );
    }

    std::cout << "[PASS] Context created\n";

    // Apply configuration.
    if (auto result = configure(*context); !result) {
        return result;
    }

    std::cout
        << "[PASS] Guest configured\n"
        << "       vCPUs: "
        << static_cast<unsigned>(config_.vcpus)
        << '\n'
        << "       RAM: "
        << config_.memory_mib
        << " MiB\n"
        << "       Rootfs: "
        << config_.rootfs
        << '\n'
        << "       Executable: "
        << config_.executable
        << '\n'
        << "[INFO] Starting microVM..."
        << std::endl;

    // Consumes the libkrun configuration.
    // Successful execution normally never returns.
    return std::move(*context).start();
}

} // namespace microvm::runtime
