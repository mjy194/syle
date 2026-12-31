#include "session.hpp"

#include <cstddef>
#include <new>

#include "hw/locking.hpp"
#include "vmx_backend.hpp"
#include "vmx_probe.hpp"

extern "C" bool syle_vmx_enter_raw(syle::vmx::native_entry_ctx *ctx) noexcept;

namespace syle::vmx {

    namespace {
        struct pcpu_session_storage {
                alignas(session) std::byte storage[sizeof(session)]{};
                bool constructed{};
        };

        constinit spin_lock g_pcpu_init_lock{};
        constinit spin_lock g_pcpu_table_lock{};
        constinit pcpu_session_storage g_pcpu_storage[backend::kMaxPcpus]{};
    }  // namespace

    session::~session() noexcept {
        if (__atomic_load_n(&state, __ATOMIC_ACQUIRE) != kStateFree ||
            __atomic_load_n(&ctrl_busy, __ATOMIC_ACQUIRE) != 0u || permanent_quarantine ||
            __atomic_load_n(&active_vcpus, __ATOMIC_ACQUIRE) != 0u ||
            __atomic_load_n(&uncleared_vmcs, __ATOMIC_ACQUIRE) != 0u ||
            __atomic_load_n(&owned_vmcs, __ATOMIC_ACQUIRE) != 0u || _held || _opened || _vmxe_enabled_by_us ||
            _session.cpu.active || _session.cpu.page != 0u || _session.vmcs.page != 0u || _session.quarantined ||
            transport.session != nullptr) {
            __builtin_trap();
        }
    }

    session *session::at(uint32_t pcpu_id) noexcept {
        if (pcpu_id >= kHvMaxPcpus)
            return nullptr;
        auto &slot = g_pcpu_storage[pcpu_id];
        if (!__atomic_load_n(&slot.constructed, __ATOMIC_ACQUIRE)) {
            spin_guard lk(g_pcpu_init_lock);
            if (!slot.constructed) {
                ::new (static_cast<void *>(slot.storage)) session();
                __atomic_store_n(&slot.constructed, true, __ATOMIC_RELEASE);
            }
        }
        return __builtin_launder(reinterpret_cast<session *>(slot.storage));
    }

    session *session::registered(int32_t pcpu_id) noexcept {
        auto *core = pcpu_id < 0 ? nullptr : at(static_cast<uint32_t>(pcpu_id));
        return core && __atomic_load_n(&core->state, __ATOMIC_ACQUIRE) == kStateRegistered && core->transport.session
                   ? core
                   : nullptr;
    }

    uint64_t session::xstate_cap() const noexcept {
        return transport.xstate_cap_mask ? transport.xstate_cap_mask : (kHvXstateCapXcr0 | kHvXstateCapFxsave);
    }

    session::bound::~bound() noexcept {
        if (core && __atomic_load_n(&core->active_vcpus, __ATOMIC_ACQUIRE) > 0u)
            __atomic_sub_fetch(&core->active_vcpus, 1u, __ATOMIC_ACQ_REL);
    }

    hv_status session::bind(uint64_t required_xstate, bound &out) noexcept {
        if (out.core)
            return hv_status::invalid_state;
        const auto status = admit_binding(required_xstate, &out.session);
        if (status == hv_status::ok)
            out.core = this;
        return status;
    }

    hv_status session::admit_binding(uint64_t required_xstate, vmx_session **pinned) noexcept {
        spin_guard lk(g_pcpu_table_lock);
        if (state != kStateRegistered || !transport.session)
            return hv_status::unsupported;
        if (ctrl_busy != 0u)
            return hv_status::busy;
        auto &sess = *transport.session;
        if (!sess.cpu.active || sess.quarantined)
            return hv_status::invalid_state;
        if ((required_xstate & ~xstate_cap()) != 0u)
            return hv_status::unsupported;
        if (pinned) {
            __atomic_add_fetch(&active_vcpus, 1u, __ATOMIC_ACQ_REL);
            *pinned = &sess;
        }
        return hv_status::ok;
    }

    hv_status session::register_transport(const transport_ops &new_transport) noexcept {
        if (!new_transport.session)
            return hv_status::invalid_arg;
        spin_guard lk(g_pcpu_table_lock);
        auto &slot = *this;
        if (slot.state != session::kStateFree || slot.ctrl_busy != 0u)
            return hv_status::busy;
        slot.transport = new_transport;
        slot.permanent_quarantine = false;
        __atomic_store_n(&slot.active_vcpus, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&slot.uncleared_vmcs, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&slot.owned_vmcs, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&slot.state, session::kStateRegistered, __ATOMIC_RELEASE);
        return hv_status::ok;
    }

    hv_status session::unregister_transport() noexcept {
        spin_guard lk(g_pcpu_table_lock);
        auto &slot = *this;
        if (slot.state == session::kStateFree)
            return hv_status::ok;
        const auto *sess = slot.transport.session;
        if (slot.ctrl_busy != 0u || __atomic_load_n(&slot.active_vcpus, __ATOMIC_ACQUIRE) != 0u ||
            __atomic_load_n(&slot.uncleared_vmcs, __ATOMIC_ACQUIRE) != 0u ||
            __atomic_load_n(&slot.owned_vmcs, __ATOMIC_ACQUIRE) != 0u ||
            (sess && (sess->cpu.active || sess->cpu.page != 0 || sess->vmcs.page != 0)))
            return hv_status::busy;
        slot.transport = {};
        slot.permanent_quarantine = false;
        __atomic_store_n(&slot.active_vcpus, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&slot.uncleared_vmcs, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&slot.owned_vmcs, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&slot.state, session::kStateFree, __ATOMIC_RELEASE);
        return hv_status::ok;
    }

    hv_status session::set_runner(void *run_ctx, bool (*vmread)(void *ctx, uint32_t field, uint64_t *out) noexcept,
                               bool (*enter)(void *ctx) noexcept) noexcept {
        spin_guard lk(g_pcpu_table_lock);
        auto &slot = *this;
        if (slot.state != session::kStateRegistered || !slot.transport.session)
            return hv_status::unsupported;
        slot.transport.run_ctx = run_ctx;
        if (vmread)
            slot.transport.vmread = vmread;
        slot.transport.enter = enter;
        return hv_status::ok;
    }

    hv_status backend::probe(hv_caps &caps) noexcept {
        return probe_caps(caps);
    }

    hv_status session::enable(bool *retained) noexcept {
        if (retained)
            *retained = false;
        auto &slot = *this;
        vmx_session *sess_ptr = nullptr;
        const vmx_ops *ops_ptr = nullptr;
        {
            spin_guard lk(g_pcpu_table_lock);
            if (slot.state != session::kStateRegistered || !slot.transport.session)
                return hv_status::unsupported;
            if (slot.ctrl_busy != 0u)
                return hv_status::busy;
            sess_ptr = slot.transport.session;
            ops_ptr = &sess_ptr->ops;
            if (sess_ptr->quarantined)
                return hv_status::invalid_state;
            if (sess_ptr->cpu.active || sess_ptr->cpu.page || sess_ptr->vmcs.page)
                return hv_status::busy;
            slot.ctrl_busy = 1u;
        }

        struct ctrl_busy_guard {
                session &s;

                ~ctrl_busy_guard() noexcept {
                    spin_guard lk(g_pcpu_table_lock);
                    s.ctrl_busy = 0u;
                }
        } busy_guard{slot};

        if (!open_session(*sess_ptr, ops_ptr)) {
            // Only this attempt could have produced a page. Roll back while
            // ctrl_busy still excludes another opener or an unregister.
            if (retained && sess_ptr->cpu.page)
                *retained = !close_session(*sess_ptr);
            return sess_ptr->quarantined ? hv_status::invalid_state : hv_status::hw_fault;
        }
        return hv_status::ok;
    }

