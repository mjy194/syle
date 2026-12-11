#pragma once
#include <cstdint>

#include "abi/mmu.hpp"
#include "hv_types.hpp"

namespace syle {
    class hv;
    class hvcpu_slot;

    enum class memory_phase : uint8_t {
        empty,
        opening,
        ready,
        published,
        retained,
        closing,
        closed,
        failed,
        quarantined
    };

    struct memory_status {
            memory_phase phase;
            uint64_t generation;
            bool published;
            const void *provider;
            const void *machine;
    };

    struct physical_backing_ops {
            void *context;
            bool (*empty)(void *);
            bool (*ready)(void *);
            bool (*quarantined)(void *);
            bool (*release)(void *);
    };

    // Resident callbacks prove CPU/DMA consumers have relinquished this resource.
    struct memory_consumers {
            void *context;
            const void *machine;
            bool (*can_release)(void *);
            bool (*can_retain)(void *);
    };

    // Per-VM Stage-2 address space (EPT / NPT) and backing lifecycle owner.
    // Value-semantic Stage-2 mode needs no make_mem factory: it snapshots the
    // hv instance's MMU dispatch table by value (zero raw pointers, zero global state).
    class hvmem final {
        public:
            hvmem() noexcept = default;
            hvmem(const physical_backing_ops &, const memory_consumers &) noexcept;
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
            [[nodiscard]] hv_status borrow_mmu(abi::hv_mmu &out) noexcept;
            void revoke_mmu() noexcept;
            [[nodiscard]] bool can_edit() const noexcept;
            [[nodiscard]] abi::hv_mmu_rc translate(uint64_t gpa, abi::hv_mmu_map &out) const noexcept;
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

            // Legacy backing lifecycle interface (preserved during vm/mach convergence).
            bool bind_provider(const void *) noexcept;
            bool can_release() const noexcept;
            bool can_retain() const noexcept;
            bool open(bool (*prepare)(void *), void *context) noexcept;
            bool publish() noexcept;
            bool try_close() noexcept;
            bool retain() noexcept;
            bool reinitialize(bool (*prepare)(void *), void *context) noexcept;
            bool can_reset(bool retained) const noexcept;
            bool closed() const noexcept;
            memory_status query() const noexcept;

            bool published() const noexcept {
                return _published;
            }

            const void *provider() const noexcept {
                return _provider;
            }

            const void *machine() const noexcept {
                return _consumers.machine;
            }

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
                    hv_status (*borrow)(uint32_t slot, abi::hv_mmu &out) noexcept {};
                    void (*revoke)(uint32_t slot) noexcept {};
                    bool (*can_edit)(uint32_t slot) noexcept {};
                    abi::hv_mmu_rc (*translate)(uint32_t slot, uint64_t gpa, abi::hv_mmu_map &out) noexcept {};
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

            // Backing lifecycle state.
            physical_backing_ops _backing{};
            memory_consumers _consumers{};
            const void *_provider{};
            bool _published{};
            memory_phase _phase{memory_phase::empty};
            uint64_t _generation{};
            bool _busy{};
    };
}  // namespace syle
