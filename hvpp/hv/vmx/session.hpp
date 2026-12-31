#pragma once
#include <hv/hv_types.hpp>
#include "../entry_observer.hpp"

#include "hw/vmx_ctx.hpp"

namespace syle::vmx {

    // Trusted boot/platform input; callbacks are synchronous and must not reenter.
    // The backing inventory includes RAM, ROM and translation pages. It remains
    // immutable for this operation. No OS identity or memory layout reaches VMX.
    struct vmx_guest_binding {
            const void *context;
            uint64_t eptp;
            bool (*owns_page)(const void *, uint64_t);
            bool (*prepare)(const void *, const lvp_caps *, lvp_plan *);
    };

    /* ABI-matched native VM-entry/exit save area shared with vmx_entry.S. */
    struct native_entry_ctx {
            uint64_t gpr[15]{}; /* AX, BX, CX, DX, SI, DI, BP, R8..R15 */
            uint64_t cr2{};
            uint64_t host_cr2{};
            uint32_t resume{};
            uint32_t status{};
            uint8_t host_gdtr[10]{};
            uint8_t host_idtr[10]{};
    };

    // One resident owner of the pCPU transport. Its vmx_session stores state
    // and the CPU/memory callbacks together for the duration of VMX operation.
    class session final {
        public:
            constexpr session() noexcept = default;
            ~session() noexcept;
            session(const session &) = delete;
            session &operator=(const session &) = delete;

            struct transport_ops {
                    vmx_session *session{};
                    void *run_ctx{};
                    bool (*vmread)(void *ctx, uint32_t field, uint64_t *out) noexcept {};
                    bool (*enter)(void *ctx) noexcept {};
                    uint64_t xstate_cap_mask{};
                    bool (*enter_native)(void *native_ctx) noexcept {};
                    uint64_t (*current_vmcs)(void *ctx) noexcept {};
                    bool (*switch_vmcs)(void *ctx, uint64_t from_pa, uint64_t to_pa) noexcept {};
                    bool (*xstate_save)(void *ctx, hv_xstate *out) noexcept {};
                    bool (*xstate_load)(void *ctx, const hv_xstate *in, bool is_guest) noexcept {};
                    bool (*read_msr)(void *ctx, uint32_t msr, uint64_t *out) noexcept {};
                    bool (*write_msr)(void *ctx, uint32_t msr, uint64_t val) noexcept {};
                    bool (*rebind_native_fault)(void *native_ctx, uint32_t pcpu_id) noexcept {};
                    bool (*invvpid)(void *ctx, uint16_t vpid, bool all) noexcept {};
#ifdef SYLE_PERF
                    entry_observer observe_entry{};
#endif
            };

            [[nodiscard]] static session *at(uint32_t pcpu_id) noexcept;
            [[nodiscard]] static session *registered(int32_t pcpu_id) noexcept;
            hv_status register_transport(const transport_ops &) noexcept;
            hv_status unregister_transport() noexcept;
            hv_status set_runner(void *, bool (*)(void *, uint32_t, uint64_t *) noexcept,
                                 bool (*)(void *) noexcept) noexcept;
            // Typed event-field group, also used by the context rebinding
            // code after it has selected its VMCS. Not an arbitrary patch API.
            static bool put_event(const vmx_ops &, const hv_event &) noexcept;
            // Core-bound hardware read. Keep destination unchanged on a failed
            // read, including for callers taking weak register snapshots.
            bool read_vmcs(uint32_t field, uint64_t &out) const noexcept;

            bool has_vmcs_reader() const noexcept {
                return transport.vmread != nullptr;
            }

            // Enter/leave VMX operation and select VMCSs on this physical CPU.
            // The resident caller / vp's checked dispatch pins execution.
            hv_status enable(bool *retained = nullptr) noexcept;
            hv_status disable() noexcept;
            hv_status open_registered(const transport_ops &) noexcept;
            hv_status close_registered() noexcept;
            [[nodiscard]] hv_status open_native(uint32_t pcpu_id, const vmx_memory_ops &mem_ops,
                                                entry_observer observer = nullptr) noexcept;
            [[nodiscard]] hv_status close_native() noexcept;
            [[nodiscard]] bool invept(uint64_t eptp) const noexcept;

            [[nodiscard]] bool native_active() const noexcept {
                return _opened && _session.cpu.active;
            }

            /* Direct lifecycle entry points used by session and focused host tests. */
            static bool release_session_vmcs(vmx_session &state) noexcept;
            static bool close_session(vmx_session &state, bool (*barrier)(void *) = nullptr,
                                      void *context = nullptr) noexcept;
            static bool open_guest_session(vmx_session &state, const vmx_ops *, const vmx_guest_binding &, uint64_t rsp,
                                           uint64_t rip, vmx_role_allocate_fn alloc = nullptr) noexcept;
            static bool rebind_guest(vmx_session &state, const vmx_guest_binding &, uint64_t rsp, uint64_t rip,
                                     vmx_role_allocate_fn alloc = nullptr) noexcept;
            static bool refresh_guest_host(vmx_session &state) noexcept;
            static bool rebind_guest_borrowed(vmx_session &state, const vmx_guest_binding &, uint64_t rsp, uint64_t rip,
                                              uint64_t borrowed_vmcs_pa) noexcept;

