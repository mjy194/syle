#ifdef SYLE_HOST_PARALLEL
extern "C" {
#include "../../../include/syle/host_ap.h"
#include "../../../include/syle/host_smp_boot.h"
}
#endif
#include "host_mp.h"
#include "host_parallel.h"
#include "host_pool.h"
#include "../vmx/cpu_native.h"
#include "../vmx/vmx_backend.hpp"
#ifdef SYLE_NESTED_VMX
#include "../vmx/nested/vmx_nested_batch.h"
#endif
#include "../../../hv/mach_profile.h"
extern "C" {
#include "../../../include/syle/host_context.h"
#include "../../../include/syle/host_log.h"
#include "../../../include/syle/host_memory.h"
}

#define host_pool (syle::host_pool())

namespace {
    bool vmx_pcpu_vmread(void *ctx, uint32_t field, uint64_t *out) noexcept {
        return lvb_read(static_cast<lvb_context *>(ctx), field, out);
    }

    bool vmx_pcpu_enter_native(void *ctx) noexcept {
        return lvn_enter(ctx);
    }

    uint64_t vmx_pcpu_current_vmcs(void *ctx) noexcept {
        const auto *b = static_cast<const lvb_context *>(ctx);
        return b ? b->current : 0u;
    }

    bool vmx_pcpu_switch_vmcs(void *ctx, uint64_t from_pa, uint64_t to_pa) noexcept {
        auto *b = static_cast<lvb_context *>(ctx);
        return b && lvb_switch_current(b, from_pa, to_pa);
    }

    bool vmx_pcpu_xstate_save(void *ctx, syle::hv_xstate *out) noexcept {
        return out && lvn_xstate_save(ctx, &out->xcr0, out->fxsave, &out->xstate_bv);
    }

    bool vmx_pcpu_xstate_load(void *ctx, const syle::hv_xstate *in, bool is_guest) noexcept {
        return in && lvn_xstate_load(ctx, in->xcr0, in->fxsave, in->xstate_bv, is_guest);
    }

    bool vmx_pcpu_read_msr(void *ctx, uint32_t msr, uint64_t *out) noexcept {
        return lvn_read_msr(ctx, msr, out);
    }

    bool vmx_pcpu_write_msr(void *ctx, uint32_t msr, uint64_t val) noexcept {
        return lvn_write_msr(ctx, msr, val);
    }

    bool vmx_pcpu_rebind_native_fault(void *native_ctx, uint32_t pcpu_id) noexcept {
        return lvn_rebind_fault_slot(static_cast<struct lvn_context *>(native_ctx), pcpu_id != 0u);
    }

    bool open_vmx_pcpu(uint32_t pcpu_id, firmware_cpu_session &sess) noexcept {
        const syle::vmx::backend::pcpu_transport transport{
            &sess.host,
            &sess.ops,
            &sess.backend,
            vmx_pcpu_vmread,
            nullptr,
            syle::kHvXstateCapXcr0 | syle::kHvXstateCapFxsave,
            vmx_pcpu_enter_native,
            vmx_pcpu_current_vmcs,
            vmx_pcpu_switch_vmcs,
            vmx_pcpu_xstate_save,
            vmx_pcpu_xstate_load,
            vmx_pcpu_read_msr,
            vmx_pcpu_write_msr,
            vmx_pcpu_rebind_native_fault,
        };
        if (syle::vmx::backend::register_pcpu(pcpu_id, transport) != syle::hv_status::ok)
            return false;
        if (syle::vmx::backend::enable_pcpu(pcpu_id) != syle::hv_status::ok) {
            // Detach immediately if no VMXON/VMCS page remains; otherwise keep registered
            // so explicit close_vmx_pcpu() can reclaim the retained hardware state.
            (void)syle::vmx::backend::unregister_pcpu(pcpu_id);
            return false;
        }
        return true;
    }

    bool close_vmx_pcpu(uint32_t pcpu_id, firmware_cpu_session &sess) noexcept {
        const auto dis = syle::vmx::backend::disable_pcpu(pcpu_id);
        if (dis == syle::hv_status::unsupported)
            return lvh_close(&sess.host);
        if (dis != syle::hv_status::ok)
            return false;
        return syle::vmx::backend::unregister_pcpu(pcpu_id) == syle::hv_status::ok;
    }

    bool bsp_lane_ready(bool write) noexcept {
        return host_pool.bsp.host.cpu.active && host_pool.bsp.backend.bound &&
               (!write || host_pool.bsp.ops.vmwrite != nullptr);
    }
}  // namespace
#ifdef SYLE_HOST_PARALLEL
#define FMP_HOST_CPUS host_pool.count

namespace {
    constinit syle_host_mp_ops mp_ops{};

    struct wait_stat {
            uint64_t ticks;
    };

    constinit wait_stat mp_wait[FMP_RUN + 1]{};
}  // namespace

unsigned fmp_owner(unsigned id) {
    return syle_hv_host_pool_owner(id, host_pool.count);
}

static constinit const char *fmp_fail_reason = "FIRMWARE MANAGEMENT HOST AP UNAVAILABLE";

const char *firmware_managed_host_error(void) {
    return fmp_fail_reason;
}

uint32_t fmp_lapic_id(void) {
    return host_apic_id(&host_pool.apic);
}

static void fmp_lapic_eoi(void) {
    host_apic_eoi(&host_pool.apic);
}

static bool fmp_send_ipi(uint32_t target, uint32_t command) {
    return host_apic_send(&host_pool.apic, target, command);
}

uint64_t fmp_tsc(void) {
    uint32_t low, high;
    __asm__ volatile("lfence;rdtsc;lfence" : "=a"(low), "=d"(high)::"memory");
    return ((uint64_t)high << 32) | low;
}

static bool fmp_acquire_ap(struct fmp_cpu *ap) {
    uint64_t cr0, cr4, low, high;
    if (!firmware_cpu_reset_closed(&ap->session) ||
        !lvb_bind_owned(&ap->session.backend, mp_ops.memory, &ap->session.ops, true) ||
        ap->session.backend.apic_id != ap->ap_id || !lvb_is_owner(&ap->session.backend) ||
        !ap->session.ops.read_msr(ap->session.ops.context, 0x488, &low) ||
        !ap->session.ops.read_msr(ap->session.ops.context, 0x489, &high))
        return false;
    __asm__ volatile("mov %%cr4,%0" : "=r"(ap->session.control.cr4));
    cr4 = ap->session.control.cr4 | 0x2000;
    if ((cr4 & low) != low || (cr4 & ~high) || (ap->session.control.cr4 & 0x2000))
        return false;
    __asm__ volatile("mov %0,%%cr4" ::"r"(cr4) : "memory");
    ap->session.control.vmxe_changed = true;
    static_assert(1u + HOST_AP_LIMIT <= syle::vmx::backend::kMaxPcpus, "HOST_AP_LIMIT exceeds vmx::backend::kMaxPcpus");
    const uint32_t pcpu_id = static_cast<uint32_t>(ap - host_pool.aps) + 1u;
    if (!open_vmx_pcpu(pcpu_id, ap->session))
        return false;
    __asm__ volatile("mov %%cr0,%0" : "=r"(cr0));
    const struct lvp_caps *bsp = &host_pool.bsp.host.caps, *caps = &ap->session.host.caps;
    return cr0 == ap->session.host.host.cr0 && ap->session.host.basic == host_pool.bsp.host.basic &&
           caps->pin == bsp->pin && caps->primary == bsp->primary && caps->secondary == bsp->secondary &&
           caps->entry == bsp->entry && caps->exit == bsp->exit && caps->ept == bsp->ept &&
           caps->cr0_fixed0 == bsp->cr0_fixed0 && caps->cr0_fixed1 == bsp->cr0_fixed1 &&
           caps->cr4_fixed0 == bsp->cr4_fixed0 && caps->cr4_fixed1 == bsp->cr4_fixed1 &&
           caps->physical_bits == bsp->physical_bits && caps->timer_shift == bsp->timer_shift;
}

