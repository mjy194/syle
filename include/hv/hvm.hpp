#pragma once

#include "hv_types.hpp"

namespace syle {

    class vm;
    class vmem;
    class hv;
    class hvcpu;
    class hv_mmu;
    struct hv_mmu_ops;
    namespace detail {
        class aperture_gate;
        class aperture_edit;
        struct hvm_core_test_access;
    }

    /* One Guest's managed Stage-2 domain and CPU membership. Construct in host
     * storage, not on a kernel stack. The management owner serializes host
     * lifecycle and use of non-owning CPU handles. A nonblocking membership
     * guard also excludes HVM lifetime changes while VM borrows its topology.
     * Embedded CPU backing and Stage-2 memory fail-stop if not drained. */
    class hvm final {
        public:
            static constexpr uint32_t kMaxCpus = 128u;

            // Generation-checked view granted with exclusive VM ownership.
            // It has no raw root or backend discovery operations.
            class memory_view final {
                public:
                    memory_view() noexcept = default;
                    [[nodiscard]] bool bound() const noexcept;
                    [[nodiscard]] hv_mmu_rc map(uint64_t gpa, uint64_t hpa, uint64_t sz, uint8_t perm, uint8_t mtype, bool large = true) noexcept;
                    [[nodiscard]] hv_mmu_rc unmap(uint64_t gpa, uint64_t sz) noexcept;
                    [[nodiscard]] hv_mmu_rc prot(uint64_t gpa, uint64_t sz, uint8_t perm) noexcept;
                    [[nodiscard]] hv_mmu_rc retype(uint64_t gpa, uint64_t sz, uint8_t mtype) noexcept;
                    [[nodiscard]] hv_mmu_rc xlate(uint64_t gpa, hv_mmu_map &out) const noexcept;
                    [[nodiscard]] bool can_edit() noexcept;
                    [[nodiscard]] bool sync() noexcept;
                    [[nodiscard]] bool pub() noexcept;
                    [[nodiscard]] bool try_close() noexcept;
                    [[nodiscard]] bool ready() const noexcept;
                    [[nodiscard]] bool failed() const noexcept;
                    [[nodiscard]] bool closed() const noexcept;

                private:
                    friend class hv_mmu;
                    friend class hvm;
                    friend class vmem;
                    using valid_fn = bool (*)(const void *, uint64_t) noexcept;
                    memory_view(void *ctx, const hv_mmu_ops *ops, valid_fn valid, uint64_t token) noexcept
                        : _ctx(ctx), _ops(ops), _valid(valid), _token(token) {}
                    [[nodiscard]] hv_mmu raw() const noexcept;
                    // Keep HVM policy pinned throughout the VM topology edit.
                    [[nodiscard]] detail::aperture_edit hold_topology_edit() const noexcept;
                    [[nodiscard]] bool permits_mapping(const detail::aperture_edit &edit,
                                                       uint64_t gpa, uint64_t size) const noexcept;
                    const hvm *_topology_owner{};
                    void *_ctx{};
                    const hv_mmu_ops *_ops{};
                    valid_fn _valid{};
                    uint64_t _token{};
            };

            hvm() noexcept;
            ~hvm() noexcept;
            hvm(const hvm &) = delete;
            hvm &operator=(const hvm &) = delete;

            [[nodiscard]] hv_status init_memory(unsigned bits, const stage2_table_ops &tables,
                                                 const stage2_control_ops &control) noexcept;

            [[nodiscard]] bool bound_to(const hv &owner) const noexcept;

            [[nodiscard]] hv_status make_cpu(uint32_t id) noexcept;
            [[nodiscard]] hv_status destroy_cpu(uint32_t id) noexcept;
            // Management-only, externally serialized inspection. A raw CPU
            // handle does not pin a slot; VM uses the guard with its member.
            [[nodiscard]] hvcpu *cpu(uint32_t id) noexcept;
            [[nodiscard]] uint32_t active_cpus() const noexcept;
            [[nodiscard]] hv_status close() noexcept;

            // Ordinary Intel VMX, a 4 KiB-aligned unmapped GPA span in the
            // published view; no permission edits, instruction emulation or RAM overlay.
            [[nodiscard]] hv_status set_brkpt(uint64_t gpa, uint64_t size, uint64_t &out_id) noexcept;
            [[nodiscard]] hv_status rm_brkpt(uint64_t id) noexcept;

        private:
            friend class hv;
            friend class hvcpu;
            friend class vm;
            friend struct detail::hvm_core_test_access;

            // A VM takes its aperture gate first, then this domain's
            // membership guard; both acquisitions are nonblocking. No HVM
            // operation acquires a VM gate. The owning VM must also hold the
            // guard across its corresponding wrapper/lease changes.
            [[nodiscard]] bool bound_to_locked(const hv &owner) const noexcept;

            [[nodiscard]] hvcpu *cpu_locked(uint32_t id) noexcept;

            [[nodiscard]] bool breakpoint_platform_locked() const noexcept;

            [[nodiscard]] hv_status borrow_memory_locked(const vm &holder, const hv *expected_owner, memory_view &out,
                                                      bool breakpoint_client) noexcept;

            [[nodiscard]] bool return_memory_locked(const vm &holder) noexcept;

            [[nodiscard]] bool attach_cpu_locked(const vm &holder, uint32_t id, const hvcpu &member) noexcept;

            [[nodiscard]] bool detach_cpu_locked(const vm &holder, uint32_t id, const hvcpu &member) noexcept;

            [[nodiscard]] bool sole_attached_locked(const vm &holder, uint32_t id, const hvcpu &member) noexcept;

            class hvmem;
            struct state_type;

            // Keep placement storage and its memory pin under one HVM owner.
            [[nodiscard]] static hvcpu &placed_cpu(void *storage) noexcept;
            [[nodiscard]] static hv_status create_cpu_record(const hv &owner, hvmem &memory, uint32_t id,
                                                             void *storage, uintptr_t &mem_id, bool &occupied) noexcept;
            [[nodiscard]] static hv_status release_cpu_record(hvmem &memory, void *storage,
                                                              uintptr_t &mem_id, bool &occupied) noexcept;
            [[nodiscard]] state_type &state() noexcept;
            [[nodiscard]] const state_type &state() const noexcept;
            [[nodiscard]] detail::aperture_gate &membership_gate() const noexcept;
            // Bounded heapless x64 storage at the existing HVM footprint.
            alignas(64) std::byte _state_storage[271168];
    };

}  // namespace syle
