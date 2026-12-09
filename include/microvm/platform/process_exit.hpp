
#pragma once

#include <cstdint>

namespace microvm::platform {

enum class ExitKind : std::uint8_t {
    Exited,
    Signaled,
    CoreDumped
};

struct ProcessExit {
    ExitKind kind{ExitKind::Exited};

    // Exit code for Exited.
    // Signal number for Signaled or CoreDumped.
    int status{0};

    [[nodiscard]] bool successful() const noexcept
    {
        return kind == ExitKind::Exited &&
               status == 0;
    }

    [[nodiscard]] int shell_status() const noexcept
    {
        return kind == ExitKind::Exited
            ? status
            : 128 + status;
    }
};

} // namespace microvm::platform