/* Owning AP only, after its Guest/nested VMCS users have been joined and
 * cleared. Release the primary VMCS without VMXOFF or restoring CR4. */
static bool fmp_release_primary(struct fmp_cpu *ap) {
    if (!ap->session.backend.bound || !lvb_is_owner(&ap->session.backend) || !ap->session.host.cpu.active)
        return false;
    if (syle::vmx::backend::owns_vmcs_page(ap->session.host.vmcs.page)) {
        ap->session.host.ready = false;
        ap->session.host.vmcs.detached = true;
        ap->session.host.vmcs.page = 0;
        ap->session.host.vmcs.borrowed = false;
        return true;
    }
    return lvh_release_vmcs(&ap->session.host);
}

static bool fmp_hp_owner(void *c) {
    return lvb_is_owner(&((struct fmp_cpu *)c)->session.backend);
}

static bool fmp_hp_release(void *c) {
    return fmp_release_primary(static_cast<fmp_cpu *>(c));
}

static bool fmp_hp_close(void *c) {
    auto *ap = static_cast<struct fmp_cpu *>(c);
    const uint32_t pcpu_id = static_cast<uint32_t>(ap - host_pool.aps) + 1u;
    return close_vmx_pcpu(pcpu_id, ap->session);
}

static bool fmp_hp_reset(void *c) {
    return firmware_cpu_reset_closed(&((struct fmp_cpu *)c)->session);
}

static uint64_t fmp_hp_restore_cr4(void *c, uint64_t saved) {
    (void)c;
    uint64_t cr4;
    __asm__ volatile("mov %1,%%cr4;mov %%cr4,%0" : "=r"(cr4) : "r"(saved) : "memory");
    return cr4;
}

static bool fmp_close_ap(struct fmp_cpu *ap) {
    const struct syle_hp_close_ops ops = {ap,           fmp_hp_owner,       fmp_hp_release,
                                          fmp_hp_close, fmp_hp_restore_cr4, fmp_hp_reset};
    return syle_hp_close_ap(ap->session.backend.bound, ap->session.host.cpu.active, &ap->session.control.vmxe_changed,
                            ap->session.control.cr4,
#if defined(SYLE_RUNTIME_SMP) && defined(SYLE_HOST_PARALLEL)
                            &ap->entry_write_count,
#else
                            0,
#endif
                            &ops);
}

namespace {
    bool read_exit_field(void *raw, uint32_t field, uint64_t *value) {
        return lvb_read(static_cast<lvb_context *>(raw), field, value);
    }

    bool restored(const fmp_cpu &ap, const lvs_state &state) {
        uint64_t cr0, cr3, cr4;
        __asm__ volatile("mov %%cr0,%0" : "=r"(cr0));
        __asm__ volatile("mov %%cr3,%0" : "=r"(cr3));
        __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
        const auto &host = ap.session.host.host;
        return !state.host_dirty && cr0 == host.cr0 && cr3 == host.cr3 && cr4 == host.cr4;
    }

    bool run_guest(fmp_cpu &ap, const syle_hmp_guest_view &v) {
        const uint64_t current = ap.session.backend.current;
        if (!ap.session.host.ready || !current || !v.ops || !v.state || !v.native ||
            (current != v.l1_page && current != v.l2_page))
            return false;
#if defined(SYLE_RUNTIME_SMP)
        if (ap.entry_write_count > sizeof ap.entry_writes / sizeof *ap.entry_writes)
            return false;
        for (unsigned i = 0; i < ap.entry_write_count; ++i) {
            const auto &write = ap.entry_writes[i];
            if (!ap.session.ops.vmwrite(ap.session.ops.context, write.field, write.value))
                return false;
        }
        ap.entry_write_count = 0;
#endif
#if defined(SYLE_RUNTIME_SMP) && defined(SYLE_NESTED_VMX)
        if (v.fast_enter) {
            auto ops = *v.ops;
            ops.enter = v.fast_enter;
            ap.register_burst_ok = true;
            ap.run = mp_ops.run_guest(static_cast<unsigned>(ap.b), v.state, &ops);
            if (!ap.register_burst_ok)
                return false;
        } else
#endif
            ap.run = mp_ops.run_guest(static_cast<unsigned>(ap.b), v.state, v.ops);

        ap.run_reason = UINT64_MAX;
        if (v.cached_count && v.cached_fields) {
            if (!syle_hmp_capture_exit(v.l1_page, ap.session.backend.current,
                                       ap.run == LVS_EXIT && v.native->entry_status == 1,
                                       &ap.session.backend, read_exit_field, &ap.run_reason, v.cached_fields,
                                       v.cached_count))
                return false;
        } else if (ap.a && ap.run == LVS_EXIT && !lvb_read(&ap.session.backend, 0x4402, &ap.run_reason))
            return false;
        return restored(ap, *v.state);
    }

    bool guest_command(fmp_cpu &ap) {
        if (!mp_ops.describe)
            return mp_ops.vm_command && mp_ops.vm_command(&ap);
        const unsigned id = ap.op == FMP_RUN ? static_cast<unsigned>(ap.b)
                          : ap.op == FMP_BIND_VCPU ? static_cast<unsigned>(ap.a) : 0u;
        if ((ap.op == FMP_RUN || ap.op == FMP_BIND_VCPU) &&
            (!id || fmp_owner(id) != ap.id || (ap.op == FMP_RUN ? ap.b : ap.a) != id))
            return false;
        syle_hmp_guest_view view{};
        if (!mp_ops.describe(id, ap.session.backend.current, ap.op == FMP_RUN && ap.a != 1, &view))
            return false;
        const auto rsp = host_ap_stack_top(ap.cpu);
        switch (ap.op) {
            case FMP_BIND_VCPU:
                if (!view.l1_page || view.l1_page != ap.b || !view.native || !view.ops || !mp_ops.program_reset)
                    return false;
                if (syle_vmx_backend_owns_vmcs_page(view.l1_page))
                    return ap.session.backend.current == view.l1_page &&
                           lvn_bind_ap(view.native, view.ops) &&
                           mp_ops.program_reset(&ap.session.host, rsp, view.reset_rip);
                return ap.session.ops.vmclear(ap.session.ops.context, view.l1_page) &&
                       lvb_switch_current(&ap.session.backend, ap.session.backend.current, view.l1_page) &&
                       lvn_bind_ap(view.native, view.ops) &&
                       mp_ops.program_reset(&ap.session.host, rsp, view.reset_rip);
            case FMP_OPEN:
                return view.memory && lvb_is_owner(&ap.session.backend) &&
                       mp_ops.rebind_vmcs && mp_ops.rebind_vmcs(&ap.session.host, view.memory, rsp, view.reset_rip);
            case FMP_RESET:
                return mp_ops.program_reset && mp_ops.program_reset(&ap.session.host, rsp, view.reset_rip);
            case FMP_RUN:
                return run_guest(ap, view);
            default:
                return false;
        }
    }
}

