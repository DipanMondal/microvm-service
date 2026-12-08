
#include <libkrun.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <unistd.h>

namespace fs = std::filesystem;

namespace
{
constexpr std::uint8_t VCPUS = 1;
constexpr std::uint32_t MEMORY_MIB = 128;

bool check_result(
    const char* operation,
    std::int32_t result)
{
    if (result == 0)
    {
        return true;
    }

    std::cerr << "[ERROR] " << operation
              << ": " << result;

    if (result < 0)
    {
        std::cerr << " (" << std::strerror(-result)
                  << ')';
    }

    std::cerr << '\n';

    return false;
}
}

int main(int argc, char* argv[])
{
    if (argc != 3)
    {
        std::cerr
            << "Usage: " << argv[0]
            << " <rootfs> <console-log>\n";

        return 1;
    }

    if (geteuid() == 0)
    {
        std::cerr << "Do not run this program as root\n";
        return 1;
    }

    std::error_code ec;

    const auto rootfs = fs::canonical(argv[1], ec);

    if (ec || rootfs == "/" ||
        !fs::is_directory(rootfs, ec))
    {
        std::cerr << "Invalid root filesystem\n";
        return 1;
    }

    if (!fs::is_regular_file(rootfs / "bin/busybox") ||
        !fs::is_regular_file(rootfs / "smoke.sh"))
    {
        std::cerr << "Guest workload files missing\n";
        return 1;
    }

    if (!check_result(
            "krun_init_log",
            krun_init_log(
                KRUN_LOG_TARGET_DEFAULT,
                KRUN_LOG_LEVEL_WARN,
                KRUN_LOG_STYLE_NEVER,
                KRUN_LOG_OPTION_NO_ENV)))
    {
        return 1;
    }

    const auto context = krun_create_ctx();

    if (context < 0)
    {
        check_result("krun_create_ctx", context);
        return 1;
    }

    const auto ctx =
        static_cast<std::uint32_t>(context);

    const auto cleanup = [ctx]()
    {
        check_result(
            "krun_free_ctx",
            krun_free_ctx(ctx));
    };

    std::cout << "[PASS] Context created\n";

    if (!check_result(
            "krun_set_vm_config",
            krun_set_vm_config(
                ctx, VCPUS, MEMORY_MIB)))
    {
        cleanup();
        return 1;
    }

    if (!check_result(
            "krun_set_root",
            krun_set_root(ctx, rootfs.c_str())))
    {
        cleanup();
        return 1;
    }

    if (!check_result(
            "krun_set_workdir",
            krun_set_workdir(ctx, "/")))
    {
        cleanup();
        return 1;
    }

    // No network or vsock access is needed
    // for this initial trusted workload.
    if (!check_result(
            "krun_disable_implicit_vsock",
            krun_disable_implicit_vsock(ctx)))
    {
        cleanup();
        return 1;
    }

    // Explicit guest environment.
    // Never forward host environment variables.
    const std::array<const char*, 4096> guest_env{
        "PATH=/bin:/sbin",
        "HOME=/root",
        "TERM=dumb",
        "LANG=C",
        nullptr
    };

    const std::array<const char*, 4096> guest_args{
        "/smoke.sh",
        nullptr
    };

    if (!check_result(
            "krun_set_exec",
            krun_set_exec(
                ctx,
                "/bin/sh",
                guest_args.data(),
                guest_env.data())))
    {
        cleanup();
        return 1;
    }

    if (!check_result(
            "krun_set_console_output",
            krun_set_console_output(ctx, argv[2])))
    {
        cleanup();
        return 1;
    }

    std::cout
        << "[PASS] Guest configured\n"
        << "       vCPUs: "
        << static_cast<int>(VCPUS) << '\n'
        << "       RAM: "
        << MEMORY_MIB << " MiB\n"
        << "       Rootfs: " << rootfs << '\n'
        << "[INFO] Starting microVM..."
        << std::endl;

    // Ownership of the context transfers to libkrun.
    // On success, libkrun exits the entire process
    // when the guest workload completes.
    const auto result = krun_start_enter(ctx);

    // Reaching this point means startup/runtime failure.
    // Do not free the consumed context again.
    check_result("krun_start_enter", result);

    return 1;
}
