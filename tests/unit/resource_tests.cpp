
#include <microvm/platform/unique_fd.hpp>
#include <microvm/runtime/krun_context.hpp>

#include <gtest/gtest.h>
#include <libkrun.h>

#include <cerrno>
#include <cstdint>
#include <system_error>
#include <type_traits>
#include <utility>

#include <fcntl.h>
#include <unistd.h>

using microvm::platform::UniqueFd;
using microvm::runtime::KrunContext;

namespace {

int open_test_fd()
{
    return ::open(
        "/dev/null",
        O_RDONLY | O_CLOEXEC
    );
}

bool descriptor_is_closed(int fd)
{
    errno = 0;

    const int result = ::fcntl(fd, F_GETFD);
    const int error = errno;

    return result == -1 && error == EBADF;
}

} // anonymous namespace

// =====================================
// Compile-time ownership guarantees
// =====================================

static_assert(
    !std::is_copy_constructible_v<UniqueFd>
);

static_assert(
    !std::is_copy_assignable_v<UniqueFd>
);

static_assert(
    std::is_nothrow_move_constructible_v<UniqueFd>
);

static_assert(
    std::is_nothrow_move_assignable_v<UniqueFd>
);

static_assert(
    !std::is_copy_constructible_v<KrunContext>
);

static_assert(
    !std::is_copy_assignable_v<KrunContext>
);

static_assert(
    std::is_nothrow_move_constructible_v<KrunContext>
);

static_assert(
    std::is_nothrow_move_assignable_v<KrunContext>
);

// =====================================
// UniqueFd tests
// =====================================

TEST(UniqueFdTest, DefaultConstruction)
{
    UniqueFd fd;

    EXPECT_FALSE(fd.valid());
    EXPECT_FALSE(static_cast<bool>(fd));
    EXPECT_EQ(fd.get(), -1);
}

TEST(UniqueFdTest, AdoptDescriptor)
{
    UniqueFd fd{open_test_fd()};

    ASSERT_TRUE(fd.valid());

    EXPECT_GE(
        ::fcntl(fd.get(), F_GETFD),
        0
    );
}

TEST(UniqueFdTest, DestructorClosesDescriptor)
{
    const int raw = open_test_fd();

    ASSERT_GE(raw, 0);

    {
        UniqueFd fd{raw};

        EXPECT_TRUE(fd.valid());
    }

    EXPECT_TRUE(descriptor_is_closed(raw));
}

TEST(UniqueFdTest, MoveConstruction)
{
    UniqueFd source{open_test_fd()};

    ASSERT_TRUE(source.valid());

    const int raw = source.get();

    UniqueFd destination{std::move(source)};

    EXPECT_FALSE(source.valid());
    EXPECT_TRUE(destination.valid());
    EXPECT_EQ(destination.get(), raw);
}

TEST(UniqueFdTest, MoveAssignment)
{
    UniqueFd source{open_test_fd()};
    UniqueFd destination{open_test_fd()};

    ASSERT_TRUE(source.valid());
    ASSERT_TRUE(destination.valid());

    const int source_fd = source.get();
    const int old_destination = destination.get();

    destination = std::move(source);

    EXPECT_FALSE(source.valid());
    EXPECT_EQ(destination.get(), source_fd);

    EXPECT_TRUE(
        descriptor_is_closed(old_destination)
    );
}

TEST(UniqueFdTest, ReleasePreservesDescriptor)
{
    UniqueFd owner{open_test_fd()};

    ASSERT_TRUE(owner.valid());

    const int raw = owner.release();

    // Re-adopt so the test cannot leak the descriptor.
    UniqueFd new_owner{raw};

    EXPECT_FALSE(owner.valid());

    EXPECT_GE(
        ::fcntl(raw, F_GETFD),
        0
    );
}