static bool fmp_dispatch(struct fmp_cpu *ap) {
    switch (ap->op) {
#ifdef SYLE_NESTED_VMX
        case FMP_READ_BATCH:
        case FMP_WRITE_BATCH: {
            struct nested_vmcs_batch *batch = reinterpret_cast<nested_vmcs_batch *>(static_cast<uintptr_t>(ap->a));
            if (batch->count > LVP_MAX_FIELDS)
                return false;
            for (unsigned i = 0; i < batch->count; i++) {
                uint32_t f = batch->entry[i].field;
                if (ap->op == FMP_WRITE_BATCH
                        ? !ap->session.ops.vmwrite(ap->session.ops.context, f, batch->entry[i].value)
                        : !lvb_read(&ap->session.backend, f, &batch->entry[i].value))
                    return false;
            }
            return true;
        }
#endif
        case FMP_ACQUIRE:
            return fmp_acquire_ap(ap);
        case FMP_CLOSE:
            return fmp_close_ap(ap);
        case FMP_RELEASE_VMCS:
            return fmp_release_primary(ap);
        case FMP_READ:
            return lvb_read(&ap->session.backend, ap->a, &ap->value);
        case FMP_WRITE:
            return ap->session.ops.vmwrite(ap->session.ops.context, ap->a, ap->b);
        case FMP_SWITCH:
            return lvb_switch_current(&ap->session.backend, ap->a, ap->b);
        case FMP_CLEAR:
            return ap->session.ops.vmclear(ap->session.ops.context, ap->a);
        case FMP_SHOOTDOWN:
            if (!lvb_is_owner(&ap->session.backend))
                return false;
            /* fall through */
        case FMP_INVEPT:
            return ap->session.ops.invept(ap->session.ops.context, ap->a);
        case FMP_TSC:
            ap->value = fmp_tsc();
            return true;
        case FMP_CALLBACK: {
            const bool res = ap->cb_fn && ap->cb_fn(ap->cb_ctx);
            __atomic_store_n(&ap->cb_retired_token, ap->cb_token, __ATOMIC_RELEASE);
            return res;
        }
        case FMP_OPEN:
        case FMP_BIND_VCPU:
        case FMP_RESET:
        case FMP_RUN:
            return guest_command(*ap);
    }
    return false;
}

static void fmp_interrupt(void *context) {
    auto *ap = static_cast<fmp_cpu *>(context);
    fmp_lapic_eoi();
    ap->host_ipis++;
}

static __attribute__((noreturn)) void fmp_ap(void *context) {
    auto *ap = static_cast<fmp_cpu *>(context);
    host_ap_set_ipi(fmp_interrupt, ap);
    host_ap_publish_online(ap->cpu);
    uint64_t last = 0;
    for (;;) {
        uint64_t request = __atomic_load_n(&ap->request, __ATOMIC_ACQUIRE);
        if (request == last) {
            if (ap->session.host.cpu.active)
                __asm__ volatile("pause");
            else
                __asm__ volatile("sti;hlt;cli" ::: "memory");
            continue;
        }
        /* Consume the hardware IPI before acknowledging its command. All
         * other AP root and VM-entry paths keep host interrupts disabled. */
        if (ap->waking || ap->op == FMP_SHOOTDOWN) {
            while (ap->host_ipis == ap->previous_ipis)
                __asm__ volatile("sti;hlt;cli" ::: "memory");
            if (ap->host_ipis != ap->previous_ipis + 1)
                break;
        }
        ap->ok = fmp_dispatch(ap);
        last = request;
        __atomic_store_n(&ap->done, last, __ATOMIC_RELEASE);
    }
    for (;;)
        __asm__ volatile("cli;hlt");
}

bool fmp_faulted(struct fmp_cpu *ap) {
    struct host_ap_fault fault;
    if (!host_ap_read_fault(ap->cpu, &fault))
        return false;
    log_text("FMG.HOST_AP_FAULT vector=");
    log_hex(fault.vector);
    log_text(" error=");
    log_hex(fault.error);
    log_text(" rip=");
    log_hex(fault.rip);
    log_text(" operation=");
    log_hex(ap->op);
    log_text("\n");
    return true;
}

bool syle_host_mp_start(const syle_boot_info *boot, const syle_host_mp_ops *ops) {
    if (!boot || !ops || !ops->memory ||
        (ops->describe ? (!ops->run_guest || !ops->program_reset || !ops->rebind_vmcs) : !ops->vm_command) ||
        !ops->fatal || host_pool.count)
        return false;
    mp_ops = *ops;
    if (mp_ops.boot_mark)
        mp_ops.boot_mark("host_cpu_start");
    uint32_t a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
    if (!(c & (1u << 5)) || !(d & (1u << 9)))
        return false;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000000), "c"(0));
    if (a < 0x80000001)
        return false;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000001), "c"(0));
    if ((d & 0x20100000) != 0x20100000)
        return false;
    struct host_cpu_topology top;
    enum host_topology_result topology = host_smp_discover(boot, &top);
    if (topology == HOST_TOPOLOGY_APIC_MODE) {
        fmp_fail_reason = "HOST AP FAIL: APIC_MODE";
        log_text("FMG.HOST_APIC_MODE apic_base=");
        log_hex(host_apic_base());
        log_text("\n");
        return false;
    }
    if (topology != HOST_TOPOLOGY_OK) {
        fmp_fail_reason = "HOST AP FAIL: ACPI_MADT_TOPOLOGY";
        log_text("FMG.HOST_APIC_TOPOLOGY_UNAVAILABLE\n");
        return false;
    }
    host_pool.apic.x2apic = top.x2apic;
    host_pool.bsp_id = top.bsp_id;
    host_pool.apic.registers = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(top.lapic_base));
    host_pool.count = top.enabled_count > 1 + HOST_AP_LIMIT ? 1 + HOST_AP_LIMIT : top.enabled_count;
    if (boot->host_cpus && boot->host_cpus < host_pool.count)
        host_pool.count = boot->host_cpus;
    log_text("FMG.HOST_CPU_COUNT available=");
    log_hex(top.enabled_count);
    log_text(" requested=");
    log_hex(boot->host_cpus);
    log_text(" selected=");
    log_hex(host_pool.count);
    log_text("\n");
    if (host_pool.count == 1) {
        if (!host_pool.apic.x2apic)
            host_pool.apic.registers = static_cast<volatile uint32_t *>(paging_map_mmio(top.lapic_base, 4096));
        return host_pool.apic.x2apic || host_pool.apic.registers;
    }
    if (!host_smp_trampoline_owned(boot)) {
        fmp_fail_reason = "HOST AP FAIL: TRAMPOLINE_RANGE";
        log_text("FMG.HOST_TRAMPOLINE_UNAVAILABLE base=");
        log_hex(boot->ap_trampoline.base);
        log_text("\n");
        return false;
    }
    void *contexts[HOST_AP_LIMIT];
    struct host_ap *handles[HOST_AP_LIMIT];
    for (unsigned id = 1; id < FMP_HOST_CPUS; id++) {
        struct fmp_cpu *ap = &host_pool.aps[id - 1];
        ap->id = id;
        ap->ap_id = top.ap_ids[id - 1];
        contexts[id - 1] = ap;
    }
    if (!host_ap_prepare(boot, &top, fmp_ap, contexts, FMP_HOST_CPUS - 1, handles) ||
        fmp_lapic_id() != host_pool.bsp_id) {
        fmp_fail_reason = "HOST AP FAIL: TRAMPOLINE_SETUP";
        log_text("FMG.HOST_TRAMPOLINE_SETUP_FAILED\n");
        return false;
    }
    for (unsigned id = 1; id < FMP_HOST_CPUS; id++)
        host_pool.aps[id - 1].cpu = handles[id - 1];
    log_text("[1/6] SMP: Starting host AP cores...\n");
    for (unsigned id = 1; id < FMP_HOST_CPUS; id++) {
        struct fmp_cpu *ap = &host_pool.aps[id - 1];
        enum host_ap_start_result started = host_ap_start(ap->cpu, &host_pool.apic);
        if (started == HOST_AP_START_SEND || started == HOST_AP_START_INVALID) {
            fmp_fail_reason = "HOST AP FAIL: INIT_SIPI_SEND";
            log_text("FMG.HOST_START_IPI_FAILED ap=");
            log_hex(ap->ap_id);
            log_text("\n");
            return false;
        }
        if (started != HOST_AP_STARTED) {
            (void)fmp_faulted(ap);
            fmp_fail_reason = "HOST AP FAIL: AP_NOT_ONLINE";
            log_text("FMG.HOST_AP_NOT_ONLINE ap=");
            log_hex(ap->ap_id);
            log_text("\n");
            return false;
        }
        log_text("FMG.HOST_CPUS bsp=");
        log_hex(host_pool.bsp_id);
        log_text(" ap=");
        log_hex(ap->ap_id);
        log_text(" l1_cpu=");
        log_hex(id);
        log_text("\n");
    }
    if (mp_ops.boot_mark)
        mp_ops.boot_mark("host_cpus_online");
    log_text("[1/6] SMP: All host cores online\n");
    return true;
}

