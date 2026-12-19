#pragma once
#include <hv/hv_types.hpp>
#include "hw/host.h"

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

    // The one resident owner of a physical core's VMX transport and native
    // resources. Native setup and the legacy lvh_* adapters share the same
    // explicit session operations; there is no second C++ session object.
    // A borrowed transport is used by the in-tree host fixtures.
    class pcpu final {
        public:
            constexpr pcpu() noexcept = default;
            pcpu(const pcpu &) = delete;
            pcpu &operator=(const pcpu &) = delete;

            struct transport_ops {
                    lvh_context *session{};
                    const lvh_ops *ops{};
                    void *run_ctx{};
                    bool (*vmread)(void *ctx, uint32_t field, uint64_t *out) noexcept {};
                    bool (*enter)(void *ctx) noexcept {};
                    uint64_t xstate_cap_mask{kHvXstateCapXcr0 | kHvXstateCapFxsave};
                    bool (*enter_native)(void *native_ctx) noexcept {};
                    uint64_t (*current_vmcs)(void *ctx) noexcept {};
                    bool (*switch_vmcs)(void *ctx, uint64_t from_pa, uint64_t to_pa) noexcept {};
                    bool (*xstate_save)(void *ctx, hv_xstate *out) noexcept {};
                    bool (*xstate_load)(void *ctx, const hv_xstate *in, bool is_guest) noexcept {};
                    bool (*read_msr)(void *ctx, uint32_t msr, uint64_t *out) noexcept {};
                    bool (*write_msr)(void *ctx, uint32_t msr, uint64_t val) noexcept {};
                    bool (*rebind_native_fault)(void *native_ctx, uint32_t pcpu_id) noexcept {};
            };

            [[nodiscard]] static pcpu *at(uint32_t pcpu_id) noexcept;
            [[nodiscard]] static pcpu *registered(int32_t pcpu_id) noexcept;
            hv_status register_transport(const transport_ops &) noexcept;
            hv_status unregister_transport() noexcept;
            hv_status set_runner(void *, bool (*)(void *, uint32_t, uint64_t *) noexcept,
                                 bool (*)(void *) noexcept) noexcept;
            // Typed event-field group, also used by the context rebinding
            // code after it has selected its VMCS. Not an arbitrary patch API.
            static bool put_event(const lvh_ops &, const hv_event &) noexcept;
            // Core-bound hardware read. Keep destination unchanged on a failed
            // read, including for callers taking weak register snapshots.
            bool read_vmcs(uint32_t field, uint64_t &out) const noexcept;
            bool has_vmcs_reader() const noexcept { return transport.vmread != nullptr; }
            // Enter/leave VMX operation and select VMCSs on this physical CPU.
            // The resident caller / vcpu's checked dispatch pins execution.
            hv_status enable() noexcept;
            hv_status disable() noexcept;
            hv_status open_registered(const transport_ops &) noexcept;
            hv_status close_registered() noexcept;
            [[nodiscard]] hv_status open_native(uint32_t pcpu_id, const sg_memory_ops &mem_ops) noexcept;
            [[nodiscard]] hv_status close_native() noexcept;
            [[nodiscard]] bool invept(uint64_t eptp) const noexcept;
            [[nodiscard]] bool native_active() const noexcept { return _opened && _session.cpu.active; }

        private:
            friend class vcpu;
            friend struct pcpu_legacy_session;
            friend struct pcpu_legacy_test_session;

            // Legacy caller-owned lvh_context lifecycle operations, accessed via
            // pcpu_legacy_session / extern "C" lvh_* shims only.
            static bool open_session(lvh_context &state, const lvh_ops *ops) noexcept;
            static bool detach_session_vmcs(lvh_context &state) noexcept;
            static bool release_session_vmcs(lvh_context &state) noexcept;
            static bool quiesce_session(lvh_context &state) noexcept;
            static bool close_session(lvh_context &state, bool (*barrier)(void *) = nullptr,
                                      void *context = nullptr) noexcept;
            static bool open_guest_session(lvh_context &state, const lvh_ops *, const vmx_guest_binding &,
                                           uint64_t rsp, uint64_t rip, sg_allocate_role_fn alloc = nullptr) noexcept;
            static bool rebind_guest(lvh_context &state, const vmx_guest_binding &, uint64_t rsp, uint64_t rip,
                                     sg_allocate_role_fn alloc = nullptr) noexcept;
            static bool refresh_guest_host(lvh_context &state) noexcept;
            static bool rebind_guest_borrowed(lvh_context &state, const vmx_guest_binding &,
                                              uint64_t rsp, uint64_t rip, uint64_t borrowed_vmcs_pa) noexcept;
            // Transport and resident VMCS counters used by the core-bound
            // vcpu paths. Registration mutations hold the registry lock.
            static constexpr uint8_t kStateFree = 0u;
            static constexpr uint8_t kStateRegistered = 1u;
            uint8_t state{};
            uint8_t ctrl_busy{};
            bool permanent_quarantine{};
            uint32_t active_vcpus{};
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
                    friend class pcpu;
                    const pcpu *core{};
                    uint64_t pa{};
                    uint64_t load_id{};
                    bool prepared{};
                    void reset() noexcept { core = nullptr; pa = 0u; load_id = 0u; prepared = false; }
            };
            class bound final {
                public:
                    bound() noexcept = default;
                    ~bound() noexcept;
                    bound(const bound &) = delete;
                    bound &operator=(const bound &) = delete;
                private:
                    friend class pcpu;
                    friend class vcpu;
                    pcpu *core{};
                    lvh_context *session{};
                    void commit() noexcept { core = nullptr; session = nullptr; }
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
            static bool can_clear_vmcs(const lvh_context &) noexcept;
            static bool can_stage_vmcs(const lvh_context &) noexcept;
            static bool clear_vmcs(const pcpu *, lvh_context &, uint64_t pa) noexcept;
            static bool select_vmcs(const pcpu *, lvh_context &, uint64_t pa) noexcept;
            uint64_t selected_vmcs_for_sync() const noexcept;
            bool can_switch_vmcs() const noexcept { return transport.switch_vmcs != nullptr; }
            bool switch_vmcs(uint64_t from_pa, uint64_t to_pa) const noexcept;
            void invalidate_current() const noexcept;
            [[nodiscard]] uint64_t xstate_cap() const noexcept;
            // With an output, atomically pin a successfully admitted session.
            hv_status admit_binding(uint64_t required_xstate, lvh_context **pinned) noexcept;
            static bool allocate_region(lvh_context &, const vmx_guest_binding &, uint64_t &,
                                        sg_memory_role, sg_allocate_role_fn) noexcept;
            lvh_context _session{};
            lvh_ops _ops{};
            uint64_t _current_vmcs{};
            mutable uint64_t _load_id{};
            bool _opened{};
            bool _vmxe_enabled_by_us{};
    };

}  // namespace syle::vmx
