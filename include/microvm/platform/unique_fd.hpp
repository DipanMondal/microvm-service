#pragma once

namespace microvm::platform {
    class UniqueFd final {
        private:
            int fd_{-1};
        public:
            UniqueFd() noexcept = default;
            explicit UniqueFd(int fd) noexcept;

            ~UniqueFd() noexcept;

            UniqueFd(const UniqueFd&) = delete;
            UniqueFd& operator=(const UniqueFd&) = delete;

            UniqueFd(UniqueFd&&) noexcept;
            UniqueFd& operator=(UniqueFd&&) noexcept;

            [[nodiscard]] int get() const noexcept;
            [[nodiscard]] bool valid() const noexcept;
            [[nodiscard]] int release() noexcept;
            void reset(int fd=-1) noexcept;
            explicit operator bool() const noexcept;
    };

}