bool fmp_idle(const struct fmp_cpu *ap) {
    return __atomic_load_n(&ap->done, __ATOMIC_ACQUIRE) == ap->request;
}

/* BSP is the only producer. Every in-flight command must acknowledge before
 * the coordinator updates shared devices, guest RAM, or EPT. */
void fmp_submit(struct fmp_cpu *ap, enum fmp_operation op, uint64_t a, uint64_t b) {
    if (!fmp_idle(ap) || ap->request == UINT64_MAX || fmp_faulted(ap))
        mp_ops.fatal();
    ap->op = op;
    ap->a = a;
    ap->b = b;
    ap->waking = !ap->session.host.cpu.active;
    bool interrupt = ap->waking || op == FMP_SHOOTDOWN;
    if (interrupt)
        ap->previous_ipis = ap->host_ipis;
    __atomic_store_n(&ap->request, ap->request + 1, __ATOMIC_RELEASE);
    if (interrupt && !fmp_send_ipi(ap->ap_id, 0x40))
        mp_ops.fatal();
}

bool fmp_wait(struct fmp_cpu *ap) {
    const bool measure = syle_mach_active_profile()->win_guest_policy;
    const uint64_t start = measure ? fmp_tsc() : 0;
    for (uint64_t spin = 0; spin < UINT64_C(100000000); ++spin) {
        if (fmp_idle(ap)) {
            if (measure)
                mp_wait[ap->op].ticks += fmp_tsc() - start;
            return ap->ok;
        }
        if (fmp_faulted(ap)) {
            mp_ops.fatal();
            return false;
        }
        __asm__ volatile("pause");
    }
    log_text("FMG.HOST_AP_TIMEOUT resources_retained cpu=");
    log_hex(ap->id);
    log_text("\n");
    mp_ops.fatal();
    return false;
}

bool fmp_call(unsigned id, enum fmp_operation op, uint64_t a, uint64_t b) {
    if (!id || id >= FMP_HOST_CPUS)
        return false;
    struct fmp_cpu *ap = &host_pool.aps[id - 1];
    fmp_submit(ap, op, a, b);
    return fmp_wait(ap);
}

/* Bound cross-core timestamp skew by the shortest measured round trip. */
void fmp_calibrate_tsc(unsigned id) {
    auto &ap = host_pool.aps[id - 1];
    ap.tsc_uncertainty = UINT64_MAX;
    for (unsigned i = 0; i < 16; ++i) {
        const uint64_t before = fmp_tsc();
        if (!fmp_call(id, FMP_TSC, 0, 0)) {
            mp_ops.fatal();
            return;
        }
        const uint64_t sample = ap.value;
        const uint64_t after = fmp_tsc();
        if (before <= sample && sample <= after && after - before < ap.tsc_uncertainty)
            ap.tsc_uncertainty = after - before;
    }
}

void fmp_report(void) {
    const unsigned count = FMP_HOST_CPUS;
    for (unsigned id = 1; id < count; ++id) {
        auto &ap = host_pool.aps[id - 1];
        // Snapshot and reset this lane before emitting the row.
        const uint64_t entries = ap.entries, l1 = ap.l1_pairs, l2 = ap.nested_pairs,
                       overlap = ap.overlap_ticks, uncertainty = ap.tsc_uncertainty, acks = ap.shootdowns,
                       ipis = ap.host_ipis, nested_flushes = ap.nested_flushes,
                       active = ap.session.host.cpu.active, vmxon = ap.session.host.cpu.page,
                       vmcs = ap.session.host.vmcs.page, cross_ipis = host_pool.cross_ipis,
                       bsp_flushes = host_pool.bsp_flushes, all_l1 = host_pool.all_l1_overlaps,
                       all_l2 = host_pool.all_nested_overlaps;
        ap.entries = ap.l1_pairs = ap.nested_pairs = ap.overlap_ticks = ap.shootdowns = ap.nested_flushes = 0;
        log_text("FMG.HOST_PARALLEL ap_entries="); log_hex(entries); log_text(" l1_cpu="); log_hex(id);
        log_text(" l1_overlap_pairs="); log_hex(l1); log_text(" l2_overlap_pairs="); log_hex(l2);
        log_text(" l2_overlap_tsc="); log_hex(overlap); log_text(" host_tsc_uncertainty="); log_hex(uncertainty);
        log_text(" cross_ipis="); log_hex(cross_ipis); log_text(" shared_ept_ack="); log_hex(acks);
        log_text(" host_ipi_ack="); log_hex(ipis); log_text(" bsp_l2_invept="); log_hex(bsp_flushes);
        log_text(" ap_l2_invept="); log_hex(nested_flushes); log_text(" all_l1_overlap_groups="); log_hex(all_l1);
        log_text(" all_l2_overlap_groups="); log_hex(all_l2); log_text(" ap_vmx_active="); log_hex(active);
        log_text(" ap_vmxon="); log_hex(vmxon); log_text(" ap_vmcs="); log_hex(vmcs); log_text("\n");
    }
    host_pool.cross_ipis = host_pool.bsp_flushes = host_pool.all_l1_overlaps = host_pool.all_nested_overlaps = 0;
}

bool fmp_quiescent(void) {
    if (host_pool.selected || !FMP_HOST_CPUS || fmp_lapic_id() != host_pool.bsp_id)
        return false;
    for (unsigned id = 1; id < FMP_HOST_CPUS; ++id) {
        auto &ap = host_pool.aps[id - 1];
        if (!fmp_idle(&ap) || !host_ap_online(ap.cpu) || fmp_faulted(&ap))
            return false;
    }
    return true;
}

static bool lane_ready(unsigned lane, bool write) noexcept {
    if (!host_pool.count || lane >= host_pool.count)
        return false;
    if (!lane)
        return bsp_lane_ready(write);
    const auto &s = host_pool.aps[lane - 1].session;
    return s.host.cpu.active && s.backend.bound;
}

