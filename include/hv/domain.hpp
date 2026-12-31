#pragma once

#include "hv_types.hpp"

namespace syle {

    class vmem;
    class hv;
    class vp;
    class vcpu;
    class hv_mmu;
    struct hv_mmu_ops;
    namespace detail {
        class aperture_gate;
        class aperture_edit;
        struct domain_borrow_access;
        struct domain_core_test_access;
    }

    /* One Guest's managed Stage-2 domain and CPU membership. Construct in host
     * storage, not on a kernel stack. The management owner serializes host
     * lifecycle and use of non-owning CPU handles. A nonblocking membership
     * guard also excludes domain lifetime changes while VM borrows its topology.
     * Embedded CPU backing and Stage-2 memory fail-stop if not drained. */
    class domain final {
        public:
            static constexpr uint32_t kMaxCpus = static_cast<uint32_t>(kHvMaxPcpus);
            static_assert(kMaxCpus == SYLE_MAX_CPUS && kMaxCpus == kHvMaxPcpus,
                          "domain::kMaxCpus must match SYLE_MAX_CPUS and kHvMaxPcpus");

            // Trusted management interface. One successful bind pins a distinct
            // authorization set until the managed root has actually been released.
            struct mapping_policy {
                using bind_fn = uint64_t (*)(void *, uint64_t) noexcept;
                using check_fn = bool (*)(void *, uint64_t epoch, uint64_t gpa, uint64_t hpa,
                                          uint64_t size, uint8_t permissions, uint8_t cache) noexcept;
                using release_fn = void (*)(void *, uint64_t epoch) noexcept;
                constexpr mapping_policy() noexcept = default;
                constexpr mapping_policy(void *context, uint64_t id, bind_fn begin, check_fn check,
                                         release_fn end) noexcept
                    : ctx(context), owner(id), bind(begin), allows(check), release(end) {}
                [[nodiscard]] explicit constexpr operator bool() const noexcept {
                    return owner && bind && allows && release;
                }

            private:
                friend class domain;
                void *ctx{};
                uint64_t owner{};
                bind_fn bind{};
                check_fn allows{};
                release_fn release{};
            };

            // Generation-checked view granted with exclusive VM ownership.
            // It has no raw root or backend discovery operations.
            class slat_view final {
                public:
                    slat_view() noexcept = default;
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
                    friend class domain;
                    friend class vmem;
                    using valid_fn = bool (*)(const void *, uint64_t) noexcept;
                    slat_view(void *ctx, const hv_mmu_ops *ops, valid_fn valid, uint64_t token) noexcept
                        : _ctx(ctx), _ops(ops), _valid(valid), _token(token) {}
                    [[nodiscard]] hv_mmu raw() const noexcept;
                    [[nodiscard]] bool authorized(uint64_t gpa, uint64_t hpa, uint64_t size,
                                                  uint8_t permissions, uint8_t cache) const noexcept;
                    [[nodiscard]] hv_mmu_rc check_edit(uint64_t gpa, uint64_t size, uint8_t value, bool cache) const noexcept;
                    const domain *_mapping_owner{};
                    // Keep domain policy pinned throughout the VM topology edit.
                    [[nodiscard]] detail::aperture_edit hold_topology_edit() const noexcept;
                    [[nodiscard]] bool permits_mapping(const detail::aperture_edit &edit,
                                                       uint64_t gpa, uint64_t size) const noexcept;
                    const domain *_topology_owner{};
                    void *_ctx{};
                    const hv_mmu_ops *_ops{};
                    valid_fn _valid{};
                    uint64_t _token{};
            };

            domain() noexcept;
            ~domain() noexcept;
            domain(const domain &) = delete;
            domain &operator=(const domain &) = delete;

            [[nodiscard]] hv_status init_slat(unsigned bits, const stage2_table_ops &tables,
                                               const stage2_control_ops &control, const mapping_policy &policy) noexcept;

            [[nodiscard]] bool bound_to(const hv &owner) const noexcept;

            [[nodiscard]] hv_status create_vp(uint32_t id) noexcept;
            [[nodiscard]] hv_status destroy_vp(uint32_t id) noexcept;
            // Management-only, externally serialized inspection. A raw CPU
            // handle does not pin a slot; VM uses the guard with its member.
            [[nodiscard]] vp *get_vp(uint32_t id) noexcept;
            [[nodiscard]] uint32_t active_vps() const noexcept;
            [[nodiscard]] hv_status close() noexcept;