    hv_status session::disable() noexcept {
        auto &slot = *this;
        vmx_session *sess_ptr = nullptr;
        {
            spin_guard lk(g_pcpu_table_lock);
            if (slot.state != session::kStateRegistered || !slot.transport.session)
                return hv_status::unsupported;
            if (slot.ctrl_busy != 0u || __atomic_load_n(&slot.active_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                __atomic_load_n(&slot.uncleared_vmcs, __ATOMIC_ACQUIRE) != 0u)
                return hv_status::busy;
            sess_ptr = slot.transport.session;
            if (sess_ptr->quarantined)
                return hv_status::invalid_state;
            slot.ctrl_busy = 1u;
        }

        struct ctrl_busy_guard {
                session &s;

                ~ctrl_busy_guard() noexcept {
                    spin_guard lk(g_pcpu_table_lock);
                    s.ctrl_busy = 0u;
                }
        } busy_guard{slot};

        if (!close_session(*sess_ptr))
            return hv_status::hw_fault;
        return hv_status::ok;
    }

    hv_status session::open_registered(const transport_ops &new_transport) noexcept {
        const auto *ctx = new_transport.session;
        if (ctx && (ctx->cpu.active || ctx->cpu.page || ctx->vmcs.page || ctx->quarantined || ctx->ready))
            return hv_status::invalid_state;
        const auto reg = register_transport(new_transport);
        if (reg != hv_status::ok)
            return reg;
        const auto en = enable();
        if (en != hv_status::ok) {
            // enable() may have allocated the VMXON page before VMXON failed.
            // Keep registration intact if release is refused so close can retry.
            const auto rollback = close_registered();
            return rollback == hv_status::ok ? en : rollback;
        }
        return hv_status::ok;
    }

    hv_status session::close_registered() noexcept {
        const auto dis = disable();
        if (dis != hv_status::ok)
            return dis;
        return unregister_transport();
    }

    bool session::can_clear_vmcs(const vmx_session &state) noexcept {
        return state.ops.vmclear != nullptr;
    }

    bool session::can_stage_vmcs(const vmx_session &state) noexcept {
        return can_clear_vmcs(state) && state.ops.vmptrld != nullptr;
    }

    void session::invalidate_current() const noexcept {
        __atomic_add_fetch(&_load_id, 1u, __ATOMIC_RELAXED);
    }

    bool session::clear_vmcs(const session *core, vmx_session &state, uint64_t pa) noexcept {
        const auto &ops = state.ops;
        if (!ops.vmclear)
            return false;
        if (core)
            core->invalidate_current();
        return ops.vmclear(ops.context, pa);
    }

    bool session::select_vmcs(const session *core, vmx_session &state, uint64_t pa) noexcept {
        const auto &ops = state.ops;
        if (!ops.vmptrld)
            return false;
        if (core)
            core->invalidate_current();
        return ops.vmptrld(ops.context, pa);
    }

    uint64_t session::selected_vmcs_for_sync() const noexcept {
        return transport.current_vmcs ? transport.current_vmcs(transport.run_ctx) : 0u;
    }

    bool session::switch_vmcs(uint64_t from_pa, uint64_t to_pa) const noexcept {
        if (!transport.switch_vmcs)
            return false;
        invalidate_current();
        return transport.switch_vmcs(transport.run_ctx, from_pa, to_pa);
    }

    hv_status session::load_vmcs(uint64_t target_pa, bool &changed, vmcs_ref *ref) const noexcept {
        changed = false;
        const uint64_t load_id = __atomic_add_fetch(&_load_id, 1u, __ATOMIC_RELAXED);
        if (ref)
            ref->reset();
        auto selected = [&]() noexcept {
            if (ref) {
                ref->core = this;
                ref->pa = target_pa;
                ref->load_id = load_id;
            }
            return hv_status::ok;
        };
        if (!transport.current_vmcs)
            return __atomic_load_n(&active_vcpus, __ATOMIC_ACQUIRE) > 1u ? hv_status::unsupported : selected();
        const uint64_t active_pa = transport.current_vmcs(transport.run_ctx);
        if (active_pa == target_pa)
            return selected();
        if (active_pa != 0u) {
            if (!transport.switch_vmcs)
                return hv_status::unsupported;
            changed = transport.switch_vmcs(transport.run_ctx, active_pa, target_pa);
        } else {
            const auto &ops = transport.session->ops;
            if (!ops.vmptrld)
                return hv_status::unsupported;
            changed = ops.vmptrld(ops.context, target_pa);
        }
        // Never let a successful transport call alone authorize writes into
        // another VP's VMCS. Native transports track the selected PA on-core.
        return changed && transport.current_vmcs(transport.run_ctx) == target_pa ? selected() : hv_status::hw_fault;
    }

    namespace {
        constexpr uint32_t kVmcsEntryIntrInfo = 0x4016u;
        constexpr uint32_t kVmcsEntryErrCode = 0x4018u;
        constexpr uint32_t kVmcsEntryInsnLen = 0x401au;
        constexpr uint32_t kVmcsExitReason = 0x4402u;
        constexpr uint32_t kVmcsExitQual = 0x6400u;
        constexpr uint32_t kVmcsExitInsnLen = 0x440cu;
        constexpr uint32_t kVmcsExitInsnInfo = 0x440eu;
        constexpr uint32_t kVmcsExitGuestLinear = 0x640au;
        constexpr uint32_t kVmcsExitGuestPhys = 0x2400u;
        constexpr uint32_t kVmcsExitIntrInfo = 0x4404u;
        constexpr uint32_t kVmcsExitIntrErr = 0x4406u;
        constexpr uint32_t kVmcsIdtVecInfo = 0x4408u;
        constexpr uint32_t kVmcsIdtVecErr = 0x440au;
        // vmx_entry.S status protocol; the frame is also used by the ordinary
        // host wrapper before the assembly transfer.
        constexpr uint32_t kNativeVmfail = 0u;
        constexpr uint32_t kNativeSetupFail = 2u;

        bool vmcs_write(const vmx_ops &ops, uint32_t field, uint64_t val) noexcept {
            return ops.vmwrite && ops.vmwrite(ops.context, field, val);
        }

        uint32_t encode_entry_intr_info(const hv_event &ev) noexcept {
            uint32_t intr_type = 0u;
            switch (ev.type) {
                case event_type::ext_irq:
                    intr_type = 0u;
                    break;
                case event_type::nmi:
                    intr_type = 2u;
                    break;
                case event_type::hw_exception:
                    intr_type = 3u;
                    break;
                case event_type::sw_interrupt:
                    intr_type = 4u;
                    break;
            }
            uint32_t info = (UINT32_C(1) << 31) | (intr_type << 8) | ev.vector;
            if (ev.has_error_code)
                info |= (UINT32_C(1) << 11);
            return info;
        }

    }  // namespace

    bool session::put_event(const vmx_ops &ops, const hv_event &ev) noexcept {
        // Invalidate the old descriptor before replacing its payload. Publish
        // the valid bit last so a failed write cannot arm a partial event.
        if ((ev.has_error_code || ev.type == event_type::sw_interrupt) && !vmcs_write(ops, kVmcsEntryIntrInfo, 0u))
            return false;
        if (ev.has_error_code && !vmcs_write(ops, kVmcsEntryErrCode, ev.error_code))
            return false;
        if (ev.type == event_type::sw_interrupt && !vmcs_write(ops, kVmcsEntryInsnLen, ev.insn_len))
            return false;
        return vmcs_write(ops, kVmcsEntryIntrInfo, encode_entry_intr_info(ev));
    }

    bool session::is_current(const vmcs_ref &ref) const noexcept {
        return ref.core == this && ref.pa != 0u && ref.load_id == __atomic_load_n(&_load_id, __ATOMIC_RELAXED) &&
               (!transport.current_vmcs || transport.current_vmcs(transport.run_ctx) == ref.pa);
    }

    bool session::prepare(vmcs_ref &ref, const hv_event *event) const noexcept {
        if (!is_current(ref) || !transport.session || (event && !put_event(transport.session->ops, *event))) {
            ref.reset();
            return false;
        }
        ref.prepared = true;
        return true;
    }

    session::entry_ret session::enter(vmcs_ref &ref, void *native, bool (*override_enter)(void *)) const noexcept {
        const bool ready = is_current(ref) && ref.prepared;
        ref.reset();  // Current proof can never carry over to another turn.
        if (!ready)
            return entry_ret::host_setup;
        if (override_enter && native)
            return override_enter(native) ? entry_ret::returned : entry_ret::rejected;
        if (transport.enter)
            return transport.enter(transport.run_ctx) ? entry_ret::returned : entry_ret::rejected;
        if (!transport.enter_native || !native)
            return entry_ret::host_setup;
        // Only the production transport owns this frame format. Seed its
        // status before the call: the native wrapper can reject before the
        // assembly starts, when a previous turn's status is not evidence.
        auto *frame = _opened && transport.session == &_session ? static_cast<native_entry_ctx *>(native) : nullptr;
        if (frame)
            frame->status = kNativeSetupFail;
        if (transport.enter_native(native))
            return entry_ret::returned;
        if (frame)
            return frame->status == kNativeVmfail ? entry_ret::vmfail : entry_ret::host_setup;
        // The borrowed boolean transport retains its original ABI.
        return entry_ret::rejected;
    }

    bool session::read_vmcs(uint32_t field, uint64_t &out) const noexcept {
        uint64_t value = 0u;
        if (!transport.vmread || !transport.vmread(transport.run_ctx, field, &value))
            return false;
        out = value;
        return true;
    }

    session::exit_ret session::read_exit(uint64_t &raw) const noexcept {
        if (!transport.vmread || !transport.vmread(transport.run_ctx, kVmcsExitReason, &raw))
            return exit_ret::read_fault;
        return (raw & UINT64_C(0x80000000)) != 0u ? exit_ret::entry_failure : exit_ret::guest_exit;
    }

    bool session::read_exit_fields(exit_fields &out) const noexcept {
        out = {};
        if (!transport.vmread || !transport.vmread(transport.run_ctx, kVmcsExitQual, &out.qual) ||
            !transport.vmread(transport.run_ctx, kVmcsExitInsnLen, &out.insn_len))
            return false;
        out.valid = kHvExitValidQual | kHvExitValidInsnLen;
        const auto read_optional = [&](uint32_t field, uint64_t &dest, uint32_t bit) noexcept {
            if (transport.vmread(transport.run_ctx, field, &dest))
                out.valid |= bit;
        };
        read_optional(kVmcsExitInsnInfo, out.insn_info, kHvExitValidInsnInfo);
        read_optional(kVmcsExitGuestLinear, out.guest_linear, kHvExitValidGuestLinear);
        read_optional(kVmcsExitGuestPhys, out.guest_phys, kHvExitValidGuestPhys);
        read_optional(kVmcsExitIntrInfo, out.intr_info, kHvExitValidIntrInfo);
        read_optional(kVmcsExitIntrErr, out.intr_err, kHvExitValidIntrErr);
        read_optional(kVmcsIdtVecInfo, out.idt_info, kHvExitValidIdtVecInfo);
        read_optional(kVmcsIdtVecErr, out.idt_err, kHvExitValidIdtVecErr);
        return true;
    }

    hv_status backend::register_pcpu(uint32_t id, const pcpu_transport &transport) noexcept {
        auto *core = session::at(id);
        return core ? core->register_transport(transport) : hv_status::invalid_arg;
    }

    hv_status backend::unregister_pcpu(uint32_t id) noexcept {
        auto *core = session::at(id);
        return core ? core->unregister_transport() : hv_status::invalid_arg;
    }

    hv_status backend::set_pcpu_runner(uint32_t id, void *run_ctx,
                                       bool (*vmread)(void *, uint32_t, uint64_t *) noexcept,
                                       bool (*enter)(void *) noexcept) noexcept {
        auto *core = session::at(id);
        return core ? core->set_runner(run_ctx, vmread, enter) : hv_status::invalid_arg;
    }

    hv_status backend::enable_pcpu(uint32_t id) noexcept {
        auto *core = session::at(id);
        return core ? core->enable() : hv_status::invalid_arg;
    }

    hv_status backend::enable_pcpu(uint32_t id, bool &retained) noexcept {
        auto *core = session::at(id);
        return core ? core->enable(&retained) : hv_status::invalid_arg;
    }

    hv_status backend::disable_pcpu(uint32_t id) noexcept {
        auto *core = session::at(id);
        return core ? core->disable() : hv_status::invalid_arg;
    }

    hv_status backend::open_pcpu(uint32_t id, const pcpu_transport &transport) noexcept {
        auto *core = session::at(id);
        return core ? core->open_registered(transport) : hv_status::invalid_arg;
    }

    hv_status backend::close_pcpu(uint32_t id) noexcept {
        auto *core = session::at(id);
        return core ? core->close_registered() : hv_status::invalid_arg;
    }

    static_assert(offsetof(native_entry_ctx, gpr) == 0u, "vmx_entry.S gpr offset mismatch");
    static_assert(offsetof(native_entry_ctx, cr2) == 120u, "vmx_entry.S cr2 offset mismatch");
    static_assert(offsetof(native_entry_ctx, host_cr2) == 128u, "vmx_entry.S host_cr2 offset mismatch");
    static_assert(offsetof(native_entry_ctx, resume) == 136u, "vmx_entry.S resume offset mismatch");
    static_assert(offsetof(native_entry_ctx, status) == 140u, "vmx_entry.S status offset mismatch");
    static_assert(offsetof(native_entry_ctx, host_gdtr) == 144u, "vmx_entry.S host_gdtr offset mismatch");
    static_assert(offsetof(native_entry_ctx, host_idtr) == 154u, "vmx_entry.S host_idtr offset mismatch");

    namespace {

        struct [[gnu::packed]] desc_table_reg {
                uint16_t limit{};
                uint64_t base{};
        };

        bool in_ring0_cli() noexcept {
            uint16_t cs = 0;
            uint64_t flags = 0;
            __asm__ volatile("mov %%cs,%0" : "=r"(cs));
            __asm__ volatile("pushfq; pop %0" : "=r"(flags));
            return (cs & 3u) == 0u && (flags & (1ull << 9)) == 0u;
        }

        void cpuid_ex(uint32_t leaf, uint32_t sub, uint32_t &a, uint32_t &b, uint32_t &c, uint32_t &d) noexcept {
            __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(leaf), "c"(sub) : "memory");
        }

        bool has_intel_vmx(unsigned &out_phys_bits) noexcept {
            uint32_t a = 0, b = 0, c = 0, d = 0;
            cpuid_ex(0u, 0u, a, b, c, d);
            if (b != 0x756e6547u || d != 0x49656e69u || c != 0x6c65746eu)
                return false;
            cpuid_ex(1u, 0u, a, b, c, d);
            if ((c & (1u << 5)) == 0u)
                return false;
            cpuid_ex(0x80000000u, 0u, a, b, c, d);
            out_phys_bits = 36u;
            if (a >= 0x80000008u) {
                cpuid_ex(0x80000008u, 0u, a, b, c, d);
                const unsigned bits = a & 0xffu;
                if (bits >= 36u && bits <= 52u)
                    out_phys_bits = bits;
            }
            return true;
        }

        uint64_t rdmsr_raw(uint32_t msr) noexcept {
            uint32_t lo = 0, hi = 0;
            __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr) : "memory");
            return (static_cast<uint64_t>(hi) << 32) | lo;
        }

        void wrmsr_raw(uint32_t msr, uint64_t val) noexcept {
            const uint32_t lo = static_cast<uint32_t>(val);
            const uint32_t hi = static_cast<uint32_t>(val >> 32);
            __asm__ volatile("wrmsr" : : "c"(msr), "a"(lo), "d"(hi) : "memory");
        }

        bool decode_tss_descriptor(const uint8_t *gdt, uint16_t gdt_limit, uint16_t sel, uint32_t &ar, uint32_t &lim,
                                   uint64_t &base) noexcept {
            if (!gdt || !sel || (sel & 7u) || static_cast<uint32_t>(sel) + 15u > gdt_limit)
                return false;
            uint64_t lo = 0, hi = 0;
            __builtin_memcpy(&lo, gdt + sel, sizeof(lo));
            __builtin_memcpy(&hi, gdt + sel + 8u, sizeof(hi));
            if (hi >> 32)
                return false;
            ar = static_cast<uint32_t>(((lo >> 40) & 0xffu) | ((lo >> 40) & 0xf000u));
            lim = static_cast<uint32_t>((lo & 0xffffu) | ((lo >> 32) & 0xf0000u));
            if (ar & 0x8000u)
                lim = (lim << 12) | 0xfffu;
            base = ((lo >> 16) & 0xffffffu) | ((lo >> 32) & UINT64_C(0xff000000)) | (hi << 32);
            return true;
        }

        bool hw_capture(void *, vmx_host *h) noexcept {
            if (!h || !in_ring0_cli())
                return false;
            *h = {};
            __asm__ volatile("mov %%cr0,%0" : "=r"(h->cr0));
            __asm__ volatile("mov %%cr3,%0" : "=r"(h->cr3));
            __asm__ volatile("mov %%cr4,%0" : "=r"(h->cr4));
            __asm__ volatile("pushfq; pop %0" : "=r"(h->flags));
            __asm__ volatile("mov %%es,%0" : "=r"(h->es));
            __asm__ volatile("mov %%cs,%0" : "=r"(h->cs));
            __asm__ volatile("mov %%ss,%0" : "=r"(h->ss));
            __asm__ volatile("mov %%ds,%0" : "=r"(h->ds));
            __asm__ volatile("mov %%fs,%0" : "=r"(h->fs));
            __asm__ volatile("mov %%gs,%0" : "=r"(h->gs));
            __asm__ volatile("str %0" : "=r"(h->tr));
            desc_table_reg gdtr{}, idtr{};
            __asm__ volatile("sgdt %0" : "=m"(gdtr));
            __asm__ volatile("sidt %0" : "=m"(idtr));
            h->gdt_base = gdtr.base;
            h->gdt_limit = gdtr.limit;
            h->idt_base = idtr.base;
            h->idt_limit = idtr.limit;
            if (!decode_tss_descriptor(reinterpret_cast<const uint8_t *>(gdtr.base), gdtr.limit, h->tr, h->tr_access,
                                       h->tr_limit, h->tr_base))
                return false;
            h->fs_base = rdmsr_raw(0xc0000100u);
            h->gs_base = rdmsr_raw(0xc0000101u);
            h->pat = rdmsr_raw(0x277u);
            h->efer = rdmsr_raw(0xc0000080u);
            h->sysenter_cs = static_cast<uint32_t>(rdmsr_raw(0x174u));
            h->sysenter_esp = rdmsr_raw(0x175u);
            h->sysenter_eip = rdmsr_raw(0x176u);
            h->debugctl = rdmsr_raw(0x1d9u);
            __asm__ volatile("mov %%dr7,%0" : "=r"(h->dr7));
            return true;
        }

        bool hw_read_msr(void *, uint32_t msr, uint64_t *out) noexcept {
            if (!out || !in_ring0_cli())
                return false;
            *out = rdmsr_raw(msr);
            return true;
        }

        bool hw_write_msr(void *, uint32_t msr, uint64_t val) noexcept {
            if (!in_ring0_cli())
                return false;
            wrmsr_raw(msr, val);
            return true;
        }

        bool hw_vmxon(void *, uint64_t pa) noexcept {
            if (!in_ring0_cli() || (pa & 0xfffu) != 0u)
                return false;
            uint64_t cr4 = 0;
            __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
            if ((cr4 & (1ull << 13)) == 0u) {
                cr4 |= (1ull << 13);
                __asm__ volatile("mov %0,%%cr4" : : "r"(cr4) : "memory");
            }
            uint8_t err = 0;
            __asm__ volatile("vmxon %1; setbe %0" : "=rm"(err) : "m"(pa) : "cc", "memory");
            return err == 0u;
        }

        bool hw_vmclear(void *ctx, uint64_t pa) noexcept {
            if (!in_ring0_cli() || (pa & 0xfffu) != 0u)
                return false;
            uint8_t err = 0;
            __asm__ volatile("vmclear %1; setbe %0" : "=rm"(err) : "m"(pa) : "cc", "memory");
            if (err == 0u && ctx) {
                auto *cur = static_cast<uint64_t *>(ctx);
                if (*cur == pa)
                    *cur = 0u;
            }
            return err == 0u;
        }

        bool hw_vmptrld(void *ctx, uint64_t pa) noexcept {
            if (!in_ring0_cli() || (pa & 0xfffu) != 0u)
                return false;
            uint8_t err = 0;
            __asm__ volatile("vmptrld %1; setbe %0" : "=rm"(err) : "m"(pa) : "cc", "memory");
            if (err == 0u && ctx)
                *static_cast<uint64_t *>(ctx) = pa;
            return err == 0u;
        }

        bool hw_vmwrite(void *, uint32_t field, uint64_t val) noexcept {
            if (!in_ring0_cli())
                return false;
            uint8_t err = 0;
            const uint64_t f = field;
            __asm__ volatile("vmwrite %2,%1; setbe %0" : "=rm"(err) : "r"(f), "r"(val) : "cc", "memory");
            return err == 0u;
        }

        bool hw_vmread(void *, uint32_t field, uint64_t *out) noexcept {
            if (!out || !in_ring0_cli())
                return false;
            uint8_t err = 0;
            uint64_t val = 0;
            const uint64_t f = field;
            __asm__ volatile("vmread %2,%1; setbe %0" : "=rm"(err), "=r"(val) : "r"(f) : "cc", "memory");
            if (err != 0u)
                return false;
            *out = val;
            return true;
        }

        bool hw_invept(void *, uint64_t eptp) noexcept {
            if (!in_ring0_cli())
                return false;

            struct {
                    uint64_t eptp;
                    uint64_t reserved;
            } desc{eptp, 0u};

            const uint64_t type = eptp ? 1u : 2u;
            uint8_t err = 0;
            __asm__ volatile("invept %2,%1; setbe %0" : "=rm"(err) : "r"(type), "m"(desc) : "cc", "memory");
            return err == 0u;
        }

        bool hw_invvpid(void *, uint16_t vpid, bool all) noexcept {
            if (!in_ring0_cli() || !vpid)
                return false;
            const uint64_t desc[2]{all ? 0u : static_cast<uint64_t>(vpid), 0u};
            const uint64_t type = all ? 2u : 1u;
            uint8_t err{};
            __asm__ volatile("invvpid %2,%1; setbe %0" : "=rm"(err) : "r"(type), "m"(desc) : "cc", "memory");
            return err == 0u;
        }

        bool hw_vmxoff(void *ctx) noexcept {
            if (!in_ring0_cli())
                return false;
            uint8_t err = 0;
            __asm__ volatile("vmxoff; setbe %0" : "=rm"(err) : : "cc", "memory");
            if (err == 0u && ctx)
                *static_cast<uint64_t *>(ctx) = 0u;
            return err == 0u;
        }

        uint64_t hw_current_vmcs(void *ctx) noexcept {
            return ctx ? *static_cast<const uint64_t *>(ctx) : 0u;
        }

        bool hw_switch_vmcs(void *ctx, uint64_t, uint64_t to_pa) noexcept {
            if (!to_pa)
                return true;
            return hw_vmptrld(ctx, to_pa);
        }

        bool hw_xstate_save(void *, hv_xstate *out) noexcept {
            if (!out || !in_ring0_cli())
                return false;
            uint64_t cr0 = 0, cr4 = 0;
            __asm__ volatile("mov %%cr0,%0" : "=r"(cr0));
            __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
            out->layout_version = kHvXstateLayoutV1;
            out->reserved = 0u;
            out->supported_mask = kHvXstateCapXcr0 | kHvXstateCapFxsave;
            out->xss = 0u;
            out->xstate_bv = kHvXstateLegacyBvMask;
            if ((cr4 & (1ull << 18)) != 0u) {
                uint32_t lo = 0, hi = 0;
                __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0u) : "memory");
                out->xcr0 = (static_cast<uint64_t>(hi) << 32) | lo;
            } else {
                out->xcr0 = 1u;
            }
            if ((cr0 & ((1ull << 2) | (1ull << 3))) == 0u) {
                __asm__ volatile("fxsave64 %0" : "=m"(out->fxsave) : : "memory");
            }
            return true;
        }

        bool hw_xstate_load(void *, const hv_xstate *in, bool) noexcept {
            if (!in || !in_ring0_cli())
                return false;
            uint64_t cr0 = 0, cr4 = 0;
            __asm__ volatile("mov %%cr0,%0" : "=r"(cr0));
            __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
            if ((cr4 & (1ull << 18)) != 0u && (in->xcr0 & 1u) != 0u) {
                const uint32_t lo = static_cast<uint32_t>(in->xcr0);
                const uint32_t hi = static_cast<uint32_t>(in->xcr0 >> 32);
                __asm__ volatile("xsetbv" : : "c"(0u), "a"(lo), "d"(hi) : "memory");
            }
            if ((cr0 & ((1ull << 2) | (1ull << 3))) == 0u) {
                __asm__ volatile("fxrstor64 %0" : : "m"(in->fxsave) : "memory");
            }
            return true;
        }

        bool hw_enter_native(void *native_ctx) noexcept {
            if (!native_ctx || !in_ring0_cli())
                return false;
            return syle_vmx_enter_raw(static_cast<native_entry_ctx *>(native_ctx));
        }

    }  // namespace

    hv_status session::open_native(uint32_t pcpu_id, const vmx_memory_ops &mem_ops,
                                   [[maybe_unused]] entry_observer observer) noexcept {
        if (at(pcpu_id) != this)
            return hv_status::invalid_arg;
        if (_held || registered(static_cast<int32_t>(pcpu_id)))
            return hv_status::busy;
        if (!mem_ops.allocate || !mem_ops.release || !mem_ops.map)
            return hv_status::invalid_arg;
        unsigned phys_bits = 0;
        if (!in_ring0_cli() || !has_intel_vmx(phys_bits))
            return hv_status::unsupported;

        _session = {};
        _current_vmcs = 0u;

        _session.ops = {};
        _session.ops.context = &_current_vmcs;
        _session.memory = mem_ops;
        _session.ops.physical_bits = phys_bits;
        _session.ops.intel_vmx = true;
        _session.ops.capture = &hw_capture;
        _session.ops.read_msr = &hw_read_msr;
        _session.ops.vmxon = &hw_vmxon;
        _session.ops.vmclear = &hw_vmclear;
        _session.ops.vmptrld = &hw_vmptrld;
        _session.ops.vmwrite = &hw_vmwrite;
        _session.ops.invept = &hw_invept;
        _session.ops.vmxoff = &hw_vmxoff;

        transport_ops tr{};
        tr.session = &_session;
        tr.run_ctx = &_current_vmcs;
        tr.vmread = &hw_vmread;
        tr.enter = nullptr;
        tr.xstate_cap_mask = kHvXstateCapXcr0 | kHvXstateCapFxsave;
        tr.enter_native = &hw_enter_native;
#ifdef SYLE_PERF
        tr.observe_entry = observer;
#endif
        tr.current_vmcs = &hw_current_vmcs;
        tr.switch_vmcs = &hw_switch_vmcs;
        tr.invvpid = &hw_invvpid;
        tr.xstate_save = &hw_xstate_save;
        tr.xstate_load = &hw_xstate_load;
        tr.read_msr = &hw_read_msr;
        tr.write_msr = &hw_write_msr;

        uint64_t cr4 = 0;
        __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
        _vmxe_enabled_by_us = (cr4 & (1ull << 13)) == 0u;
        if (_vmxe_enabled_by_us) {
            cr4 |= (1ull << 13);
            __asm__ volatile("mov %0,%%cr4" : : "r"(cr4) : "memory");
        }

        const auto st = open_registered(tr);
        if (st != hv_status::ok) {
            if (transport.session == &_session) {
                _held = true;
                return st;
            }
            if (_vmxe_enabled_by_us) {
                uint64_t cur_cr4 = 0;
                __asm__ volatile("mov %%cr4,%0" : "=r"(cur_cr4));
                cur_cr4 &= ~(1ull << 13);
                __asm__ volatile("mov %0,%%cr4" : : "r"(cur_cr4) : "memory");
                _vmxe_enabled_by_us = false;
            }
            return st;
        }
        _held = true;
        _opened = true;
        return hv_status::ok;
    }

    hv_status session::close_native() noexcept {
        if (!_held)
            return hv_status::ok;
        const auto st = close_registered();
        if (st != hv_status::ok)
            return st;
        if (_vmxe_enabled_by_us) {
            uint64_t cur_cr4 = 0;
            __asm__ volatile("mov %%cr4,%0" : "=r"(cur_cr4));
            cur_cr4 &= ~(1ull << 13);
            __asm__ volatile("mov %0,%%cr4" : : "r"(cur_cr4) : "memory");
            _vmxe_enabled_by_us = false;
        }
        _opened = false;
        _held = false;
        _current_vmcs = 0u;
        return hv_status::ok;
    }

    bool session::invept(uint64_t eptp) const noexcept {
        if (!native_active())
            return false;
        return hw_invept(nullptr, eptp);
    }

    hv_status backend::open_native_pcpu(uint32_t pcpu_id, const vmx_memory_ops &mem_ops,
                                        entry_observer observer) noexcept {
        auto *np = session::at(pcpu_id);
        if (!np)
            return hv_status::invalid_arg;
        return np->native_active() ? hv_status::ok : np->open_native(pcpu_id, mem_ops, observer);
    }

    hv_status backend::close_native_pcpu(uint32_t pcpu_id) noexcept {
        auto *np = session::at(pcpu_id);
        return np ? np->close_native() : hv_status::ok;
    }

    bool backend::native_pcpu_active(uint32_t pcpu_id) noexcept {
        auto *np = session::at(pcpu_id);
        return np && np->native_active();
    }

    bool backend::invept_native_pcpu(uint32_t pcpu_id, uint64_t eptp) noexcept {
        auto *np = session::at(pcpu_id);
        return (!np || !np->native_active()) ? true : np->invept(eptp);
    }

}  // namespace syle::vmx

