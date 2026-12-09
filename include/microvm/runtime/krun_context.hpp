#pragma once

#include <microvm/core/error.hpp>

#include <cstdint>
#include <optional>

namespace microvm::runtime {

    class KrunContext final {
        public:
            [[nodiscard]] static Result<KrunContext> create();

            ~KrunContext() noexcept;

            KrunContext(const KrunContext&) = delete;
            KrunContext& operator=(const KrunContext&) = delete;

            KrunContext(KrunContext&& other) noexcept;
            KrunContext& operator=(KrunContext&& other) noexcept;

            [[nodiscard]] bool valid() const noexcept;

            [[nodiscard]] std::uint32_t id() const;

            [[nodiscard]] Result<void> start() &&;

        private:
            explicit KrunContext(std::uint32_t id) noexcept;

            std::optional<std::uint32_t> id_;
    };

} // namespace microvm::runtime
