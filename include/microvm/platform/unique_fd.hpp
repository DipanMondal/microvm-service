#pragma once

namespace microvm::platform {
    class UniqueFd {
        private:
            int _fd;
        public:
            UniqueFd() noexcept = default;
            explicit UniqueFd(int fd) noexcept;

            ~UniqueFd() noexcept;

            UniqueFd(const UniqueFd&) = delete;
            UniqueFd& operator=(const UniqueFd&) = delete;

            UniqueFd(const UniqueFd&&) noexcept;
            UniqueFd& operator=(const UniqueFd&&) noexcept;

            [[nodiscard]] int get() const noexcept;
            [[nodiscard]] bool valid() const noexcept;
            [[nodiscard]] int release() noexcept;
            void reset(int fd=-1) noexcept;
            explicit operator bool() const noexcept;
    };

}
