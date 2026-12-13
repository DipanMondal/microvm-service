
#include <microvm/storage/rootfs_factory.hpp>

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <type_traits>
#include <utility>

namespace fs = std::filesystem;

using namespace microvm::storage;

static_assert(
    !std::is_copy_constructible_v<RootFilesystem>
);

static_assert(
    !std::is_copy_assignable_v<RootFilesystem>
);

static_assert(
    std::is_nothrow_move_constructible_v<RootFilesystem>
);

static_assert(
    !std::is_move_assignable_v<RootFilesystem>
);

class RootfsTest : public ::testing::Test {
protected:
    fs::path test_directory_;
    RootfsConfig config_;

    void SetUp() override
    {
        char pattern[] =
            "/tmp/microvm-storage-test-XXXXXX";

        const char* directory =
            ::mkdtemp(pattern);

        ASSERT_NE(directory, nullptr);

        test_directory_ = directory;

        config_.base_directory =
            test_directory_ / "instances";

        config_.busybox_binary =
            test_directory_ / "fake-busybox";

        config_.workload_script =
            "#!/bin/sh\nexit 0\n";

        std::error_code ec;

        fs::create_directory(
            config_.base_directory,
            ec
        );

        ASSERT_FALSE(ec);

        fs::permissions(
            config_.base_directory,
            fs::perms::owner_all,
            fs::perm_options::replace,
            ec
        );

        ASSERT_FALSE(ec);

        std::ofstream binary{
            config_.busybox_binary
        };

        binary << "FAKE_BUSYBOX_TEST_CONTENT";
        binary.close();

        ASSERT_TRUE(binary.good());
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

TEST_F(RootfsTest, CreatesExpectedLayout)
{
    auto filesystem =
        RootfsFactory::create(config_);

    ASSERT_TRUE(filesystem.has_value());

    EXPECT_TRUE(filesystem->valid());

    const auto root = filesystem->rootfs();

    EXPECT_TRUE(fs::is_directory(root));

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

        EXPECT_TRUE(
            fs::is_directory(root / name)
        );
    }

    EXPECT_TRUE(
        fs::is_regular_file(root / "bin/busybox")
    );

    EXPECT_TRUE(
        fs::is_symlink(root / "bin/sh")
    );

    EXPECT_EQ(
        fs::read_symlink(root / "bin/sh"),
        fs::path{"busybox"}
    );

    EXPECT_TRUE(
        fs::is_regular_file(root / "smoke.sh")
    );

    EXPECT_TRUE(
        fs::is_regular_file(root / "etc/passwd")
    );

    EXPECT_TRUE(
        fs::is_regular_file(root / "etc/group")
    );

    EXPECT_TRUE(
        fs::is_regular_file(
            filesystem->console_log()
        )
    );

    EXPECT_EQ(
        filesystem->console_log().parent_path(),
        filesystem->directory()
    );

    EXPECT_EQ(
        fs::status(
            filesystem->directory()
        ).permissions() & fs::perms::mask,

        fs::perms::owner_all
    );

    EXPECT_EQ(
        fs::status(
            root / "tmp"
        ).permissions() & fs::perms::mask,

        fs::perms::all |
        fs::perms::sticky_bit
    );
}

TEST_F(RootfsTest, CreatesUniqueInstances)
{
    auto first =
        RootfsFactory::create(config_);

    auto second =
        RootfsFactory::create(config_);

    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(second.has_value());

    EXPECT_NE(
        first->directory(),
        second->directory()
    );

    EXPECT_NE(
        first->rootfs(),
        second->rootfs()
    );
}

TEST_F(RootfsTest, InstanceFilesAreIndependent)
{
    auto first =
        RootfsFactory::create(config_);

    auto second =
        RootfsFactory::create(config_);

    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(second.has_value());

    {
        std::ofstream output{
            first->rootfs() / "bin/busybox",
            std::ios::trunc
        };

        output << "CHANGED";

        ASSERT_TRUE(output.good());
    }

    std::ifstream second_binary{
        second->rootfs() / "bin/busybox"
    };

    std::string content;

    std::getline(
        second_binary,
        content
    );

    EXPECT_EQ(
        content,
        "FAKE_BUSYBOX_TEST_CONTENT"
    );

    std::ifstream original{
        config_.busybox_binary
    };

    std::getline(original, content);

    EXPECT_EQ(
        content,
        "FAKE_BUSYBOX_TEST_CONTENT"
    );
}

TEST_F(RootfsTest, DestructorRemovesInstance)
{
    fs::path instance_path;

    {
        auto filesystem =
            RootfsFactory::create(config_);

        ASSERT_TRUE(filesystem.has_value());

        instance_path =
            filesystem->directory();

        EXPECT_TRUE(
            fs::exists(instance_path)
        );
    }

    EXPECT_FALSE(
        fs::exists(instance_path)
    );
}

TEST_F(RootfsTest, MoveTransfersOwnership)
{
    auto source =
        RootfsFactory::create(config_);

    ASSERT_TRUE(source.has_value());

    const auto instance_path =
        source->directory();

    RootFilesystem destination{
        std::move(*source)
    };

    EXPECT_FALSE(source->valid());

    EXPECT_TRUE(destination.valid());

    EXPECT_EQ(
        destination.directory(),
        instance_path
    );

    EXPECT_TRUE(
        fs::exists(instance_path)
    );

    EXPECT_TRUE(
        source->rootfs().empty()
    );
}

TEST_F(RootfsTest, ExplicitCleanupIsIdempotent)
{
    auto filesystem =
        RootfsFactory::create(config_);

    ASSERT_TRUE(filesystem.has_value());

    const auto instance_path =
        filesystem->directory();

    ASSERT_TRUE(
        filesystem->cleanup().has_value()
    );

    EXPECT_FALSE(filesystem->valid());

    EXPECT_FALSE(
        fs::exists(instance_path)
    );

    EXPECT_TRUE(
        filesystem->cleanup().has_value()
    );
}

TEST_F(RootfsTest, MissingBusyboxLeavesNoInstance)
{
    config_.busybox_binary =
        test_directory_ / "missing-busybox";

    auto filesystem =
        RootfsFactory::create(config_);

    EXPECT_FALSE(filesystem.has_value());

    EXPECT_TRUE(
        fs::is_empty(config_.base_directory)
    );
}

TEST_F(RootfsTest, RejectsNonPrivateBase)
{
    fs::permissions(
        config_.base_directory,
        fs::perms::owner_all |
        fs::perms::others_read,
        fs::perm_options::replace
    );

    auto filesystem =
        RootfsFactory::create(config_);

    ASSERT_FALSE(filesystem.has_value());

    EXPECT_EQ(
        filesystem.error().code,
        std::make_error_code(
            std::errc::permission_denied
        )
    );
}

TEST_F(RootfsTest, RejectsEmptyWorkload)
{
    config_.workload_script.clear();

    auto filesystem =
        RootfsFactory::create(config_);

    EXPECT_FALSE(filesystem.has_value());

    EXPECT_TRUE(
        fs::is_empty(config_.base_directory)
    );
}

TEST_F(RootfsTest, CleanupDoesNotFollowSymlink)
{
    auto filesystem =
        RootfsFactory::create(config_);

    ASSERT_TRUE(filesystem.has_value());

    // The target exists outside the VM instance.
    fs::create_symlink(
        config_.busybox_binary,
        filesystem->rootfs() / "external-link"
    );

    ASSERT_TRUE(
        filesystem->cleanup().has_value()
    );

    // Removing the VM must not remove the target.
    EXPECT_TRUE(
        fs::exists(config_.busybox_binary)
    );
}