// Pinned hardware session and retained C entry points.
static bool canon(uint64_t v) {
    uint64_t x = v >> 47;
    return x == 0 || x == 0x1ffff;
}

static bool fixed(uint64_t v, uint64_t lo, uint64_t hi) {
    return (v & lo) == lo && !(v & ~hi);
}

static bool rd(struct vmx_session *c, uint32_t n, uint64_t *v) {
    return c->ops.read_msr(c->ops.context, n, v);
}

bool syle::vmx::session::open_session(vmx_session &state, const vmx_ops *o) noexcept {
    auto *c = &state;
    if (!c || !o || !o->intel_vmx || o->physical_bits < 32 || o->physical_bits > 52 || !o->capture || !o->read_msr ||
        !o->vmxon || !o->vmclear || !o->vmptrld || !o->vmwrite || !o->invept || !o->vmxoff || !c->memory.allocate ||
        !c->memory.release || !c->memory.map || !c->memory.writeback || c->quarantined || c->ready || c->cpu.active ||
        c->cpu.page || c->vmcs.page)
        return false;
    c->ops = *o;
    c->vmcs = vmx_vmcs_resource{0, 0, true, false};
    if (!vmx_host_read_caps(c) || !vmx_host_capture(c))
        return false;
    c->cpu.page = c->memory.allocate(c->memory.context);
    if (!vmx_region_initialize(c->cpu.page, c->basic, c->caps.physical_bits, &c->memory))
        return false;
    return vmx_cpu_enable(&c->cpu, &c->ops);
}

