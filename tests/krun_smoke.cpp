
#include <libkrun.h>

#include <cstdint>
#include <cstring>
#include <iostream>

int main()
{
    std::cout << "Testing libkrun integration...\n";

    const auto ctx = krun_create_ctx();

    if (ctx < 0)
    {
        std::cerr << "Context creation failed: "
                  << std::strerror(-ctx) << '\n';
        return 1;
    }

    const auto id = static_cast<std::uint32_t>(ctx);

    std::cout << "[PASS] Context created: "
              << id << '\n';

    const auto config_result =
        krun_set_vm_config(id, 1, 128);

    if (config_result < 0)
    {
        std::cerr << "Configuration failed: "
                  << std::strerror(-config_result)
                  << '\n';

        if (krun_free_ctx(id) < 0)
        {
            std::cerr << "Context cleanup failed\n";
        }

        return 1;
    }

    std::cout << "[PASS] VM configuration\n";
    std::cout << "       vCPUs: 1\n";
    std::cout << "       RAM: 128 MiB\n";

    const auto cleanup_result = krun_free_ctx(id);

    if (cleanup_result < 0)
    {
        std::cerr << "Cleanup failed: "
                  << std::strerror(-cleanup_result)
                  << '\n';
        return 1;
    }

    std::cout << "[PASS] Context cleanup\n";
    std::cout << "LIBKRUN SMOKE TEST: PASSED\n";

    return 0;
}