bool fmp_read_lane(uint32_t field, uint64_t *value, const uint64_t *cached) {
    if (!value || !host_pool.count)
        return false;
    unsigned owner = fmp_owner(host_pool.selected);
    if (!lane_ready(owner, false))
        return false;
    if (!owner)
        return lvb_read(&host_pool.bsp.backend, field, value);
    if (cached) {
        *value = *cached;
        return true;
    }
    if (!fmp_call(owner, FMP_READ, field, 0))
        return false;
    *value = host_pool.aps[owner - 1].value;
    return true;
}

bool fmp_write_lane(uint32_t field, uint64_t value, uint64_t *cached) {
    if (!host_pool.count)
        return false;
    unsigned owner = fmp_owner(host_pool.selected);
    if (!lane_ready(owner, true))
        return false;
    if (!owner)
        return host_pool.bsp.ops.vmwrite(host_pool.bsp.ops.context, field, value);
#if defined(SYLE_RUNTIME_SMP) && defined(SYLE_HOST_PARALLEL)
    if (host_pool.stage_entry) {
        struct fmp_cpu *ap = &host_pool.aps[owner - 1];
        unsigned i = ap->entry_write_count;
        if (i == sizeof ap->entry_writes / sizeof ap->entry_writes[0])
            return false;
        ap->entry_writes[i].field = field;
        ap->entry_writes[i].value = value;
        ap->entry_write_count++;
    } else
#endif
        if (!fmp_call(owner, FMP_WRITE, field, value))
        return false;
    if (cached)
        *cached = value;
    return true;
}

static bool fmp_hp_ap_idle(void *c, unsigned i) {
    (void)c;
    return fmp_idle(&host_pool.aps[i]);
}

static bool fmp_hp_ap_active(void *c, unsigned i) {
    (void)c;
    return host_pool.aps[i].session.host.cpu.active;
}

static bool fmp_hp_bsp_invept(void *c, uint64_t root) {
    (void)c;
    return host_pool.bsp.ops.invept(host_pool.bsp.ops.context, root);
}

static void fmp_hp_submit_shootdown(void *c, unsigned i, uint64_t root) {
    (void)c;
    fmp_submit(&host_pool.aps[i], FMP_SHOOTDOWN, root, 0);
}

static bool fmp_hp_wait_ap(void *c, unsigned i) {
    (void)c;
    return fmp_wait(&host_pool.aps[i]);
}

static void fmp_hp_shootdown_ack(void *c, unsigned i) {
    (void)c;
    host_pool.aps[i].shootdowns++;
}

bool fmp_invalidate_root(uint64_t root) {
    const struct syle_hp_invept_ops ops = {0,
                                           fmp_hp_ap_idle,
                                           fmp_hp_ap_active,
                                           fmp_hp_bsp_invept,
                                           fmp_hp_submit_shootdown,
                                           fmp_hp_wait_ap,
                                           fmp_hp_shootdown_ack};
    return FMP_HOST_CPUS && syle_hp_shared_invept(FMP_HOST_CPUS - 1, host_pool.bsp.host.cpu.active, root, &ops);
}

uint64_t fmp_wait_ticks(void) {
    uint64_t ticks = 0;
    for (const auto &entry : mp_wait)
        ticks += entry.ticks;
    return ticks;
}

uint64_t fmp_overlap(const struct lvn_context *local, const struct lvn_context *remote, uint64_t uncertainty) {
    return syle_hp_overlap_ticks(local->entry_tsc, local->exit_tsc, remote->entry_tsc, remote->exit_tsc, uncertainty);
}

void fmp_reset_wait(void) {
    for (auto &entry : mp_wait)
        entry = {};
}

bool fmp_switch_lane(unsigned id, uint64_t from, uint64_t to, bool nested) {
    if (!FMP_HOST_CPUS)
        return false;
    const unsigned owner = fmp_owner(id);
    if (nested)
        return owner ? fmp_call(owner, FMP_SWITCH, from, to) : lvb_switch_current(&host_pool.bsp.backend, from, to);
    if (host_pool.selected) {
        if (to != host_pool.bsp.host.vmcs.page)
            return false;
        if (owner) {
            if (host_pool.aps[owner - 1].session.backend.current != from || host_pool.bsp.backend.current != to)
                return false;
        } else if (!lvb_switch_current(&host_pool.bsp.backend, from, to))
            return false;
        host_pool.selected = 0;
        return true;
    }
    if (from != host_pool.bsp.host.vmcs.page || host_pool.bsp.backend.current != from)
        return false;
    if (owner) {
        const uint64_t current = host_pool.aps[owner - 1].session.backend.current;
        if (current != to && !fmp_call(owner, FMP_SWITCH, current, to))
            return false;
    } else if (!lvb_switch_current(&host_pool.bsp.backend, from, to))
        return false;
    host_pool.selected = id;
    return true;
}
#endif

namespace {
    bool host_quiet() noexcept {
#ifdef SYLE_HOST_PARALLEL
        return fmp_quiescent();
#else
        return !paging_ap_start_attempted();
#endif
    }

    bool control_intact(bool dirty) noexcept {
        uint64_t a, b, c;
        __asm__ volatile("mov %%cr0,%0" : "=r"(a));
        __asm__ volatile("mov %%cr3,%0" : "=r"(b));
        __asm__ volatile("mov %%cr4,%0" : "=r"(c));
        return syle_hv_host_pool_control_intact(dirty, a, b, c);
    }

    bool enable(lvn_context &native) noexcept {
        uint64_t f, lo, hi, v, c0, c4;
        __asm__ volatile("pushfq;pop %0" : "=r"(f));
        /* Normalize UEFI-inherited BSP CR0/CR4 before capturing host_pool.bsp.control.cr0/host_pool.bsp.control.cr4
         * so bare-metal firmware settings (CR0.NE=0, CR4.OSXSAVE/PKE/CET=1) match VMX host rules. */
        __asm__ volatile("mov %%cr0,%0" : "=r"(c0));
        __asm__ volatile("mov %%cr4,%0" : "=r"(c4));
        c0 = (c0 & ~UINT64_C(0xc)) | UINT64_C(0x20);
        c4 = (c4 & ~((UINT64_C(1) << 18) | (UINT64_C(1) << 22) | (UINT64_C(1) << 23))) | UINT64_C(0x600);
        __asm__ volatile("mov %0,%%cr0;mov %1,%%cr4" ::"r"(c0), "r"(c4) : "memory");
        __asm__ volatile("mov %%cr0,%0" : "=r"(host_pool.bsp.control.cr0));
        __asm__ volatile("mov %%cr3,%0" : "=r"(host_pool.bsp.control.cr3));
        __asm__ volatile("mov %%cr4,%0" : "=r"(host_pool.bsp.control.cr4));
        if ((f & 0x600) || (host_pool.bsp.control.cr4 & 0x2000) || !host_quiet())
            return false;
        if (!lvn_read_msr(&native, 0x3a, &v) || (v & 5) != 5 || !lvn_read_msr(&native, 0x488, &lo) ||
            !lvn_read_msr(&native, 0x489, &hi))
            return false;
        v = host_pool.bsp.control.cr4 | 0x2000;
        if ((v & lo) != lo || (v & ~hi))
            return false;
        __asm__ volatile("mov %0,%%cr4" ::"r"(v) : "memory");
        host_pool.bsp.control.vmxe_changed = true;
        return true;
    }