bool vmx_cpu_enable(struct vmx_cpu_resource *cpu, const struct vmx_ops *ops) {
    if (!cpu || !ops || !ops->vmxon || !cpu->page || cpu->active)
        return false;
    if (!ops->vmxon(ops->context, cpu->page))
        return false;
    cpu->active = true;
    return true;
}

bool vmx_vmcs_select(const struct vmx_cpu_resource *cpu, struct vmx_vmcs_resource *vmcs, const struct vmx_ops *ops) {
    if (!cpu || !cpu->active || !vmcs || !vmcs->page || vmcs->detached || !ops || !ops->vmclear || !ops->vmptrld)
        return false;
    return ops->vmclear(ops->context, vmcs->page) && ops->vmptrld(ops->context, vmcs->page);
}

bool vmx_host_read_caps(struct vmx_session *c) {
    uint64_t feature, misc;
    struct lvp_caps *p = &c->caps;
    if (!rd(c, 0x3a, &feature) || (feature & 5) != 5 || !rd(c, 0x480, &c->basic))
        return false;
    uint64_t b = c->basic;
    unsigned size = (b >> 32) & 0x1fff;
    if ((b & 0x80000000u) || !size || size > 4096 || ((b >> 50) & 15) != 6)
        return false;
    bool t = !!(b & (1ull << 55));
    if (!rd(c, t ? 0x48d : 0x481, &p->pin) || !rd(c, t ? 0x48e : 0x482, &p->primary) || !rd(c, 0x48b, &p->secondary) ||
        !rd(c, t ? 0x490 : 0x484, &p->entry) || !rd(c, t ? 0x48f : 0x483, &p->exit) || !rd(c, 0x48c, &p->ept) ||
        !rd(c, 0x485, &misc) || !rd(c, 0x486, &p->cr0_fixed0) || !rd(c, 0x487, &p->cr0_fixed1) ||
        !rd(c, 0x488, &p->cr4_fixed0) || !rd(c, 0x489, &p->cr4_fixed1))
        return false;
    p->physical_bits = c->ops.physical_bits;
    p->timer_shift = misc & 31;
    p->want_wbinvd = true;
    return true;
}

