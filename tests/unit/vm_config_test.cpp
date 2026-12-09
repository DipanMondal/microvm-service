
#include <microvm/runtime/vm_config.hpp>

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace fs = std::filesystem;

using microvm::runtime::VmConfig;
using microvm::runtime::validate;

class VmConfigTest : public ::testing::Test {
protected:
    fs::path test_directory_;
    VmConfig config_;

    void SetUp() override
    {
        char pattern[] =
            "/tmp/microvm-config-test-XXXXXX";

        const char* directory = ::mkdtemp(pattern);

        ASSERT_NE(directory, nullptr);

        test_directory_ = directory;

        config_.rootfs =
            test_directory_ / "rootfs";

        config_.console_log =
            test_directory_ / "console.log";

        std::error_code ec;

        fs::create_directory(
            config_.rootfs,
            ec
        );

        ASSERT_FALSE(ec);

        std::ofstream console{
            config_.console_log
        };

        ASSERT_TRUE(console.good());

        config_.arguments = {
            "/smoke.sh"
        };
    }

    void TearDown() override
    {
        if (!test_directory_.empty()) {
            std::error_code ec;

            fs::remove_all(
                test_directory_,
                ec
            );

            EXPECT_FALSE(ec);
        }
    }
};

TEST_F(VmConfigTest, ValidConfiguration)
{
    EXPECT_TRUE(validate(config_).has_value());
}

TEST_F(VmConfigTest, ZeroVcpusRejected)
{
    config_.vcpus = 0;

    EXPECT_FALSE(validate(config_).has_value());
}

TEST_F(VmConfigTest, InsufficientMemoryRejected)
{
    config_.memory_mib = 32;

    EXPECT_FALSE(validate(config_).has_value());
}

TEST_F(VmConfigTest, MissingRootfsRejected)
{
    config_.rootfs =
        test_directory_ / "missing";

    EXPECT_FALSE(validate(config_).has_value());
}

TEST_F(VmConfigTest, HostRootRejected)
{
    config_.rootfs = "/";

    auto result = validate(config_);

    ASSERT_FALSE(result.has_value());

    EXPECT_EQ(
        result.error().code,
        std::make_error_code(
            std::errc::permission_denied
        )
    );
}

TEST_F(VmConfigTest, RelativeExecutableRejected)
{
    config_.executable = "bin/sh";

    EXPECT_FALSE(validate(config_).has_value());
}

TEST_F(VmConfigTest, InvalidEnvironmentRejected)
{
    config_.environment = {
        "INVALID_VARIABLE"
    };

    EXPECT_FALSE(validate(config_).has_value());
}

TEST_F(VmConfigTest, ReservedEnvironmentRejected)
{
    config_.environment = {
        "KRUN_INIT=/bin/sh"
    };

    EXPECT_FALSE(validate(config_).has_value());
}

TEST_F(VmConfigTest, NetworkingRejected)
{
    config_.networking_enabled = true;

    auto result = validate(config_);

    ASSERT_FALSE(result.has_value());

    EXPECT_EQ(
        result.error().code,
        std::make_error_code(
            std::errc::operation_not_supported
        )
    );
}

TEST_F(VmConfigTest, OversizedArgumentRejected)
{
    config_.arguments = {
        std::string(2048, 'a')
    };

    EXPECT_FALSE(validate(config_).has_value());
}

TEST_F(VmConfigTest, TooManyArgumentsRejected)
{
    config_.arguments.resize(
        4096,
        "argument"
    );

    EXPECT_FALSE(validate(config_).has_value());
}

TEST_F(VmConfigTest, QuotedArgumentRejected)
{
    config_.arguments = {
        "invalid\"argument"
    };

    EXPECT_FALSE(validate(config_).has_value());
}

TEST_F(VmConfigTest, MissingConsoleRejected)
{
    config_.console_log =
        test_directory_ / "missing.log";

    EXPECT_FALSE(validate(config_).has_value());
}

TEST_F(VmConfigTest, ConsoleSymlinkRejected)
{
    const auto link_path =
        test_directory_ / "console-link";

    std::error_code ec;

    fs::create_symlink(
        config_.console_log,
        link_path,
        ec
    );

    ASSERT_FALSE(ec);

    config_.console_log = link_path;

    EXPECT_FALSE(validate(config_).has_value());
}