    bool close_bsp_cpu(bool dirty) noexcept {
        if (host_pool.bsp.backend.bound && !lvb_is_owner(&host_pool.bsp.backend))
            return false;
        if (host_pool.bsp.control.vmxe_changed && !control_intact(dirty))
            return false;
        if (!close_vmx_pcpu(0u, host_pool.bsp))
            return false;
        if (host_pool.bsp.control.vmxe_changed) {
            uint64_t restored;
            __asm__ volatile("mov %1,%%cr4;mov %%cr4,%0" : "=r"(restored) : "r"(host_pool.bsp.control.cr4) : "memory");
            if (restored != host_pool.bsp.control.cr4)
                return false;
            host_pool.bsp.control.vmxe_changed = false;
        }
        return firmware_cpu_reset_closed(&host_pool.bsp);
    }

    struct cpu_scope {
            host_context saved;
            const sg_memory_ops &memory;
            lvn_context &native;
            bool dirty;
            void (*fatal)();
    };

    void enter(void *raw) {
        auto &c = *static_cast<cpu_scope *>(raw);
        if (!host_context_enter(&c.saved))
            c.fatal();
#ifdef SYLE_HOST_PARALLEL
        if (!host_quiet())
            c.fatal();
#endif
    }

    void leave(void *raw) {
        auto &c = *static_cast<cpu_scope *>(raw);
        if (!host_context_leave(&c.saved))
            c.fatal();
    }

    uint64_t allocated(void *) {
        return pmm_get_stats().allocated_pages;
    }

    bool reset_bsp(void *) {
        return firmware_cpu_reset_closed(&host_pool.bsp);
    }

    bool open_bsp(void *raw) {
        auto &c = *static_cast<cpu_scope *>(raw);
#ifdef SYLE_HOST_PARALLEL
        if (!host_pool.count || !lvb_bind_owned(&host_pool.bsp.backend, &c.memory, &host_pool.bsp.ops, false) ||
            !lvb_is_owner(&host_pool.bsp.backend) || host_pool.bsp.backend.apic_id != host_pool.bsp_id)
            return false;
#else
        if (!lvb_bind(&host_pool.bsp.backend, &c.memory, &host_pool.bsp.ops))
            return false;
#endif
        return enable(c.native) && open_vmx_pcpu(0u, host_pool.bsp);
    }
#ifdef SYLE_HOST_PARALLEL
    bool acquire_ap(void *, unsigned id) {
        return fmp_call(id, FMP_ACQUIRE, 0, 0);
    }

    bool ap_needs_close(void *, unsigned id) {
        const auto &s = host_pool.aps[id - 1].session;
        return s.backend.bound || s.control.vmxe_changed;
    }

    bool close_ap(void *, unsigned id) {
        return fmp_call(id, FMP_CLOSE, 0, 0);
    }
#endif
    bool close_bsp(void *raw) {
        return close_bsp_cpu(static_cast<cpu_scope *>(raw)->dirty);
    }
}  // namespace

int syle::hv_runtime::host_cpus(bool acquire, const sg_memory_ops &memory, lvn_context &native, bool dirty,
                                void (*fatal)()) noexcept {
    cpu_scope c{{}, memory, native, dirty, fatal};
    const syle_host_pool_ops ops{
        .ctx = &c,
        .enter = enter,
        .leave = leave,
        .allocated_pages = allocated,
        .reset_bsp_closed = reset_bsp,
        .bind_and_open_bsp = open_bsp,
#ifdef SYLE_HOST_PARALLEL
        .acquire_ap = acquire_ap,
        .ap_needs_close = ap_needs_close,
        .close_ap = close_ap,
#else
        .acquire_ap = nullptr,
        .ap_needs_close = nullptr,
        .close_ap = nullptr,
#endif
        .close_bsp = close_bsp,
    };
#ifdef SYLE_HOST_PARALLEL
    const unsigned count = host_pool.count;
#else
    constexpr unsigned count = 1;
#endif
    return acquire ? syle_host_pool_acquire_cpus(&host_pool.resources, &ops, count)
                   : syle_host_pool_release_cpus(&host_pool.resources, &ops, count);
}

#ifdef SYLE_HOST_PARALLEL
static uint64_t *selected_exit_cache(unsigned owner, uint32_t field) {
    syle_hmp_guest_view v{};
    const auto current = host_pool.aps[owner - 1].session.backend.current;
    if (!mp_ops.describe || !mp_ops.describe(host_pool.selected, current, false, &v) ||
        !v.cached_fields || !v.cached_count)
        return nullptr;
    return syle_hmp_cached_field(v.l1_page, current, v.cached_fields, *v.cached_count, field);
}
#endif

#ifdef SYLE_HOST_PARALLEL
uint64_t syle::hv_runtime::lane_uncertainty(unsigned lane) noexcept {
    return host_pool.aps[lane - 1].tsc_uncertainty;
}

void syle::hv_runtime::record_lane_overlap(unsigned lane, uint64_t ticks, bool nested) noexcept {
    auto &ap = host_pool.aps[lane - 1];
    if (nested) {
        ++ap.nested_pairs;
        ap.overlap_ticks += ticks;
    } else {
        ++ap.l1_pairs;
    }
}

void syle::hv_runtime::record_group_overlap(bool nested) noexcept {
    ++(nested ? host_pool.all_nested_overlaps : host_pool.all_l1_overlaps);
}
#endif

bool syle::hv_runtime::invalidate_root(uint64_t root) noexcept {
#ifdef SYLE_HOST_PARALLEL
    return fmp_invalidate_root(root);
#else
    return !host_pool.bsp.host.cpu.active || host_pool.bsp.ops.invept(host_pool.bsp.ops.context, root);
#endif
}

/* Lane access admission contract:
 * - This boundary enforces physical lane readiness (active VMXON, bound backend,
 *   installed vmwrite for writes, and valid host_pool.count/lane index), rejecting
 *   uninitialized, closed, or out-of-range lanes with false.
 * - During VMM DRAINING teardown before host_cpus(false) closes physical lanes,
 *   authorized stop-path VMCS snapshot reads (umach/firmware_machine) remain valid
 *   while the physical lane is active; upper vmm/umach state admission blocks
 *   ordinary guest execution and mutating writes once draining begins. */
bool syle::hv_runtime::read_lane(unsigned lane, uint32_t field, uint64_t &value) noexcept {
#ifdef SYLE_HOST_PARALLEL
    return lane_ready(lane, false) && lane == fmp_owner(host_pool.selected) &&
           fmp_read_lane(field, &value, lane ? selected_exit_cache(lane, field) : nullptr);
#else
    return !lane && bsp_lane_ready(false) && lvb_read(&host_pool.bsp.backend, field, &value);
#endif
}

bool syle::hv_runtime::write_lane(unsigned lane, uint32_t field, uint64_t value) noexcept {
#ifdef SYLE_HOST_PARALLEL
    return lane_ready(lane, true) && lane == fmp_owner(host_pool.selected) &&
           fmp_write_lane(field, value, lane ? selected_exit_cache(lane, field) : nullptr);
#else
    return !lane && bsp_lane_ready(true) && host_pool.bsp.ops.vmwrite(host_pool.bsp.ops.context, field, value);
#endif
}

extern "C" bool syle_hv_read_lane(uint32_t lane, uint32_t field, uint64_t *out) {
    return out && syle::hv_runtime::read_lane(lane, field, *out);
}

extern "C" bool syle_hv_write_lane(uint32_t lane, uint32_t field, uint64_t value) {
    return syle::hv_runtime::write_lane(lane, field, value);
}

namespace {
    constexpr uint32_t exit_fields[] = {
        0x4402, 0x6400, 0x681e, 0x440c, 0x4408, 0x4016, 0x6820, 0x4824, 0x6822, 0x681a,
        0x2400, 0x640a, 0x681c, 0x680c, 0x6806, 0x680a, 0x6800, 0x6802, 0x6804, 0x2806,
        0x6808, 0x4816, 0x0802, 0x401e, 0x4002, 0x201a,
    };
    static_assert(sizeof exit_fields / sizeof *exit_fields == SYLE_HMP_EXIT_FIELDS);