bool vmx_host_capture(struct vmx_session *c) {
    struct vmx_host *h = &c->host;
    if (!c->ops.capture(c->ops.context, h))
        return false;
    uint64_t sc;
    if (!rd(c, 0x277, &h->pat) || !rd(c, 0xc0000080, &h->efer) || !rd(c, 0xc0000100, &h->fs_base) ||
        !rd(c, 0xc0000101, &h->gs_base) || !rd(c, 0x174, &sc) || sc > UINT32_MAX || !rd(c, 0x175, &h->sysenter_esp) ||
        !rd(c, 0x176, &h->sysenter_eip) || !rd(c, 0x1d9, &h->debugctl))
        return false;
    h->sysenter_cs = (uint32_t)sc;
    uint16_t segs[] = {h->es, h->cs, h->ss, h->ds, h->fs, h->gs, h->tr};
    for (unsigned i = 0; i < 7; i++)
        if (segs[i] & 7)
            return false;
    if (!h->cs || !h->ss || !h->tr || h->tr_access != 0x8b || h->tr_limit < 103 || h->tr + 15u > h->gdt_limit)
        return false;
    if (h->flags & ((1u << 9) | (1u << 10)) || h->dr7 != 0x400 || h->debugctl || !(h->cr4 & (1u << 13)) ||
        (h->cr4 & ((1u << 12) | (1u << 17) | (1u << 18) | (1u << 22) | (1u << 23))))
        return false;
    if (!(h->cr0 & 1) || !(h->cr0 & (1ull << 31)) || (h->cr0 & 12) || !(h->cr4 & (1u << 9)) ||
        (h->efer & 0x500) != 0x500)
        return false;
    if (!fixed(h->cr0, c->caps.cr0_fixed0, c->caps.cr0_fixed1) ||
        !fixed(h->cr4, c->caps.cr4_fixed0, c->caps.cr4_fixed1))
        return false;
    if (!canon(h->fs_base) || !canon(h->gs_base) || !canon(h->tr_base) || !canon(h->gdt_base) || !canon(h->idt_base) ||
        !canon(h->sysenter_esp) || !canon(h->sysenter_eip))
        return false;
    if ((h->cr3 & 0xfe7u) || (h->cr3 >> c->caps.physical_bits))
        return false;
    for (unsigned i = 0; i < 8; i++) {
        unsigned type = (h->pat >> (8 * i)) & 255;
        if (type != 0 && type != 1 && type != 4 && type != 5 && type != 6 && type != 7)
            return false;
    }
    return true;
}

