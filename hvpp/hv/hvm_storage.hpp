#pragma once

#include <cstdint>

#include <hv/hvcpu.hpp>
#include <hv/hv_types.hpp>
#include "mmu.hpp"
#include "../support/aperture_gate.hpp"

// Bounded HVM storage shared by the HVM and the CPU backend instantiation.
// Not a VM-facing interface.

namespace syle {
    class hv;
    class hvcpu_slot;

    // Per-VM Stage-2 address space (EPT / NPT) owner.
    // Value-semantic Stage-2 mode needs no make_mem factory: it snapshots the
    // hv instance's MMU dispatch table by value (zero raw pointers, zero global state).
    class hvmem final {
        public:
            hvmem() noexcept = default;
            ~hvmem() noexcept;
            hvmem(const hvmem &) = delete;
            hvmem &operator=(const hvmem &) = delete;

            // Stage-2 address space interface (shared across all vCPUs of one VM).
            [[nodiscard]] hv_status init(hv &host, uint16_t space_id) noexcept;
            [[nodiscard]] hv_status destroy(hv &host) noexcept;
            [[nodiscard]] hv_status map(uint64_t gpa, uint64_t hpa, uint64_t size, mem_perm perm) noexcept;
            [[nodiscard]] hv_status unmap(uint64_t gpa, uint64_t size) noexcept;
            [[nodiscard]] hv_status protect(uint64_t gpa, uint64_t size, mem_perm perm) noexcept;
            [[nodiscard]] hv_status flush() noexcept;

            // Managed Stage-2 address space interface (external page-table backing + sole revocable hv::mmu view).
            [[nodiscard]] hv_status acquire_managed(hv &host) noexcept;
            [[nodiscard]] hv_status init_managed(unsigned phys_addr_bits, const stage2_table_ops &tables,
                                                 const stage2_control_ops &ctrl, uint64_t &out_root_token) noexcept;
            [[nodiscard]] hv_status borrow_mmu(hv_mmu &out) noexcept;
            void revoke_mmu() noexcept;
            [[nodiscard]] bool can_edit() const noexcept;
            [[nodiscard]] hv_mmu_rc translate(uint64_t gpa, hv_mmu_map &out) const noexcept;
            [[nodiscard]] hv_status close_managed() noexcept;
            [[nodiscard]] hv_status release_managed(hv &host) noexcept;

            [[nodiscard]] bool managed_active() const noexcept {
                return _managed_slot != kInvalidManagedSlot;
            }

            [[nodiscard]] bool valid() const noexcept {
                return root_pa() != 0 && !_stage2_quarantined;
            }

            [[nodiscard]] bool accepts_vcpu() const noexcept {
                if (!valid())
                    return false;
                if (_managed_slot != kInvalidManagedSlot)
                    return _managed.accepts_vcpu && _managed.accepts_vcpu(_managed_slot);
                return true;
            }

            [[nodiscard]] bool stage2_quarantined() const noexcept {
                return _stage2_quarantined;
            }

            [[nodiscard]] bool bound_to(const hv &host) const noexcept;

            [[nodiscard]] uint64_t root_pa() const noexcept {
                if (_managed_slot != kInvalidManagedSlot)
                    return root_token() & ~UINT64_C(0xfff);
                return _root_pa;
            }

            [[nodiscard]] uint64_t root_token() const noexcept {
                if (_managed_slot != kInvalidManagedSlot)
                    return _managed.root_token ? _managed.root_token(_managed_slot) : 0u;
                return _root_token;
            }

            [[nodiscard]] uint16_t space_id() const noexcept {
                return _space_id;
            }

            [[nodiscard]] uint32_t stage2_generation() const noexcept {
                return _stage2_generation;
            }

            [[nodiscard]] uint32_t active_vcpus() const noexcept {
                return _active_vcpus;
            }

            [[nodiscard]] bool closed() const noexcept;

        private:
            friend class hv;
            friend class hvcpu_slot;

            [[nodiscard]] bool acquire_vcpu() noexcept {
                if (!accepts_vcpu() || _active_vcpus == UINT32_MAX)
                    return false;
                ++_active_vcpus;
                return true;
            }

            void release_vcpu() noexcept {
                if (_active_vcpus == 0)
                    __builtin_trap();
                --_active_vcpus;
            }

            struct stage2_ops {
                    hv_status (*destroy)(uint64_t root_pa) noexcept {};
                    hv_status (*map)(uint64_t root_pa, uint64_t gpa, uint64_t hpa, uint64_t size,
                                     mem_perm perm) noexcept {};
                    hv_status (*unmap)(uint64_t root_pa, uint64_t gpa, uint64_t size) noexcept {};
                    hv_status (*protect)(uint64_t root_pa, uint64_t gpa, uint64_t size, mem_perm perm) noexcept {};
                    hv_status (*flush)(uint16_t space_id, uint64_t root_token) noexcept {};
            };

