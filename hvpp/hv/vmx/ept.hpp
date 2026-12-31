#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <hv/hv_types.hpp>

#ifdef __cplusplus
    extern "C" {
#endif

    /* Trusted resident page provider. allocate records every token, even when a
     * later map fails; pages must be unique, private, aligned, WB and zeroed.
     * level is the allocated table's level (4=root, 1=PT); GPA is a placement hint.
     * All mappings/ownership and callbacks remain stable while walking/editing.
     * Caller excludes execution and serializes edits, then invalidates all CPUs.
     * No table is freed by these operations, including on partial failure. */
    struct hv_ept_pages {
            void *context;
            uint64_t (*allocate)(void *, unsigned level, uint64_t gpa);
            uint64_t *(*map)(void *, uint64_t page);
            bool (*owns)(void *, uint64_t page);
    };

    struct hv_ept_view {
            struct hv_ept_pages pages;
            uint64_t root;
            unsigned physical_bits;
            bool large_pages;
    };

    enum hv_ept_result { HV_EPT_OK, HV_EPT_INVALID, HV_EPT_CONFLICT, HV_EPT_ABSENT, HV_EPT_RESOURCE, HV_EPT_CORRUPT };

    struct hv_ept_mapping {
            uint64_t hpa;
            unsigned page_shift, permissions, memory_type;
    };
    enum hv_ept_result hv_ept_map(struct hv_ept_view *, uint64_t gpa, uint64_t hpa, uint64_t size, unsigned permissions,
                                  unsigned type, bool large);
    enum hv_ept_result hv_ept_unmap(struct hv_ept_view *, uint64_t gpa, uint64_t size);
    enum hv_ept_result hv_ept_protect(struct hv_ept_view *, uint64_t gpa, uint64_t size, unsigned permissions);
    enum hv_ept_result hv_ept_retype(struct hv_ept_view *, uint64_t gpa, uint64_t size, unsigned type);
    enum hv_ept_result hv_ept_query(const struct hv_ept_view *, uint64_t gpa, struct hv_ept_mapping *);
#ifdef __cplusplus
    }
#endif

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
            class cpu_link;
            class run_permit;
            class read_view;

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
    // The production domain stage-2 seam and the legacy EPT helpers share
    // one registry of actual ept table owners. Nested EPT02 composition
    // policy is not part of this registry.
    class ept::registry final {
        public:
            // Legacy EPT registry lifecycle contract:
            // - hv_status::ok: active slot created; root_pa != 0 and root_token != 0.
            // - error with root_pa == 0: clean rollback; no slot is retained.
            // - error with root_pa != 0 (root_token == 0): rollback failed and the slot
            //   remains quarantined under recovery handle root_pa; map/unmap/protect/flush
            //   reject it, and caller must retry destroy(root_pa) until hv_status::ok.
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
            static uint32_t managed_generation(uint32_t slot) noexcept;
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


    // A single admitted turn. An attached root contributes one reader to
    // the existing edit/execute gate until the vCPU clears its running flag.
    class ept::run_permit final {
        public:
            run_permit() noexcept = default;
            ~run_permit() noexcept { release(); }
            run_permit(const run_permit &) = delete;
            run_permit &operator=(const run_permit &) = delete;
            bool ready() const noexcept;
            bool quarantined() const noexcept;
            uint32_t stage2_generation() const noexcept;
            uint32_t pcpu_synced_generation(uint32_t pcpu_id) const noexcept;
            void mark_pcpu_synced(uint32_t pcpu_id, uint32_t gen) const noexcept;
            void release() noexcept;

        private:
            friend class cpu_link;
            friend class read_view;
            hv_status acquire(int32_t slot, uint64_t root_token) noexcept;
            uint64_t _root_token{};
            int32_t _slot{-1};
            bool _admitted{};
    };

    // vCPU's per-lifetime attachment receipt. The registry and all accounting
    // stay in ept.cpp; destroy detaches explicitly after the hardware drains.
    class ept::cpu_link final {
        public:
            hv_status attach(uint64_t root_token) noexcept;
            void detach(uint64_t root_token) noexcept;
            void bind(uint64_t root_token) noexcept;
            void unbind(uint64_t root_token) noexcept;
            hv_status enter(uint64_t root_token, run_permit &out) const noexcept;
            bool attached() const noexcept { return _slot >= 0; }
            bool ready(uint64_t root_token) const noexcept;
            bool quarantined(uint64_t root_token) const noexcept;
            uint32_t stage2_generation(uint64_t root_token) const noexcept;
            uint32_t pcpu_synced_generation(uint64_t root_token, uint32_t pcpu_id) const noexcept;
            void mark_pcpu_synced(uint64_t root_token, uint32_t pcpu_id, uint32_t gen) const noexcept;

        private:
            int32_t _slot{-1};
    };

    // Pin a single source root against edits. A walk consumes page pointers
    // synchronously. The derived tree keeps a separate pin while it caches HPAs.
    class ept::read_view final {
        public:
            read_view() noexcept = default;
            ~read_view() noexcept;
            read_view(const read_view &) = delete;
            read_view &operator=(const read_view &) = delete;
            bool acquire(const run_permit &turn) noexcept;
            static bool resolve(void *, uint64_t page_gpa, uint8_t access, uint64_t *page_hpa,
                                const uint64_t **page_pointer, uint8_t *perm01) noexcept;

        private:
            run_permit _access{};
            int32_t _lookup_slot{-1};
    };

}  // namespace syle::vmx