bool vmx_region_initialize(uint64_t page, uint64_t basic, unsigned physical_bits, const struct vmx_memory_ops *o) {
    if (!o || !o->writeback || !o->map || physical_bits < 32 || physical_bits > 52)
        return false;
    unsigned bits = (basic & (UINT64_C(1) << 48)) ? 32 : physical_bits;
    if (!page || (page & 4095) || page > ((UINT64_C(1) << bits) - 4096) || !o->writeback(o->context, page))
        return false;
    auto *v = static_cast<unsigned char *>(o->map(o->context, page));
    if (!v || ((uintptr_t)v & 7))
        return false;
    for (unsigned i = 0; i < 4096; i++)
        v[i] = 0;
    uint32_t rev = basic & 0x7fffffff;
    for (unsigned i = 0; i < 4; i++)
        v[i] = (unsigned char)(rev >> (8 * i));
    return true;
}

bool syle::vmx::session::detach_session_vmcs(vmx_session &state) noexcept {
    auto *c = &state;
    if (!c)
        return false;
    c->ready = false;
    if (c->quarantined || !c->cpu.active)
        return false;
    if (c->vmcs.detached)
        return true;
    if (!c->vmcs.page)
        return false;
    if (!c->ops.vmclear(c->ops.context, c->vmcs.page))
        return false;
    if (!c->ops.invept(c->ops.context, c->vmcs.eptp))
        return false;
    c->vmcs.detached = true;
    return true;
}

