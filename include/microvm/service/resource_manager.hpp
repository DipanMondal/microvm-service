#pragma once

#include <microvm/core/error.hpp>

#include <cstddef>
#include <cstdint>
#include <exception>

namespace microvm::service {

struct VmResources {
    std::uint8_t vcpus{1};
    std::uint32_t memory_mib{128};
};

struct ResourceLimits {
    std::size_t max_vms{8};
    std::uint64_t max_vcpus{8};
    std::uint64_t max_memory_mib{1024};
};

struct ResourceUsage {
    std::size_t vms{};
    std::uint64_t vcpus{};
    std::uint64_t memory_mib{};
};

// Externally synchronized by VmManager's registry mutex.
class ResourceManager final {
public:
    explicit ResourceManager(ResourceLimits limits) noexcept
        : limits_{limits} {}

    [[nodiscard]] Result<void> reserve(VmResources r)
    {
        if (r.vcpus == 0 || r.memory_mib < 128) {
            return std::unexpected(Error{
                "Invalid VM resources",
                std::make_error_code(std::errc::invalid_argument)
            });
        }
        if (usage_.vms >= limits_.max_vms ||
            r.vcpus > limits_.max_vcpus - usage_.vcpus ||
            r.memory_mib > limits_.max_memory_mib - usage_.memory_mib) {
            return std::unexpected(Error{
                "VM resource budget exhausted",
                std::make_error_code(std::errc::resource_unavailable_try_again)
            });
        }
        ++usage_.vms;
        usage_.vcpus += r.vcpus;
        usage_.memory_mib += r.memory_mib;
        return {};
    }

    void release(VmResources r) noexcept
    {
        if (usage_.vms == 0 || r.vcpus > usage_.vcpus ||
            r.memory_mib > usage_.memory_mib) {
            std::terminate(); // Internal invariant violated.
        }
        --usage_.vms;
        usage_.vcpus -= r.vcpus;
        usage_.memory_mib -= r.memory_mib;
    }

    [[nodiscard]] ResourceUsage usage() const noexcept { return usage_; }

private:
    ResourceLimits limits_;
    ResourceUsage usage_{};
};

} // namespace microvm::service