    unsigned exit_field_count(uint64_t reason) noexcept {
        switch (reason) {
            case 14: case 29: case 30: case 31: case 32: case 40: case 48:
                return SYLE_HMP_EXIT_FIELDS;
            default:
                return 10;
        }
    }
}

bool syle_hmp_capture_exit(uint64_t page, uint64_t current, bool entered, void *ctx,
                           bool (*read)(void *, uint32_t, uint64_t *), uint64_t *reason, uint64_t *fields,
                           unsigned *cached) {
    if (!cached)
        return false;
    *cached = 0;
    if (!reason || !fields || !read)
        return false;
    *reason = UINT64_MAX;
    if (!entered)
        return true;
    if (!read(ctx, exit_fields[0], reason))
        return false;
    fields[0] = *reason;
    if (!page || page != current)
        return true;  // VMCS02: its snapshot is not a VMCS01 cache.
    const auto count = exit_field_count(*reason);
    for (unsigned i = 1; i < count; ++i)
        if (!read(ctx, exit_fields[i], &fields[i]))
            return false;
    *cached = count;
    return true;
}

uint64_t *syle_hmp_cached_field(uint64_t page, uint64_t current, uint64_t *fields, unsigned cached, uint32_t field) {
    if (!fields || !page || page != current || cached > SYLE_HMP_EXIT_FIELDS)
        return nullptr;
    for (unsigned i = 0; i < cached; ++i)
        if (exit_fields[i] == field)
            return &fields[i];
    return nullptr;
}

bool syle::hv_runtime::run_group(syle_hmp_job *jobs, unsigned count, const syle_hmp_group_ops &ops) noexcept {
    if (!jobs || !count || count > SYLE_HMP_MAX_LANES || !ops.submit || !ops.local || !ops.join)
        return false;
    // Preflight uniqueness before exposing any vCPU bank to multiple owners.
    for (unsigned i = 0; i < count; ++i) {
        if (!jobs[i].active)
            continue;
        for (unsigned j = 0; j < i; ++j)
            if (jobs[j].active && jobs[j].vcpu == jobs[i].vcpu)
                return false;
        jobs[i].valid_exit = false;
        jobs[i].result = LVS_BAD_STATE;
    }
    for (unsigned i = 1; i < count; ++i)
        if (jobs[i].active)
            ops.submit(ops.ctx, i, jobs[i].vcpu, jobs[i].tag);

    bool ok = !jobs[0].active || ops.local(ops.ctx, jobs[0].vcpu, &jobs[0].result, &jobs[0].valid_exit);
    for (unsigned i = 1; i < count; ++i)
        if (jobs[i].active && !ops.join(ops.ctx, i, &jobs[i].result, &jobs[i].valid_exit))
            ok = false;

    const bool safe = !ops.safe || ops.safe(ops.ctx);
    return ok && safe;
}

bool syle_hmp_run_group(syle_hmp_job *jobs, unsigned count, const syle_hmp_group_ops *ops) {
    return ops && syle::hv_runtime::run_group(jobs, count, *ops);
}

#ifdef SYLE_HOST_PARALLEL
bool syle_hmp_owner_switch(unsigned owner, uint64_t from, uint64_t to) {
    return owner ? fmp_call(owner, FMP_SWITCH, from, to)
                 : lvb_switch_current(&host_pool.bsp.backend, from, to);
}

bool syle_hmp_owner_write(unsigned owner, uint32_t field, uint64_t value) {
    return owner ? fmp_call(owner, FMP_WRITE, field, value)
                 : host_pool.bsp.ops.vmwrite(host_pool.bsp.ops.context, field, value);
}

bool syle_hmp_owner_invept(unsigned owner, uint64_t eptp) {
    if (owner) {
        if (!fmp_call(owner, FMP_INVEPT, eptp, 0))
            return false;
        ++host_pool.aps[owner - 1].nested_flushes;
    } else {
        if (!host_pool.bsp.ops.invept(host_pool.bsp.ops.context, eptp))
            return false;
        ++host_pool.bsp_flushes;
    }
    return true;
}

bool syle_hmp_open_lanes(unsigned guest_cpus, void (*log)(const char *), void (*number)(uint64_t)) {
    if (!FMP_HOST_CPUS || FMP_HOST_CPUS > HOST_AP_LIMIT + 1u)
        return false;
    const auto collide = [](const lvh_context &a, const lvh_context &b) {
        return a.cpu.page == b.cpu.page || a.vmcs.page == b.vmcs.page ||
               a.host.tr_base == b.host.tr_base || a.host.idt_base == b.host.idt_base;
    };
    for (unsigned id = 1; id < FMP_HOST_CPUS && id < guest_cpus; ++id) {
        auto &lane = host_pool.aps[id - 1].session.host;
        if (!fmp_call(id, FMP_OPEN, 0, 0)) {
            if (log) log("FMG.HOST_AP_OPEN_FAILED stage=");
            if (number) number(lane.open_stage);
            if (log) log("\n");
            return false;
        }
        if (collide(lane, host_pool.bsp.host)) {
            mp_ops.fatal();
            return false;
        }
        for (unsigned prev = 1; prev < id; ++prev)
            if (collide(lane, host_pool.aps[prev - 1].session.host)) {
                mp_ops.fatal();
                return false;
            }
        fmp_calibrate_tsc(id);
    }
    return true;
}

bool syle_hmp_release_page(unsigned id, uint64_t *page, unsigned *owner) {
    if (!id || !page || !owner || !*page || !mp_ops.memory)
        return false;
    const unsigned cpu = fmp_owner(id);
    if (syle::vmx::backend::owns_vmcs_page(*page)) {
        *page = 0;
        *owner = cpu;
        return true;
    }
    const bool detached = cpu ? fmp_call(cpu, FMP_CLEAR, *page, 0)
                              : host_pool.bsp.ops.vmclear(host_pool.bsp.ops.context, *page);
    if (!detached)
        return false;
    if (!mp_ops.memory->release(mp_ops.memory->context, *page))
        return false;
    *page = 0;
    *owner = cpu;
    return true;
}

void syle_hmp_submit_entry(unsigned owner, unsigned vcpu, unsigned tag) {
    if (!owner || owner >= FMP_HOST_CPUS) {
        mp_ops.fatal();
        return;
    }
    fmp_submit(&host_pool.aps[owner - 1], FMP_RUN, tag, vcpu);
}

bool syle_hmp_wait_entry(unsigned owner, lvs_result *outcome, bool *valid) {
    if (!owner || owner >= FMP_HOST_CPUS || !outcome || !valid)
        return false;
    auto &ap = host_pool.aps[owner - 1];
    if (!fmp_wait(&ap))
        return false;
    *outcome = ap.run;
    *valid = ap.run == LVS_EXIT && !(ap.run_reason >> 16);
    if (ap.run == LVS_EXIT)
        ++ap.entries;
    return true;
}