bool syle::vmx::session::release_session_vmcs(vmx_session &state) noexcept {
    auto *c = &state;
    if (!detach_session_vmcs(state))
        return false;
    if (!c->vmcs.page)
        return true;
    if (c->vmcs.borrowed) {
        c->vmcs.page = 0;
        c->vmcs.borrowed = false;
        return true;
    }
    struct vmx_memory_ops *o = &c->memory;
    if (!o->release || !o->release(o->context, c->vmcs.page))
        return false;
    c->vmcs.page = 0;
    return true;
}

bool syle::vmx::session::quiesce_session(vmx_session &state) noexcept {
    auto *c = &state;
    if (!c)
        return false;
    c->ready = false;
    if (c->quarantined)
        return false;
    if (c->cpu.active) {
        if (!detach_session_vmcs(state))
            return false;
        if (!c->ops.vmxoff(c->ops.context))
            return false;
        c->cpu.active = false;
    }
    return true;
}

bool syle::vmx::session::close_session(vmx_session &state, bool (*barrier)(void *), void *ctx) noexcept {
    auto *c = &state;
    if (!quiesce_session(state))
        return false;
    /* VMXOFF has completed (or VMX was never entered). The trusted caller
     * additionally owns exclusion of entry/async producers. A failed barrier
     * retains pages, but must not cause VMX instructions to be replayed. */
    if (barrier && !barrier(ctx))
        return false;
    bool ok = true;
    struct vmx_memory_ops *o = &c->memory;
    if (c->vmcs.page) {
        if (c->vmcs.borrowed) {
            c->vmcs.page = 0;
            c->vmcs.borrowed = false;
        } else if (o->release && o->release(o->context, c->vmcs.page))
            c->vmcs.page = 0;
        else
            ok = false;
    }
    if (c->cpu.page) {
        if (o->release && o->release(o->context, c->cpu.page))
            c->cpu.page = 0;
        else
            ok = false;
    }
    return ok;
}

bool vmx_vmcs_program_guest(struct vmx_session *c) {
    const struct vmx_ops *o = &c->ops;
    for (unsigned i = 0; i < c->plan.count; i++)
        if (!o->vmwrite(o->context, c->plan.fields[i].encoding, c->plan.fields[i].value))
            return false;
    return true;
}

bool vmx_host_program_return(struct vmx_session *c, uint64_t rsp, uint64_t rip) {
    const struct vmx_ops *o = &c->ops;
    struct vmx_host *h = &c->host;
#define W(k, v)                                \
    do {                                       \
        if (!o->vmwrite(o->context, (k), (v))) \
            return false;                      \
    } while (0)
    W(0xc00, h->es);
    W(0xc02, h->cs);
    W(0xc04, h->ss);
    W(0xc06, h->ds);
    W(0xc08, h->fs);
    W(0xc0a, h->gs);
    W(0xc0c, h->tr);
    W(0x4c00, h->sysenter_cs);
    W(0x2c00, h->pat);
    W(0x2c02, h->efer);
    W(0x6c00, h->cr0);
    W(0x6c02, h->cr3);
    W(0x6c04, h->cr4);
    W(0x6c06, h->fs_base);
    W(0x6c08, h->gs_base);
    W(0x6c0a, h->tr_base);
    W(0x6c0c, h->gdt_base);
    W(0x6c0e, h->idt_base);
    W(0x6c10, h->sysenter_esp);
    W(0x6c12, h->sysenter_eip);
    W(0x6c14, rsp);
    W(0x6c16, rip);
#undef W
    return true;
}

namespace {
    bool binding_ops(const vmx_ops *o, const vmx_memory_ops &memory, vmx_role_allocate_fn allocate) {
        return o && o->intel_vmx && o->physical_bits >= 32 && o->physical_bits <= 52 && o->capture && o->read_msr &&
               o->vmxon && o->vmclear && o->vmptrld && o->vmwrite && o->invept && o->vmxoff &&
               (allocate || memory.allocate) && memory.release && memory.map && memory.writeback;
    }

