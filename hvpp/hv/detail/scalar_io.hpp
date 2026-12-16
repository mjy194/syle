#pragma once

#include "../hv_types.hpp"

namespace syle::detail::scalar_io {

    /* Concrete backends serialize prepare and complete with entry, state
     * mutation and teardown. Synthetic CPUs use the same contract serially.
     * A device may have acted already: an ambiguous failure is terminal. */
    class retirement final {
        public:
            [[nodiscard]] bool pending() const noexcept {
                return __atomic_load_n(&_phase, __ATOMIC_ACQUIRE) == waiting;
            }

            [[nodiscard]] hv_status admission() const noexcept {
                const auto phase = __atomic_load_n(&_phase, __ATOMIC_ACQUIRE);
                return phase == idle ? hv_status::ok : phase == waiting ? hv_status::busy : hv_status::invalid_state;
            }

            template <class GetRegs>
            hv_status prepare_typed(hv_exit &ex, bool nested, bool can_commit, GetRegs get_regs) noexcept {
                ex.io = {};
                if (nested || ex.reason != exit_reason::io)
                    return hv_status::ok;
                if (!(ex.valid_fields & kHvExitValidQual))
                    return hv_status::hw_fault;
                if (ex.qual & 16u) // Verified string exit: keep the legacy path.
                    return hv_status::ok;
                constexpr uint32_t needed = kHvExitValidInsnLen | kHvExitValidScalarPioRegs;
                if ((ex.valid_fields & needed) != needed)
                    return hv_status::hw_fault; // No ticket, fallback or device submission.
                if (!can_commit)
                    return hv_status::unsupported;
                return prepare(ex, false, get_regs);
            }

            // Standalone synthetic/legacy implementations supply their own
            // coherent register view; typed hardware must use prepare_typed.
            template <class GetRegs>
            hv_status prepare(hv_exit &ex, bool nested, GetRegs get_regs) noexcept {
                ex.io = {};
                // Only scalar port instructions in the ordinary path. Leave MMIO,
                // string I/O and nested exits byte-for-byte in their legacy form.
                if (nested || ex.reason != exit_reason::io || (ex.qual & 16u))
                    return hv_status::ok;
                if (!ex.insn_len || ex.insn_len > 15u)
                    return hv_status::invalid_arg;
                const uint8_t width = static_cast<uint8_t>((ex.qual & 7u) + 1u);
                if (width != 1u && width != 2u && width != 4u)
                    return hv_status::invalid_arg;
                const auto port = static_cast<uint16_t>(ex.qual >> 16);
                const bool write = (ex.qual & 8u) == 0u;
                hv_gprs regs{};
                const auto st = get_regs(regs);
                if (st != hv_status::ok)
                    return st;
                // Match the existing bus path: reject before opening a
                // device transaction if the saved RIP cannot advance.
                if (regs.rip > UINT64_MAX - ex.insn_len)
                    return hv_status::invalid_arg;
                if (!_id.cpu)
                    _id.cpu = allocate_cookie();
                if (!_id.cpu || _id.sequence == UINT64_MAX)
                    return hv_status::invalid_state;
                ++_id.sequence;
                _rip = regs.rip;
                _length = static_cast<uint8_t>(ex.insn_len);
                _input_width = write ? 0u : width;
                ex.io = {_id, hv_io_kind::pio, write, width, port, regs.rax};
                __atomic_store_n(&_phase, waiting, __ATOMIC_RELEASE);
                return hv_status::ok;
            }

            template <class GetRegs, class SetRegs>
            hv_status complete(hv_io_id id, hv_io_reply reply, GetRegs get_regs, SetRegs set_regs) noexcept {
                if (!pending() || !(id == _id))
                    return hv_status::invalid_arg;
                if (reply.outcome == hv_io_outcome::rejected) {
                    // Only legal when the caller can prove there was no device effect.
                    __atomic_store_n(&_phase, idle, __ATOMIC_RELEASE);
                    return hv_status::ok;
                }
                hv_status st = hv_status::hw_fault;
                if (reply.outcome == hv_io_outcome::ok) {
                    hv_gprs regs{};
                    st = get_regs(regs);
                    if (st == hv_status::ok && regs.rip != _rip)
                        st = hv_status::invalid_state;
                    if (st == hv_status::ok) {
                        if (_input_width) {
                            const uint64_t mask = value_mask(_input_width);
                            const uint64_t val = reply.value & mask;
                            regs.rax = _input_width == 4u ? val : (regs.rax & ~mask) | val;
                        }
                        regs.rip += _length;
                        st = set_regs(regs);
                    }
                }
                __atomic_store_n(&_phase, st == hv_status::ok ? idle : failed, __ATOMIC_RELEASE);
                return st;
            }

        private:
            static uint64_t value_mask(uint8_t width) noexcept {
                return UINT64_MAX >> (64u - 8u * width);
            }

            // Only the first scalar access per CPU lifetime contends on this counter.
            static uint64_t allocate_cookie() noexcept {
                uint64_t current = __atomic_load_n(&_last_cookie, __ATOMIC_RELAXED);
                while (current != UINT64_MAX) {
                    if (__atomic_compare_exchange_n(&_last_cookie, &current, current + 1u, false,
                                                   __ATOMIC_RELAXED, __ATOMIC_RELAXED))
                        return current + 1u;
                }
                return 0u;
            }

            static inline constinit uint64_t _last_cookie{};
            static constexpr uint8_t idle = 0u, waiting = 1u, failed = 2u;
            hv_io_id _id{};
            uint64_t _rip{};
            uint8_t _length{}, _input_width{}, _phase{};
    };

}  // namespace syle::detail::scalar_io