bool syle_hmp_native_group(syle_hmp_job *jobs, unsigned count, lvs_result (*local)(unsigned), bool (*safe)(void)) {
    if (!jobs || !local || !safe || !count || count > SYLE_HMP_MAX_LANES || !FMP_HOST_CPUS)
        return false;
    for (unsigned i = FMP_HOST_CPUS; i < count; ++i)
        if (jobs[i].active)
            return false;
    struct callback {
        lvs_result (*run)(unsigned);
        bool (*safe)(void);
    } c{local, safe};
    const syle_hmp_group_ops ops{
        .ctx = &c,
        .submit = [](void *, unsigned owner, unsigned id, unsigned tag) { syle_hmp_submit_entry(owner, id, tag); },
        .local = [](void *ctx, unsigned id, lvs_result *result, bool *valid) {
            *result = static_cast<callback *>(ctx)->run(id);
            *valid = false;
            return true;
        },
        .join = [](void *, unsigned owner, lvs_result *result, bool *valid) {
            return syle_hmp_wait_entry(owner, result, valid);
        },
        .safe = [](void *ctx) { return static_cast<callback *>(ctx)->safe(); },
    };
    if (!syle_hmp_run_group(jobs, count, &ops))
        return false;
    uint64_t reason;
    if (jobs[0].active && jobs[0].result == LVS_EXIT && lvb_read(&host_pool.bsp.backend, 0x4402, &reason))
        jobs[0].valid_exit = !(reason >> 16);
    return true;
}

namespace syle::hv_runtime {
    bool vmcs_batch(nested_vmcs_batch *batch, bool write) noexcept {
#ifdef SYLE_NESTED_VMX
        return fmp_call(fmp_owner(host_pool.selected), write ? FMP_WRITE_BATCH : FMP_READ_BATCH,
                        reinterpret_cast<uintptr_t>(batch), 0);
#else
        (void)batch;
        (void)write;
        return false;
#endif
    }

    bool invept(unsigned vcpu_id, uint64_t eptp) noexcept {
        return syle_hmp_owner_invept(fmp_owner(vcpu_id), eptp);
    }

    bool reset_lane(unsigned vcpu_id, uint64_t stack_top, uint64_t fallback_rip) noexcept {
        const unsigned lane = fmp_owner(vcpu_id);
        return lane ? fmp_call(lane, FMP_RESET, 0, 0)
                    : (mp_ops.program_reset && mp_ops.program_reset(&host_pool.bsp.host, stack_top, fallback_rip));
    }

    lvs_result run_remote(lvs_state &state, const lvs_ops &ops,
                          lvs_result (*local_run)(unsigned, lvs_state *, const lvs_ops *),
                          void (*fatal)()) noexcept {
        const unsigned selected = host_pool.selected;
        const unsigned lane = fmp_owner(selected);
        if (!lane)
            return local_run ? local_run(selected, &state, &ops) : LVS_BAD_STATE;
        lvs_result result = LVS_BAD_STATE;
        bool valid = false;
        syle_hmp_submit_entry(lane, selected, 0);
        if (!syle_hmp_wait_entry(lane, &result, &valid) && fatal)
            fatal();
        return result;
    }
}  // namespace syle::hv_runtime

bool syle_hv_vmcs_batch(struct nested_vmcs_batch *batch, bool write) {
    return syle::hv_runtime::vmcs_batch(batch, write);
}

bool syle_hv_invept(unsigned vcpu_id, uint64_t eptp) {
    return syle::hv_runtime::invept(vcpu_id, eptp);
}

bool syle_hv_reset_lane(unsigned vcpu_id, uint64_t stack_top, uint64_t fallback_rip) {
    return syle::hv_runtime::reset_lane(vcpu_id, stack_top, fallback_rip);
}

enum lvs_result syle_hv_run_remote(struct lvs_state *state, const struct lvs_ops *ops,
                                   enum lvs_result (*local_run)(unsigned, struct lvs_state *,
                                                                const struct lvs_ops *),
                                   void (*fatal)(void)) {
    return state && ops ? syle::hv_runtime::run_remote(*state, *ops, local_run, fatal) : LVS_BAD_STATE;
}
#endif

uint32_t syle::hv_runtime::current_pcpu() noexcept {
#ifdef SYLE_HOST_PARALLEL
    if (!FMP_HOST_CPUS || FMP_HOST_CPUS > HOST_AP_LIMIT + 1u)
        return UINT32_MAX;
    const uint32_t apic = fmp_lapic_id();
    if (apic == host_pool.bsp_id)
        return 0u;
    for (unsigned i = 1u; i < FMP_HOST_CPUS; ++i) {
        if (host_pool.aps[i - 1u].ap_id == apic)
            return i;
    }
    return UINT32_MAX;
#else
    return 0u;
#endif
}

uint8_t syle::hv_runtime::call_on_pcpu(uint32_t target_pcpu, bool (*fn)(void *) noexcept, void *fn_ctx,
                                       uint64_t token) noexcept {
    if (!fn)
        return static_cast<uint8_t>(syle::smp_call_status::failed);
    const uint32_t cur = syle::hv_runtime::current_pcpu();
    if (cur == UINT32_MAX)
        return static_cast<uint8_t>(syle::smp_call_status::unsupported);
    if (cur == target_pcpu)
        return static_cast<uint8_t>(fn(fn_ctx) ? syle::smp_call_status::ok : syle::smp_call_status::failed);
#ifdef SYLE_HOST_PARALLEL
    if (target_pcpu == 0u || cur != 0u)
        return static_cast<uint8_t>(syle::smp_call_status::unsupported);
    if (target_pcpu >= FMP_HOST_CPUS)
        return static_cast<uint8_t>(syle::smp_call_status::offline);
    auto &ap = host_pool.aps[target_pcpu - 1u];
    if (fmp_faulted(&ap))
        return static_cast<uint8_t>(syle::smp_call_status::offline);
    if (!fmp_idle(&ap))
        return static_cast<uint8_t>(syle::smp_call_status::busy);
    if (ap.request == UINT64_MAX)
        return static_cast<uint8_t>(syle::smp_call_status::failed);
    ap.op = FMP_CALLBACK;
    ap.a = 0;
    ap.b = 0;
    ap.cb_fn = reinterpret_cast<bool (*)(void *)>(fn);
    ap.cb_ctx = fn_ctx;
    ap.cb_token = token;
    ap.waking = !ap.session.host.cpu.active;
    if (ap.waking)
        ap.previous_ipis = ap.host_ipis;
    __atomic_store_n(&ap.request, ap.request + 1u, __ATOMIC_RELEASE);
    if (ap.waking && !fmp_send_ipi(ap.ap_id, 0x40))
        return static_cast<uint8_t>(syle::smp_call_status::timed_out_unconfirmed);
    for (uint64_t spin = 0; spin < UINT64_C(100000000); ++spin) {
        if (fmp_idle(&ap))
            return static_cast<uint8_t>(ap.ok ? syle::smp_call_status::ok : syle::smp_call_status::failed);
        if (fmp_faulted(&ap))
            return static_cast<uint8_t>(syle::smp_call_status::timed_out_unconfirmed);
        __asm__ volatile("pause");
    }
    return static_cast<uint8_t>(syle::smp_call_status::timed_out_unconfirmed);
#else
    (void)token;
    return static_cast<uint8_t>(syle::smp_call_status::offline);
#endif
}

bool syle::hv_runtime::is_call_retired(uint32_t target_pcpu, uint64_t token) noexcept {
#ifdef SYLE_HOST_PARALLEL
    if (token == 0 || target_pcpu == 0u || target_pcpu >= FMP_HOST_CPUS)
        return false;
    const auto &ap = host_pool.aps[target_pcpu - 1u];
    return fmp_idle(&ap) && __atomic_load_n(&ap.cb_retired_token, __ATOMIC_ACQUIRE) == token;
#else
    (void)target_pcpu;
    (void)token;
    return false;
#endif
}