    bool binding_input(const syle::vmx::vmx_guest_binding &guest, uint64_t rsp, uint64_t rip) {
        return guest.context && guest.owns_page && guest.prepare && rsp && rip && !(rsp & 15) && canon(rsp) &&
               canon(rip);
    }
}  // namespace

bool syle::vmx::session::allocate_region(vmx_session &state, const syle::vmx::vmx_guest_binding &guest, uint64_t &page,
                                      vmx_memory_role role, vmx_role_allocate_fn allocate) noexcept {
    auto &c = state;
    auto &memory = c.memory;
    page = allocate ? allocate(memory.context, role) : memory.allocate(memory.context);
    const uint64_t base = page & ~UINT64_C(4095);
    // Check cross-owner aliases before mapping, clearing or releasing a page.
    if (page &&
        ((&page == &c.vmcs.page && base == (c.cpu.page & ~UINT64_C(4095))) || guest.owns_page(guest.context, base))) {
        c.quarantined = true;
        return false;
    }
    return vmx_region_initialize(page, c.basic, c.caps.physical_bits, &memory);
}

bool syle::vmx::session::open_guest_session(vmx_session &state, const vmx_ops *ops, const syle::vmx::vmx_guest_binding &guest,
                                         uint64_t rsp, uint64_t rip, vmx_role_allocate_fn allocate) noexcept {
    auto &c = state;
    c.open_stage = 1;
    if (!binding_ops(ops, c.memory, allocate) || !binding_input(guest, rsp, rip) || c.quarantined || c.cpu.active || c.ready ||
        c.cpu.page || c.vmcs.page)
        return false;
    c.ops = *ops;
    c.vmcs.eptp = guest.eptp;
    c.vmcs.detached = false;
    c.open_stage = 2;
    if (!vmx_host_read_caps(&c))
        return false;
    c.open_stage = 3;
    if (!vmx_host_capture(&c))
        return false;
    c.open_stage = 4;
    if (!guest.prepare(guest.context, &c.caps, &c.plan) || c.plan.count > LVP_MAX_FIELDS)
        return false;
    c.open_stage = 5;
    if (!allocate_region(state, guest, c.cpu.page, VMX_MEMORY_VMXON, allocate) ||
        !allocate_region(state, guest, c.vmcs.page, VMX_MEMORY_VMCS, allocate))
        goto fail;
    c.open_stage = 6;
    if (!vmx_cpu_enable(&c.cpu, &c.ops))
        goto fail;
    c.open_stage = 7;
    if (!vmx_vmcs_select(&c.cpu, &c.vmcs, &c.ops))
        goto fail;
    c.open_stage = 8;
    if (!vmx_vmcs_program_guest(&c))
        goto fail;
    c.open_stage = 9;
    if (!vmx_host_program_return(&c, rsp, rip))
        goto fail;
    c.ready = true;
    c.open_stage = 10;
    return true;
fail:
    (void)close_session(state);
    return false;
}

bool syle::vmx::session::refresh_guest_host(vmx_session &state) noexcept {
    auto &c = state;
    c.open_stage = 1;
    if (!binding_ops(&c.ops, c.memory, nullptr) || c.quarantined || !c.cpu.active || !c.cpu.page || c.ready || c.vmcs.page ||
        !c.vmcs.detached)
        return false;
    c.open_stage = 3;
    return vmx_host_capture(&c);
}

bool syle::vmx::session::rebind_guest(vmx_session &state, const syle::vmx::vmx_guest_binding &guest, uint64_t rsp,
                                   uint64_t rip, vmx_role_allocate_fn allocate) noexcept {
    auto &c = state;
    c.open_stage = 1;
    if (!binding_ops(&c.ops, c.memory, allocate) || !binding_input(guest, rsp, rip) || c.quarantined || !c.cpu.active ||
        !c.cpu.page || c.ready || c.vmcs.page || !c.vmcs.detached)
        return false;
    if (guest.owns_page(guest.context, c.cpu.page)) {
        c.quarantined = true;
        return false;
    }
    c.open_stage = 3;
    if (!vmx_host_capture(&c))
        return false;
    c.open_stage = 4;
    if (!guest.prepare(guest.context, &c.caps, &c.plan) || c.plan.count > LVP_MAX_FIELDS)
        return false;
    c.vmcs.eptp = guest.eptp;
    // An initialization failure must not clear a never-selected control page.
    c.open_stage = 5;
    if (!allocate_region(state, guest, c.vmcs.page, VMX_MEMORY_VMCS, allocate))
        return false;
    c.vmcs.detached = false;
    c.vmcs.borrowed = false;
    c.open_stage = 7;
    if (!vmx_vmcs_select(&c.cpu, &c.vmcs, &c.ops))
        return false;
    c.open_stage = 8;
    if (!vmx_vmcs_program_guest(&c))
        return false;
    c.open_stage = 9;
    if (!vmx_host_program_return(&c, rsp, rip))
        return false;
    c.ready = true;
    c.open_stage = 10;
    return true;
}

bool syle::vmx::session::rebind_guest_borrowed(vmx_session &state, const syle::vmx::vmx_guest_binding &guest, uint64_t rsp,
                                            uint64_t rip, uint64_t borrowed_vmcs_pa) noexcept {
    auto &c = state;
    c.open_stage = 1;
    if (!binding_ops(&c.ops, c.memory, nullptr) || !binding_input(guest, rsp, rip) || c.quarantined || !c.cpu.active ||
        !c.cpu.page || c.ready || c.vmcs.page || !c.vmcs.detached || !borrowed_vmcs_pa ||
        (borrowed_vmcs_pa & 4095u) != 0)
        return false;
    const uint64_t base = borrowed_vmcs_pa & ~UINT64_C(4095);
    if (base == (c.cpu.page & ~UINT64_C(4095)) || guest.owns_page(guest.context, base) ||
        guest.owns_page(guest.context, c.cpu.page)) {
        c.quarantined = true;
        return false;
    }
    // Caller already bound borrowed_vmcs_pa on this pCPU via syle::vp::bind_pcpu,
    // so native lvb_capture_idle() is intentionally false here. Host state must
    // already be captured by open_cpu() or refresh_host() prior to bind_pcpu().
    c.open_stage = 3;
    if (!c.host.cr0 || !c.host.cr4 || !c.host.cs || !c.host.tr)
        return false;
    c.open_stage = 4;
    if (!guest.prepare(guest.context, &c.caps, &c.plan) || c.plan.count > LVP_MAX_FIELDS)
        return false;
    c.vmcs.eptp = guest.eptp;
    c.vmcs.page = borrowed_vmcs_pa;
    c.vmcs.detached = false;
    c.vmcs.borrowed = true;
    // Caller already bound borrowed_vmcs_pa on this pCPU via syle::vp::bind_pcpu;
    // do not repeat VMCLEAR/VMPTRLD here.
    c.open_stage = 8;
    if (!vmx_vmcs_program_guest(&c))
        return false;
    c.open_stage = 9;
    if (!vmx_host_program_return(&c, rsp, rip))
        return false;
    c.ready = true;
    c.open_stage = 10;
    return true;
}