        private:
            friend class vp;

            // Private lifecycle operations used directly by session and host tests.
            static bool open_session(vmx_session &state, const vmx_ops *ops) noexcept;
            static bool detach_session_vmcs(vmx_session &state) noexcept;
            static bool quiesce_session(vmx_session &state) noexcept;
            // Transport and resident VMCS counters used by the core-bound
            // vp paths. Registration mutations hold the registry lock.
            static constexpr uint8_t kStateFree = 0u;
            static constexpr uint8_t kStateRegistered = 1u;
            uint8_t state{};
            uint8_t ctrl_busy{};
            bool permanent_quarantine{};
            uint32_t active_vcpus{};
            // Includes outstanding VMCS backing cleanup (MSR lists, bitmap,
            // vAPIC). Unrelated VP destruction cannot discharge those pins.
            uint32_t uncleared_vmcs{};
            uint32_t owned_vmcs{};
            transport_ops transport{};
            enum class entry_ret : uint8_t { returned, rejected, vmfail, host_setup };
            enum class exit_ret : uint8_t { guest_exit, entry_failure, read_fault };

            class vmcs_ref final {
                public:
                    vmcs_ref() noexcept = default;
                    vmcs_ref(const vmcs_ref &) = delete;
                    vmcs_ref &operator=(const vmcs_ref &) = delete;

                private:
                    friend class session;
                    const session *core{};
                    uint64_t pa{};
                    uint64_t load_id{};
                    bool prepared{};

                    void reset() noexcept {
                        core = nullptr;
                        pa = 0u;
                        load_id = 0u;
                        prepared = false;
                    }
            };

            class bound final {
                public:
                    bound() noexcept = default;
                    ~bound() noexcept;
                    bound(const bound &) = delete;
                    bound &operator=(const bound &) = delete;

                private:
                    friend class session;
                    friend class vp;
                    vmx::session *core{};
                    vmx_session *session{};

                    void commit() noexcept {
                        core = nullptr;
                        session = nullptr;
                    }
            };

            hv_status bind(uint64_t required_xstate, bound &out) noexcept;
            // A short, private receipt for this bound run turn; not a pin.
            hv_status load_vmcs(uint64_t pa, bool &changed, vmcs_ref *ref = nullptr) const noexcept;
            bool is_current(const vmcs_ref &ref) const noexcept;
            bool prepare(vmcs_ref &ref, const hv_event *event) const noexcept;
            entry_ret enter(vmcs_ref &ref, void *native, bool (*override_enter)(void *)) const noexcept;
            exit_ret read_exit(uint64_t &raw) const noexcept;

            struct exit_fields {
                    uint64_t qual{}, insn_len{}, insn_info{}, guest_linear{}, guest_phys{};
                    uint64_t intr_info{}, intr_err{}, idt_info{}, idt_err{};
                    uint32_t valid{};
            };

            bool read_exit_fields(exit_fields &) const noexcept;

            // Existing on-core sync/clear callers supply a pinned session.
            // vCPU chooses which page and when to restore; these primitives
            // execute only the specific hardware operation requested.
            static bool can_clear_vmcs(const vmx_session &) noexcept;
            static bool can_stage_vmcs(const vmx_session &) noexcept;
            static bool clear_vmcs(const session *, vmx_session &, uint64_t pa) noexcept;
            static bool select_vmcs(const session *, vmx_session &, uint64_t pa) noexcept;
            uint64_t selected_vmcs_for_sync() const noexcept;

            bool can_switch_vmcs() const noexcept {
                return transport.switch_vmcs != nullptr;
            }

            bool switch_vmcs(uint64_t from_pa, uint64_t to_pa) const noexcept;
            void invalidate_current() const noexcept;
            [[nodiscard]] uint64_t xstate_cap() const noexcept;
            // With an output, atomically pin a successfully admitted session.
            hv_status admit_binding(uint64_t required_xstate, vmx_session **pinned) noexcept;
            static bool allocate_region(vmx_session &, const vmx_guest_binding &, uint64_t &, vmx_memory_role,
                                        vmx_role_allocate_fn) noexcept;
            vmx_session _session{};
            uint64_t _current_vmcs{};
            mutable uint64_t _load_id{};
            // A failed activation may still own a VMXON page and CR4.VMXE.
            bool _held{};
            bool _opened{};
            bool _vmxe_enabled_by_us{};
    };

}  // namespace syle::vmx
