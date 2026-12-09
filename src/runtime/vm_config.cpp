#include <microvm/runtime/vm_config.hpp>

#include <cstddef>
#include <string_view>
#include <utility>

namespace microvm::runtime {

    namespace fs = std::filesystem;

    namespace {

        constexpr std::size_t MaxKrunArraySize = 4096;

        // Conservative application-level limit,
        // not libkrun's documented maximum.
        constexpr std::size_t MaxGuestPayload = 1024;

        Result<void> fail(std::string message, std::errc code = std::errc::invalid_argument) {
            return std::unexpected(Error{
                std::move(message),
                std::make_error_code(code)
            });
        }

        bool is_safe_token(std::string_view value) {
            constexpr std::string_view allowed =
                "abcdefghijklmnopqrstuvwxyz"
                "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                "0123456789"
                "_./:=+-@,%";

            return !value.empty() &&  value.find_first_not_of(allowed) == std::string_view::npos;
        }

        bool is_guest_path(std::string_view path) {
            return is_safe_token(path) && path.front() == '/';
        }

        bool is_environment_entry(std::string_view entry) {
            if (!is_safe_token(entry)) {
                return false;
            }

            const auto separator = entry.find('=');

            if (separator == std::string_view::npos || separator == 0) {
                return false;
            }

            const auto name = entry.substr(0, separator);

            constexpr std::string_view name_chars =
                "abcdefghijklmnopqrstuvwxyz"
                "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                "0123456789_";

            if (name.find_first_not_of(name_chars) != std::string_view::npos) {
                return false;
            }

            if (name.front() >= '0' && name.front() <= '9') {
                return false;
            }

            // Reserve libkrun's internal configuration names.
            return !name.starts_with("KRUN_");
        }

        bool add_payload(std::size_t& total, std::string_view value) {
            if (value.size() > MaxGuestPayload) {
                return false;
            }

            // Allow space for quotes and separators.
            total += value.size() + 3;

            return total <= MaxGuestPayload;
        }

        bool valid_host_path(const fs::path& path) {
            return !path.empty() &&
                path.is_absolute() &&
                path.native().find('\0') == fs::path::string_type::npos;
        }

    } // anonymous namespace


    Result<void> validate(const VmConfig& config) {
        // ------------------------------
        // Resource configuration
        // ------------------------------

            if (config.vcpus == 0) {
                return fail("vcpus must be greater than zero");
            }

        if (config.memory_mib < 128) {
            return fail("memory_mib must be at least 128");
        }

        if (config.networking_enabled) {
            return fail(
                "Networking is not supported yet",
                std::errc::operation_not_supported
            );
        }

        // ------------------------------
        // Guest executable and workdir
        // ------------------------------

        if (!is_guest_path(config.executable)) {
            return fail("Invalid guest executable path");
        }

        if (!is_guest_path(config.workdir)) {
            return fail("Invalid guest working directory");
        }

        // ------------------------------
        // Argument and environment limits
        // ------------------------------

         if (config.arguments.size() >= MaxKrunArraySize ||
            config.environment.size() >= MaxKrunArraySize) {

            return fail(
                "Too many guest arguments or environment entries",
                std::errc::argument_list_too_long
            );
        }

        std::size_t payload_size{0};

        if (!add_payload(payload_size, config.executable) ||
            !add_payload(payload_size, config.workdir)) {

            return fail(
                "Guest payload is too large",
                std::errc::argument_list_too_long
            );
        }

        for (const auto& argument : config.arguments) {
            if (!is_safe_token(argument)) {
                return fail("Invalid guest argument");
            }

            if (!add_payload(payload_size, argument)) {
                return fail(
                    "Guest payload is too large",
                    std::errc::argument_list_too_long
                );
            }
        }

        for (const auto& entry : config.environment) {
            if (!is_environment_entry(entry)) {
                return fail("Invalid guest environment entry");
            }

            if (!add_payload(payload_size, entry)) {
                return fail(
                    "Guest payload is too large",
                    std::errc::argument_list_too_long
                );
            }
        }

    // ------------------------------
    // Host filesystem validation
    // ------------------------------

        if (!valid_host_path(config.rootfs)) {
            return fail("Invalid host rootfs path");
        }

        if (!valid_host_path(config.console_log)) {
            return fail("Invalid host console log path");
        }

        std::error_code ec;

    const auto canonical_root =
        fs::canonical(config.rootfs, ec);

    if (ec) {
        return std::unexpected(Error{
            "Resolve rootfs",
            ec
        });
    }

    if (canonical_root == canonical_root.root_path()) {
        return fail(
            "Host root directory cannot be used as guest rootfs",
            std::errc::permission_denied
        );
    }

    const bool root_is_directory =
        fs::is_directory(canonical_root, ec);

    if (ec) {
        return std::unexpected(Error{
            "Inspect rootfs",
            ec
        });
    }

    if (!root_is_directory) {
        return fail(
            "Rootfs is not a directory",
            std::errc::not_a_directory
        );
    }

    // The console file must already exist.
    // Reject symbolic links at the final path component.
    const auto console_status =
        fs::symlink_status(config.console_log, ec);

    if (ec) {
        return std::unexpected(Error{
            "Inspect console log",
            ec
        });
    }

    if (!fs::is_regular_file(console_status)) {
        return fail(
            "Console log must be an existing regular file"
        );
    }

    return {};
}

} // namespace microvm::runtime
