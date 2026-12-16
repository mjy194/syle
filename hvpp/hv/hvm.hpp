#pragma once

#include "hvcpu.hpp"
#include "detail/memory_breakpoints.hpp"
#include "../support/aperture_gate.hpp"

namespace syle {

    class vm;

    /* One Guest's managed Stage-2 domain and CPU membership. Construct in host
     * storage, not on a kernel stack. The management owner serializes host
     * lifecycle and use of non-owning CPU handles. A nonblocking membership
     * guard also excludes HVM lifetime changes while VM borrows its topology.
     * hvmem and hvcpu_slot both fail-stop if not drained. */
    class hvm final {
        public:
            static constexpr uint32_t kMaxCpus = 128u;

            hvm() noexcept = default;
            hvm(const hvm &) = delete;
            hvm &operator=(const hvm &) = delete;

            [[nodiscard]] hv_status init_memory(unsigned bits, const stage2_table_ops &tables,
                                                 const stage2_control_ops &control) noexcept {
                detail::aperture_borrow membership(_membership);
                if (!membership)
                    return hv_status::busy;
                if (!_owner || _closing || _initialized)
                    return hv_status::invalid_state;
                uint64_t token{};
                const auto st = _mem.init_managed(bits, tables, control, token);
                _initialized = st == hv_status::ok;
                return st;
            }

            [[nodiscard]] bool bound_to(const hv &owner) const noexcept {
                detail::aperture_borrow membership(_membership);
                return membership && bound_to_locked(owner);
            }

            [[nodiscard]] hv_status make_cpu(uint32_t id) noexcept;
            [[nodiscard]] hv_status destroy_cpu(uint32_t id) noexcept;
            // Management-only, externally serialized inspection. A raw CPU
            // handle does not pin a slot; VM uses the guard with its member.
            [[nodiscard]] hvcpu *cpu(uint32_t id) noexcept { return cpu_locked(id); }
            [[nodiscard]] uint32_t active_cpus() const noexcept { return _mem.active_vcpus(); }
            [[nodiscard]] hv_status close() noexcept;

            // Ordinary Intel VMX, a 4 KiB-aligned unmapped GPA span in the
            // published view; no permission edits, instruction emulation or RAM overlay.
            [[nodiscard]] hv_status set_memory_breakpoint(uint64_t gpa, uint64_t size, uint64_t &out_id) noexcept;
            [[nodiscard]] hv_status clear_memory_breakpoint(uint64_t id) noexcept;

        private:
            friend class hv;
            friend class hvcpu;
            friend class vm;

            // A VM takes its aperture gate first, then this domain's
            // membership guard; both acquisitions are nonblocking. No HVM
            // operation acquires a VM gate. The owning VM must also hold the
            // guard across its corresponding wrapper/lease changes.
            [[nodiscard]] bool bound_to_locked(const hv &owner) const noexcept {
                return _owner == &owner && !_closing && _initialized && _mem.bound_to(owner);
            }

            [[nodiscard]] hvcpu *cpu_locked(uint32_t id) noexcept {
                return id < kMaxCpus && _slots[id].active() ? &_slots[id].cpu() : nullptr;
            }

            [[nodiscard]] bool breakpoint_platform_locked() const noexcept;

            [[nodiscard]] hv_status borrow_mmu_locked(const vm &holder, const hv *expected_owner, hv_mmu &out,
                                                      bool breakpoint_client) noexcept {
                out = {};
                if (!_owner || (expected_owner && expected_owner != _owner) || !bound_to_locked(*_owner))
                    return hv_status::invalid_state;
                if (_borrower || (breakpoint_client && _mem.active_vcpus() != 0u))
                    return hv_status::busy;
                if (breakpoint_client && !breakpoint_platform_locked())
                    return hv_status::unsupported;
                const auto st = _mem.borrow_mmu(out);
                if (st != hv_status::ok)
                    return st;
                if (!out.bound()) {
                    _mem.revoke_mmu();
                    return hv_status::invalid_state;
                }
                if (breakpoint_client)
                    _breakpoint_view = out;
                _breakpoint_client = breakpoint_client;
                _borrower = &holder;
                return hv_status::ok;
            }

            [[nodiscard]] bool return_mmu_locked(const vm &holder) noexcept {
                if (_borrower != &holder)
                    return false;
                for (bool attached : _attached)
                    if (attached)
                        return false;
                if (_breakpoint_client) {
                    if (_mem.active_vcpus() != 0u)
                        return false;
                    detail::aperture_borrow bp_edit(_breakpoints.gate());
                    if (!bp_edit)
                        return false;
                    _breakpoints.clear_all();
                    _breakpoint_view = {};
                    _breakpoint_client = false;
                }
                _mem.revoke_mmu();
                _borrower = nullptr;
                return true;
            }

            [[nodiscard]] bool attach_cpu_locked(const vm &holder, uint32_t id, const hvcpu &member) noexcept {
                if (id >= kMaxCpus || _borrower != &holder || _closing || cpu_locked(id) != &member || _attached[id])
                    return false;
                _attached[id] = true;
                return true;
            }

            [[nodiscard]] bool detach_cpu_locked(const vm &holder, uint32_t id, const hvcpu &member) noexcept {
                if (id >= kMaxCpus || _borrower != &holder || cpu_locked(id) != &member || !_attached[id] ||
                    member.io_pending())
                    return false;
                _attached[id] = false;
                return true;
            }

            [[nodiscard]] bool sole_attached_locked(const vm &holder, uint32_t id, const hvcpu &member) noexcept {
                return _borrower == &holder && _initialized && !_closing && _mem.active_vcpus() == 1u &&
                       id < kMaxCpus && _attached[id] && cpu_locked(id) == &member;
            }

            mutable detail::aperture_gate _membership{};
            hv *_owner{};
            hv_cpu_controls _controls{};
            bool _initialized{};
            bool _closing{};
            bool _root_closed{};
            const vm *_borrower{};
            bool _attached[kMaxCpus]{};
            // Established before the first CPU and revoked only after the
            // last CPU is destroyed. CPU readers see a stable opt-in mode.
            bool _breakpoint_client{};
            hv_mmu _breakpoint_view{};
            detail::memory_breakpoints _breakpoints{};
            hvmem _mem{};
            hvcpu_slot _slots[kMaxCpus]{};
    };

}  // namespace syle
