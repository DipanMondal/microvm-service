#include <microvm/runtime/krun_context.hpp>

#include <libkrun.h>

#include <cerrno>
#include <cstdio>
#include <utility>

namespace microvm::runtime {

namespace {

    void free_context(
        std::optional<std::uint32_t>& id) noexcept {
        const auto old_id = std::exchange(id, std::nullopt);

        if (!old_id) {
            return;
        }

        const int saved_errno = errno;

        const auto rc = krun_free_ctx(*old_id);

        if (rc != 0) {
            std::fprintf(
                stderr,
                "krun_free_ctx(%u) failed: rc=%d\n",
                static_cast<unsigned>(*old_id),
                static_cast<int>(rc)
            );
        }

        errno = saved_errno;
    }

} // anonymous namespace


    KrunContext::KrunContext(std::uint32_t id) noexcept : id_{id} {}


    Result<KrunContext> KrunContext::create() {
        const auto rc = krun_create_ctx();

        if (rc < 0) {
            return std::unexpected(Error{
                "krun_create_ctx",
                std::error_code{-rc,std::generic_category()}
            });
        }

        return KrunContext{
            static_cast<std::uint32_t>(rc)
        };
    }


    KrunContext::~KrunContext() noexcept {
        free_context(id_);
    }


    KrunContext::KrunContext(KrunContext&& other) noexcept
    : id_{std::exchange(
        other.id_,
        std::nullopt
    )}
{
}


    KrunContext& KrunContext::operator=(KrunContext&& other) noexcept {
        if (this != &other) {
            free_context(id_);

            id_ = std::exchange(other.id_, std::nullopt);
        }

        return *this;
    }


    bool KrunContext::valid() const noexcept {
        return id_.has_value();
    }


    std::uint32_t KrunContext::id() const {
        return id_.value();
    }


    Result<void> KrunContext::start() && {
        if (!valid()) {
            return std::unexpected(Error{
                "krun_start_enter",
                std::make_error_code(std::errc::invalid_argument)
            });
        }

        const auto ctx_id = *id_;

        // Relinquish ownership before entering libkrun.
        id_.reset();

        const auto rc = krun_start_enter(ctx_id);

        // A successful VM launch normally never returns.
        if (rc < 0) {
            return std::unexpected(Error{
                "krun_start_enter",
                std::error_code{
                    -rc,
                    std::generic_category()
                }
            });
        }

        return std::unexpected(Error{
            "krun_start_enter unexpectedly returned",
            std::make_error_code(
                std::errc::protocol_error
            )
        });
    }

} // namespace microvm::runtime