            // Ordinary Intel VMX, a 4 KiB-aligned unmapped GPA span in the
            // published view; no permission edits, instruction emulation or RAM overlay.
            [[nodiscard]] hv_status set_brkpt(uint64_t gpa, uint64_t size, uint64_t &out_id) noexcept;
            [[nodiscard]] hv_status rm_brkpt(uint64_t id) noexcept;

        private:
            friend class hv;
            friend class vp;
            friend class vcpu;
            friend struct detail::domain_borrow_access;
            friend struct detail::domain_core_test_access;

            // A VM takes its aperture gate first, then this domain's
            // membership guard; both acquisitions are nonblocking. No domain
            // operation acquires a VM gate. The owning VM must also hold the
            // guard across its corresponding wrapper/lease changes.
            [[nodiscard]] bool bound_to_locked(const hv &owner) const noexcept;

            [[nodiscard]] vp *cpu_locked(uint32_t id) noexcept;

            // One hardware turn. The caller's vCPU execution guard remains
            // held through synchronous consumption/retirement of this exit.
            // Keep one domain turn admitted until its synchronous upper
            // handler has completed. Stopping closes admission, not the
            // admitted turn. This lets a consumed IRQ or pending PIO finish
            // exactly once; acknowledgement follows the whole turn.
            class turn final {
                public:
                    turn(domain *owner, const detail::aperture_edit &membership, uint32_t cpu_id) noexcept;
                    ~turn() noexcept;
                    turn(const turn &) = delete;
                    turn &operator=(const turn &) = delete;
                    [[nodiscard]] hv_status status() const noexcept { return _status; }
                private:
                    domain *_owner;
                    hv_status _status{hv_status::invalid_state};
            };
            class group_turn final {
                public:
                    group_turn(domain *owner, const detail::aperture_edit &membership, uint32_t cpu_mask) noexcept;
                    ~group_turn() noexcept;
                    group_turn(const group_turn &) = delete;
                    group_turn &operator=(const group_turn &) = delete;
                    [[nodiscard]] hv_status status() const noexcept { return _status; }
                private:
                    domain *_owner;
                    hv_status _status{hv_status::invalid_state};
            };
            void request_turn_stop() noexcept;
            [[nodiscard]] bool turn_stop_acknowledged() const noexcept;
            [[nodiscard]] bool resume_turns() noexcept;

            [[nodiscard]] hv_status run(vp &member, uint32_t pcpu_id, hv_exit &out) const noexcept;
            [[nodiscard]] bool owns_member_locked(const vp &member) const noexcept;
            [[nodiscard]] bool admitted_member_locked(const vp &member) const noexcept;

            [[nodiscard]] bool borrowed_by_locked(const void *borrower_token) const noexcept;
            [[nodiscard]] hv_status install_startup(vp &member, uint32_t pcpu_id, uint8_t vector) noexcept;

            [[nodiscard]] bool breakpoint_platform_locked() const noexcept;

            [[nodiscard]] hv_status borrow_memory_locked(const void *borrower_token, const hv *expected_owner,
                                                         slat_view &out, bool breakpoint_client) noexcept;

            [[nodiscard]] bool return_memory_locked(const void *borrower_token) noexcept;

            [[nodiscard]] bool attach_cpu_locked(const void *borrower_token, uint32_t id, const vp &member) noexcept;

            [[nodiscard]] bool detach_cpu_locked(const void *borrower_token, uint32_t id, const vp &member) noexcept;

            [[nodiscard]] bool sole_attached_locked(const void *borrower_token, uint32_t id, const vp &member) noexcept;

            class slat;
            struct state_type;

            // Keep placement storage and its memory pin under one domain owner.
            [[nodiscard]] static vp &placed_cpu(void *storage) noexcept;
            [[nodiscard]] static hv_status create_cpu_record(const hv &owner, slat &memory, uint32_t id,
                                                             void *storage, uintptr_t &mem_id, bool &occupied) noexcept;
            [[nodiscard]] static hv_status release_cpu_record(slat &memory, void *storage,
                                                              uintptr_t &mem_id, bool &occupied) noexcept;
            [[nodiscard]] state_type &state() noexcept;
            [[nodiscard]] const state_type &state() const noexcept;
            [[nodiscard]] detail::aperture_gate &membership_gate() const noexcept;
            // Bounded heapless x64 storage at the existing domain footprint.
            alignas(64) std::byte _state_storage[271168];
    };

}  // namespace syle
