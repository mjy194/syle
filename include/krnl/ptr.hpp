#ifndef SYLE_KRNL_PTR_HPP
#define SYLE_KRNL_PTR_HPP

#include <cstddef>
#include <cstdint>

namespace krnl {

    /* Non-owning typed view over an address already admitted by the kernel.
     * It never releases or unmaps the underlying resource. */
    template <class T = std::byte>
    class ptr final {
        public:
            constexpr ptr() noexcept = default;

            [[nodiscard]] explicit operator bool() const noexcept {
                return _address != 0u;
            }

            [[nodiscard]] T *get() const noexcept {
                return reinterpret_cast<T *>(_address);
            }

            [[nodiscard]] T &operator*() const noexcept {
                return *get();
            }

            [[nodiscard]] T *operator->() const noexcept {
                return get();
            }

            /* Construct from an address already admitted by the caller's
             * memory service. ptr does not validate, map, or own it. */
            explicit constexpr ptr(uintptr_t address) noexcept : _address(address) {}

        private:
            uintptr_t _address{};
    };

}  // namespace krnl

#endif /* SYLE_KRNL_PTR_HPP */