TEST(UniqueFdTest, ResetClosesDescriptor)
{
    UniqueFd fd{open_test_fd()};

    ASSERT_TRUE(fd.valid());

    const int raw = fd.get();

    fd.reset();

    EXPECT_FALSE(fd.valid());
    EXPECT_TRUE(descriptor_is_closed(raw));
}

TEST(UniqueFdTest, ResetWithSameDescriptor)
{
    UniqueFd fd{open_test_fd()};

    ASSERT_TRUE(fd.valid());

    const int raw = fd.get();

    fd.reset(raw);

    EXPECT_EQ(fd.get(), raw);
    EXPECT_GE(::fcntl(raw, F_GETFD), 0);
}

TEST(UniqueFdTest, SelfMoveAssignment)
{
    UniqueFd fd{open_test_fd()};

    ASSERT_TRUE(fd.valid());

    const int raw = fd.get();

    auto& same = fd;

    fd = std::move(same);

    EXPECT_EQ(fd.get(), raw);
    EXPECT_GE(::fcntl(raw, F_GETFD), 0);
}

TEST(UniqueFdTest, CleanupPreservesErrno)
{
    UniqueFd fd{open_test_fd()};

    ASSERT_TRUE(fd.valid());

    errno = EINVAL;

    fd.reset();

    const int saved = errno;

    EXPECT_EQ(saved, EINVAL);
}

// =====================================
// KrunContext tests
// =====================================

TEST(KrunContextTest, FactoryCreation)
{
    auto context = KrunContext::create();

    ASSERT_TRUE(context.has_value());
    EXPECT_TRUE(context->valid());

    EXPECT_EQ(
        krun_set_vm_config(
            context->id(),
            1,
            128
        ),
        0
    );
}

TEST(KrunContextTest, MoveConstruction)
{
    auto source = KrunContext::create();

    ASSERT_TRUE(source.has_value());

    const auto original_id = source->id();

    KrunContext destination{
        std::move(*source)
    };

    EXPECT_FALSE(source->valid());
    EXPECT_TRUE(destination.valid());
    EXPECT_EQ(destination.id(), original_id);
}

TEST(KrunContextTest, DestructorFreesContext)
{
    std::uint32_t old_id{};

    {
        auto context = KrunContext::create();

        ASSERT_TRUE(context.has_value());

        old_id = context->id();
    }

    EXPECT_EQ(
        krun_set_vm_config(old_id, 1, 128),
        -ENOENT
    );
}

TEST(KrunContextTest, MoveAssignmentFreesOldContext)
{
    auto source = KrunContext::create();
    auto destination = KrunContext::create();

    ASSERT_TRUE(source.has_value());
    ASSERT_TRUE(destination.has_value());

    const auto source_id = source->id();
    const auto old_id = destination->id();

    *destination = std::move(*source);

    EXPECT_FALSE(source->valid());

    EXPECT_EQ(
        destination->id(),
        source_id
    );

    EXPECT_EQ(
        krun_set_vm_config(old_id, 1, 128),
        -ENOENT
    );

    EXPECT_EQ(
        krun_set_vm_config(source_id, 1, 128),
        0
    );
}

TEST(KrunContextTest, SelfMoveAssignment)
{
    auto context = KrunContext::create();

    ASSERT_TRUE(context.has_value());

    const auto original_id = context->id();

    auto& same = *context;

    *context = std::move(same);

    EXPECT_TRUE(context->valid());
    EXPECT_EQ(context->id(), original_id);
}

TEST(KrunContextTest, InvalidContextCannotStart)
{
    auto source = KrunContext::create();

    ASSERT_TRUE(source.has_value());

    KrunContext destination{
        std::move(*source)
    };

    ASSERT_FALSE(source->valid());
    ASSERT_TRUE(destination.valid());

    // This is safe because the context is invalid.
    auto result = std::move(*source).start();

    ASSERT_FALSE(result.has_value());

    EXPECT_EQ(
        result.error().code,
        std::make_error_code(
            std::errc::invalid_argument
        )
    );
}
