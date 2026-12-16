#pragma once

#include <hv/hvcpu.hpp>
#include "hvmem.hpp"

namespace syle {

    /* Fixed-size heapless storage capacity for placement-constructed hvcpu_impl<Backend>. */
    inline constexpr size_t kHvCpuSlotBytes = 2048;

    /* Heapless value-owning handle for an in-place hvcpu_impl<Backend> (no raw hvcpu* in callers).
     * Active vCPUs must be drained via destroy() before destruction (fail-stop on leak). */
    class hvcpu_slot final {
        public:
            constexpr hvcpu_slot() noexcept = default;
            ~hvcpu_slot() noexcept {
                if (_occupied)
                    __builtin_trap();
            }
            hvcpu_slot(const hvcpu_slot &) = delete;
            hvcpu_slot &operator=(const hvcpu_slot &) = delete;
            hvcpu_slot(hvcpu_slot &&) = delete;
            hvcpu_slot &operator=(hvcpu_slot &&) = delete;

            [[nodiscard]] bool active() const noexcept {
                return _occupied;
            }

            [[nodiscard]] explicit operator bool() const noexcept {
                return _occupied;
            }

            [[nodiscard]] hvcpu &cpu() noexcept {
                if (!_occupied)
                    __builtin_trap();
                return *__builtin_launder(reinterpret_cast<hvcpu *>(_storage));
            }

            [[nodiscard]] const hvcpu &cpu() const noexcept {
                if (!_occupied)
                    __builtin_trap();
                return *__builtin_launder(reinterpret_cast<const hvcpu *>(_storage));
            }

            [[nodiscard]] hvcpu *operator->() noexcept {
                return &cpu();
            }

            [[nodiscard]] const hvcpu *operator->() const noexcept {
                return &cpu();
            }

            [[nodiscard]] hvcpu &operator*() noexcept {
                return cpu();
            }

            [[nodiscard]] const hvcpu &operator*() const noexcept {
                return cpu();
            }

            [[nodiscard]] hv_status destroy(hvmem &mem) noexcept {
                if (!_occupied)
                    return hv_status::ok;
                if (_mem_id != reinterpret_cast<uintptr_t>(&mem))
                    return hv_status::invalid_arg;
                const auto st = cpu().destroy();
                if (st != hv_status::ok)
                    return st;
                _occupied = false;
                _mem_id = 0;
                mem.release_vcpu();
                return hv_status::ok;
            }

        private:
            friend class hv;
            alignas(64) uint8_t _storage[kHvCpuSlotBytes]{};
            uintptr_t _mem_id{};
            bool _occupied{};
    };

}  // namespace syle
