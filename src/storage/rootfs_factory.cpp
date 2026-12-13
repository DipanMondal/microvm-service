
#include <microvm/storage/rootfs_factory.hpp>

#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <string_view>
#include <utility>

#include <sys/stat.h>
#include <unistd.h>

namespace microvm::storage {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t MaxScriptBytes = 64 * 1024;

constexpr auto Mode700 =
    fs::perms::owner_all;

constexpr auto Mode755 =
    Mode700 |
    fs::perms::group_read |
    fs::perms::group_exec |
    fs::perms::others_read |
    fs::perms::others_exec;

constexpr auto Mode644 =
    fs::perms::owner_read |
    fs::perms::owner_write |
    fs::perms::group_read |
    fs::perms::others_read;

constexpr auto Mode600 =
    fs::perms::owner_read |
    fs::perms::owner_write;

std::unexpected<Error> failure(
    const char* operation,
    int code)
{
    return std::unexpected(Error{
        operation,
        std::error_code{
            code,
            std::generic_category()
        }
    });
}

bool valid_path(const fs::path& path)
{
    return path.is_absolute() &&
        path.native().find('\0')
            == fs::path::string_type::npos;
}

void set_mode(
    const fs::path& path,
    fs::perms mode)
{
    fs::permissions(
        path,
        mode,
        fs::perm_options::replace
    );
}

void make_directory(
    const fs::path& path,
    fs::perms mode)
{
    if (!fs::create_directory(path)) {
        throw std::system_error{
            std::make_error_code(
                std::errc::file_exists
            ),
            path.string()
        };
    }

    set_mode(path, mode);
}

void write_text(
    const fs::path& path,
    std::string_view text,
    fs::perms mode)
{
    std::ofstream output{
        path,
        std::ios::binary | std::ios::trunc
    };

    output << text;
    output.close();

    if (!output) {
        throw std::system_error{
            std::make_error_code(
                std::errc::io_error
            ),
            path.string()
        };
    }

    set_mode(path, mode);
}

// Covers the small gap between mkdtemp()
// and construction of the RAII owner.
struct EmptyDirectoryGuard {
    const char* path;
    bool active{true};

    ~EmptyDirectoryGuard() noexcept
    {
        if (active) {
            (void)::rmdir(path);
        }
    }
};

} // anonymous namespace

Result<RootFilesystem> RootfsFactory::create(
    const RootfsConfig& config)
{
    // -----------------------------------------
    // Validate configuration
    // -----------------------------------------

    if (!valid_path(config.base_directory) ||
        !valid_path(config.busybox_binary)) {

        return failure(
            "Invalid provisioning path",
            EINVAL
        );
    }

    if (config.workload_script.empty() ||
        config.workload_script.size()
            > MaxScriptBytes ||
        config.workload_script.find('\0')
            != std::string::npos) {

        return failure(
            "Invalid guest workload script",
            EINVAL
        );
    }

    try {
        // -------------------------------------
        // Validate the private instance base
        // -------------------------------------

        const auto base =
            fs::canonical(config.base_directory);

        struct stat metadata{};

        if (::lstat(
                base.c_str(),
                &metadata) == -1) {

            return failure(
                "Inspect instance base directory",
                errno
            );
        }

        if (!S_ISDIR(metadata.st_mode) ||
            metadata.st_uid != ::geteuid() ||
            (metadata.st_mode & 0777) != 0700) {

            return failure(
                "Instance base must be owned "
                "by caller with mode 0700",
                EACCES
            );
        }

        if (!fs::is_regular_file(
                config.busybox_binary)) {

            return failure(
                "BusyBox must be a regular file",
                EINVAL
            );
        }

        // -------------------------------------
        // Create unique instance directory
        // -------------------------------------

        auto pattern =
            (base / "vm-XXXXXX").string();

        if (::mkdtemp(pattern.data()) == nullptr) {
            return failure(
                "mkdtemp",
                errno
            );
        }

        EmptyDirectoryGuard guard{
            pattern.c_str()
        };

        RootFilesystem instance{
            fs::path{pattern}
        };

        guard.active = false;

        set_mode(
            instance.directory(),
            Mode700
        );

        // -------------------------------------
        // Prepare guest filesystem layout
        // -------------------------------------

        const auto root = instance.rootfs();

        make_directory(root, Mode755);

        for (const char* name : {
                "bin",
                "sbin",
                "etc",
                "dev",
                "proc",
                "sys",
                "tmp",
                "root",
                "run"
            }) {

            make_directory(
                root / name,
                Mode755
            );
        }

        set_mode(
            root / "root",
            Mode700
        );

        set_mode(
            root / "tmp",
            fs::perms::all |
            fs::perms::sticky_bit
        );

        // -------------------------------------
        // Install BusyBox
        // -------------------------------------

        // Independent copy, not a hard link.
        fs::copy_file(
            config.busybox_binary,
            root / "bin/busybox"
        );

        set_mode(
            root / "bin/busybox",
            Mode755
        );

        for (const char* applet : {
                "sh",
                "uname",
                "cat"
            }) {

            fs::create_symlink(
                "busybox",
                root / "bin" / applet
            );
        }

        // -------------------------------------
        // Guest account configuration
        // -------------------------------------

        write_text(
            root / "etc/passwd",
            "root:x:0:0:root:/root:/bin/sh\n",
            Mode644
        );

        write_text(
            root / "etc/group",
            "root:x:0:\n",
            Mode644
        );

        // -------------------------------------
        // Install guest workload
        // -------------------------------------

        write_text(
            root / "smoke.sh",
            config.workload_script,
            Mode755
        );

        // -------------------------------------
        // Prepare host-side console log
        // -------------------------------------

        write_text(
            instance.console_log(),
            "",
            Mode600
        );

        // Transfer exclusive ownership.
        return Result<RootFilesystem>{
            std::move(instance)
        };

    } catch (const std::system_error& error) {

        return std::unexpected(Error{
            error.what(),
            error.code()
        });
    }
}

} // namespace microvm::storage
