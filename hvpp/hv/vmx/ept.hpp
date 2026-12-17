#pragma once
#include <stdint.h>
#include <hv/hv_types.hpp>

#include "ept_tables.h"

namespace syle { class hv_mmu; }

namespace syle::vmx {
    // Four-level EPT and explicit lifetime/synchronization over resident providers.
    // No GPA layout, Guest OS or device policy. Callbacks must not reenter.
    struct ept_control {
            void *context;
            bool (*quiescent)(void *);                  // excludes all entries for the duration of edits
            bool (*invalidate)(void *, uint64_t eptp);  // every CPU that used this EPT
            bool (*detached)(void *);                   // no VMCS or other producer can reference the root
            bool (*release_tables)(void *);             // all provider-owned tokens, retains failures
    };

    struct ept_caps {
            unsigned physical_bits;
            bool walk4, writeback, large_pages, invept;
    };

    class ept final {
        public:
            class registry;
            class managed_space;

            ept() noexcept = default;

            ~ept() noexcept {
                if (_initialized)
                    __builtin_trap();
            }

            ept(const ept &) = delete;
            ept &operator=(const ept &) = delete;
            bool initialize(const ept_caps &, const hv_ept_pages &, const ept_control &) noexcept;
            hv_ept_result map(uint64_t, uint64_t, uint64_t, unsigned, unsigned, bool large = true) noexcept;
            hv_ept_result unmap(uint64_t, uint64_t) noexcept;
            hv_ept_result protect(uint64_t, uint64_t, unsigned) noexcept;
            hv_ept_result retype(uint64_t, uint64_t, unsigned) noexcept;
            hv_ept_result translate(uint64_t, hv_ept_mapping &) const noexcept;
            bool can_edit() noexcept;
            bool synchronize() noexcept;
            bool publish() noexcept;
            bool close() noexcept;

            bool closed() const noexcept {
                return !_initialized;
            }

            bool closing() const noexcept {
                return _closing;
            }

            bool ready() const noexcept {
                return _initialized && _used && !_busy && !_dirty && !_failed && !_closing && _view.root;
            }

            bool failed() const noexcept {
                return _failed;
            }

            uint64_t root_pa() const noexcept { return _view.root; }

            uint64_t eptp() const noexcept {
                return _view.root ? _view.root | 0x1e : 0;
            }

            static bool leaf(uint64_t address, unsigned physical_bits, unsigned page_shift, unsigned permissions,
                             unsigned memory_type, uint64_t &entry) noexcept {
                if (physical_bits < 32 || physical_bits > 52 || (page_shift != 12 && page_shift != 21) ||
                    !permissions || permissions > 7 || !(permissions & 1) ||
                    (memory_type != 0 && memory_type != 1 && memory_type != 4 && memory_type != 5 && memory_type != 6))
                    return false;
                const uint64_t size = UINT64_C(1) << page_shift;
                if ((address & (size - 1)) || address > (UINT64_C(1) << physical_bits) - size)
                    return false;
                entry =
                    address | permissions | (static_cast<uint64_t>(memory_type) << 3) | (page_shift == 21 ? 128u : 0u);
                return true;
            }

        private:
            bool begin() noexcept;
            hv_ept_result finish(hv_ept_result) noexcept;
            hv_ept_view _view{};
            ept_control _control{};
            bool _initialized{}, _used{}, _dirty{}, _failed{}, _closing{}, _busy{}, _close_invalidated{};
    };
    // The production HVM stage-2 seam and the legacy EPT helpers share
    // one registry of actual ept table owners. Nested EPT02 composition
    // policy is not part of this registry.
    class ept::registry final {
        public:
            static hv_status init(const host_ops &ops, const hv_caps &caps, uint16_t space_id, uint64_t &root_pa, uint64_t &root_token) noexcept;
            static hv_status destroy(uint64_t root_pa) noexcept;
            static hv_status map(uint64_t root_pa, uint64_t gpa, uint64_t hpa, uint64_t size, mem_perm perm) noexcept;
            static hv_status unmap(uint64_t root_pa, uint64_t gpa, uint64_t size) noexcept;
            static hv_status protect(uint64_t root_pa, uint64_t gpa, uint64_t size, mem_perm perm) noexcept;
            static hv_status flush(uint16_t space_id, uint64_t root_token) noexcept;
            static hv_status managed_acquire(uint32_t &out_slot) noexcept;
            static hv_status managed_init(uint32_t slot, unsigned phys_addr_bits, const stage2_table_ops &tables, const stage2_control_ops &ctrl, uint64_t &out_root_pa, uint64_t &out_root_token) noexcept;
            static hv_status managed_borrow(uint32_t slot, hv_mmu &out) noexcept;
            static void managed_revoke(uint32_t slot) noexcept;
            static bool managed_can_edit(uint32_t slot) noexcept;
            static hv_mmu_rc managed_translate(uint32_t slot, uint64_t gpa, hv_mmu_map &out) noexcept;
            static uint64_t managed_root_token(uint32_t slot) noexcept;
            static bool managed_accepts_vcpu(uint32_t slot) noexcept;
            static hv_status managed_close(uint32_t slot) noexcept;
            static hv_status managed_release(uint32_t slot) noexcept;
    };

    // Internal non-copyable handle for explicitly managed Stage-2 spaces.
    class ept::managed_space final {
        public:
            managed_space() noexcept = default;
            ~managed_space() noexcept;
            managed_space(const managed_space &) = delete;
            managed_space &operator=(const managed_space &) = delete;
            managed_space(managed_space &&) = delete;
            managed_space &operator=(managed_space &&) = delete;

            [[nodiscard]] bool active() const noexcept {
                return _slot != kInvalidSlot;
            }
            [[nodiscard]] hv_status acquire() noexcept;
            [[nodiscard]] hv_status init(const ept_caps &caps, const hv_ept_pages &pages,
                                         const ept_control &ctrl, uint64_t &out_eptp) noexcept;
            [[nodiscard]] hv_status borrow_mmu(hv_mmu &out) noexcept;
            void revoke_mmu() noexcept;
            [[nodiscard]] bool can_edit() const noexcept;
            [[nodiscard]] hv_mmu_rc translate(uint64_t gpa, hv_mmu_map &out) const noexcept;
            [[nodiscard]] hv_status close() noexcept;
            [[nodiscard]] hv_status release() noexcept;

        private:
            static constexpr uint32_t kInvalidSlot = UINT32_MAX;
            uint32_t _slot{kInvalidSlot};
    };


}  // namespace syle::vmx