            struct managed_stage2_ops {
                    hv_status (*init)(uint32_t slot, unsigned phys_addr_bits, const stage2_table_ops &tables,
                                      const stage2_control_ops &ctrl, uint64_t &out_root_pa,
                                      uint64_t &out_root_token) noexcept {};
                    hv_status (*borrow)(uint32_t slot, hv_mmu &out) noexcept {};
                    void (*revoke)(uint32_t slot) noexcept {};
                    bool (*can_edit)(uint32_t slot) noexcept {};
                    hv_mmu_rc (*translate)(uint32_t slot, uint64_t gpa, hv_mmu_map &out) noexcept {};
                    uint64_t (*root_token)(uint32_t slot) noexcept {};
                    bool (*accepts_vcpu)(uint32_t slot) noexcept {};
                    hv_status (*close)(uint32_t slot) noexcept {};
                    hv_status (*release)(uint32_t slot) noexcept {};
            };

            static constexpr uint32_t kInvalidManagedSlot = UINT32_MAX;

            // Stage-2 MMU root state (value-snapshotted ops, no raw pointer to hv).
            stage2_ops _stage2{};
            managed_stage2_ops _managed{};
            uint32_t _managed_slot{kInvalidManagedSlot};
            uintptr_t _owner_id{};
            uint64_t _owner_epoch{};
            uint64_t _root_pa{};
            uint64_t _root_token{};
            uint16_t _space_id{};
            uint32_t _stage2_generation{};
            uint32_t _active_vcpus{};
            bool _stage2_quarantined{};
    };
}  // namespace syle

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

namespace syle::detail {

    // HVM-owned set of already-unmapped GPA apertures. Shared access spans
    // both Stage-2 edits and vCPU entry/exit; install/revoke are exclusive.
    class memory_breakpoints final {
        public:
            static constexpr uint64_t kPage = 4096u;
            static constexpr uint64_t kLimit = UINT64_C(1) << 48;
            static constexpr uint64_t kMaxSize = kPage * 64u;
            static constexpr unsigned kCapacity = 16u;

            [[nodiscard]] static bool valid_range(uint64_t gpa, uint64_t size) noexcept {
                return size && size <= kMaxSize && !(gpa & (kPage - 1u)) &&
                       !(size & (kPage - 1u)) && gpa < kLimit && size <= kLimit - gpa;
            }

            [[nodiscard]] aperture_gate &gate() const noexcept { return _gate; }

            // The caller pins the range set, and its own range cannot wrap.
            [[nodiscard]] bool overlaps(uint64_t gpa, uint64_t size) const noexcept {
                for (const auto &r : _ranges)
                    if (r.id && gpa < r.gpa + r.size && r.gpa < gpa + size)
                        return true;
                return false;
            }

            // Called only with the exclusive gate and a live, published MMU.
            [[nodiscard]] hv_status arm(const hv_mmu &mmu, uint64_t gpa, uint64_t size, uint64_t &id) noexcept {
                if (overlaps(gpa, size))
                    return hv_status::invalid_arg;
                if (_last_id == UINT64_MAX)
                    return hv_status::invalid_state;
                range *free = nullptr;
                for (auto &r : _ranges)
                    if (!r.id) {
                        free = &r;
                        break;
                    }
                if (!free)
                    return hv_status::no_memory;
                for (uint64_t off = 0; off < size; off += kPage) {
                    hv_mmu_map mapping{};
                    const auto rc = mmu.xlate(gpa + off, mapping);
                    if (rc != hv_mmu_rc::miss)
                        return rc == hv_mmu_rc::ok ? hv_status::invalid_arg : hv_status::hw_fault;
                }
                id = ++_last_id;
                *free = {gpa, size, id};
                return hv_status::ok;
            }

            [[nodiscard]] hv_status clear(uint64_t id) noexcept {
                if (!id)
                    return hv_status::invalid_arg;
                for (auto &r : _ranges)
                    if (r.id == id) {
                        r = {};
                        return hv_status::ok;
                    }
                return hv_status::invalid_arg;
            }

            void clear_all() noexcept {
                for (auto &r : _ranges)
                    r = {};
                // Do not reuse old IDs when the owner rebinds the MMU view.
            }

            // Raw exit bits are not a decoded access. Only the already
            // verified final-data observation is accepted as a typed hit.
            [[nodiscard]] hv_status observe(hv_exit &ex) const noexcept {
                if (ex.reason != exit_reason::ept_npt_violation)
                    return hv_status::ok;
                for (const auto &r : _ranges) {
                    if (!r.id)
                        continue;
                    // With any watch active, an unknown GPA cannot prove
                    // non-membership. Do not hand it to legacy dispatch.
                    if (!(ex.valid_fields & kHvExitValidGuestPhys))
                        return hv_status::hw_fault;
                    if (ex.guest_phys < r.gpa || ex.guest_phys - r.gpa >= r.size)
                        continue;
                    const auto data = ex.translated_data();
                    if (data.kind != hv_translated_data_kind::read && data.kind != hv_translated_data_kind::write)
                        return hv_status::hw_fault; // Never dispatch an ambiguous hit as legacy MMIO.
                    ex.memory_breakpoint = {r.id, data.guest_phys, data.kind};
                    ex.reason = exit_reason::memory_breakpoint;
                    break;
                }
                return hv_status::ok;
            }

        private:
            struct range {
                    uint64_t gpa{}, size{}, id{};
            };
            mutable aperture_gate _gate{};
            range _ranges[kCapacity]{};
            uint64_t _last_id{};
    };

}  // namespace syle::detail
