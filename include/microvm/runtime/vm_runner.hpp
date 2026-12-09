
#pragma once

#include <microvm/core/error.hpp>
#include <microvm/runtime/krun_context.hpp>
#include <microvm/runtime/vm_config.hpp>

namespace microvm::runtime {

class VmRunner final {
public:
    explicit VmRunner(VmConfig config);

    [[nodiscard]] Result<void> run() const;

private:
    [[nodiscard]] Result<void> configure(
        KrunContext& context
    ) const;

    VmConfig config_;
};

} // namespace microvm::runtime
