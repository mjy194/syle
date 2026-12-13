#include "vmx_session.hpp"
#include "../abi/cpu_abi.h"

extern "C" {
    #include "../../../hv/arch/x86/vmx/host.h"
    #include "../../../hv/arch/x86/vmx/host_state.h"
}

static bool canon(uint64_t v) {
    uint64_t x = v >> 47;
    return x == 0 || x == 0x1ffff;
}

static bool fixed(uint64_t v, uint64_t lo, uint64_t hi) {
    return (v & lo) == lo && !(v & ~hi);
}

static bool rd(struct lvh_context *c, uint32_t n, uint64_t *v) {
    return c->owner.read_msr(c->owner.context, n, v);
}

bool syle::vmx::vmx_session::open_cpu(const lvh_ops *o) noexcept {
    auto *c = &_state;
    if (!c || !o || !o->intel_vmx || o->physical_bits < 32 || o->physical_bits > 52 || !o->capture || !o->read_msr ||
        !o->vmxon || !o->vmclear || !o->vmptrld || !o->vmwrite || !o->invept || !o->vmxoff || !o->memory.allocate ||
        !o->memory.release || !o->memory.map || !o->memory.writeback || c->quarantined || c->ready || c->cpu.active ||
        c->cpu.page || c->vmcs.page)
        return false;
    c->owner = *o;
    c->vmcs = vmx_vmcs_resource{0, 0, true, false};
    if (!vmx_host_read_caps(c) || !vmx_host_capture(c))
        return false;
    c->cpu.page = o->memory.allocate(o->memory.context);
    if (!vmx_region_initialize(c->cpu.page, c->basic, c->caps.physical_bits, &c->owner.memory))
        return false;
    return vmx_cpu_enable(&c->cpu, &c->owner);
}

bool vmx_cpu_enable(struct vmx_cpu_resource *cpu, const struct lvh_ops *ops) {
    if (!cpu || !ops || !ops->vmxon || !cpu->page || cpu->active)
        return false;
    if (!ops->vmxon(ops->context, cpu->page))
        return false;
    cpu->active = true;
    return true;
}

bool vmx_vmcs_select(const struct vmx_cpu_resource *cpu, struct vmx_vmcs_resource *vmcs, const struct lvh_ops *ops) {
    if (!cpu || !cpu->active || !vmcs || !vmcs->page || vmcs->detached || !ops || !ops->vmclear || !ops->vmptrld)
        return false;
    return ops->vmclear(ops->context, vmcs->page) && ops->vmptrld(ops->context, vmcs->page);
}

bool vmx_host_read_caps(struct lvh_context *c) {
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
    p->physical_bits = c->owner.physical_bits;
    p->timer_shift = misc & 31;
    p->want_wbinvd = true;
    return true;
}

bool vmx_host_capture(struct lvh_context *c) {
    struct lvh_host *h = &c->host;
    if (!c->owner.capture(c->owner.context, h))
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

bool vmx_region_initialize(uint64_t page, uint64_t basic, unsigned physical_bits, const struct sg_memory_ops *o) {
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

bool syle::vmx::vmx_session::detach_vmcs() noexcept {
    auto *c = &_state;
    if (!c)
        return false;
    c->ready = false;
    if (c->quarantined || !c->cpu.active)
        return false;
    if (c->vmcs.detached)
        return true;
    if (!c->vmcs.page)
        return false;
    if (!c->owner.vmclear(c->owner.context, c->vmcs.page))
        return false;
    if (!c->owner.invept(c->owner.context, c->vmcs.eptp))
        return false;
    c->vmcs.detached = true;
    return true;
}

bool syle::vmx::vmx_session::release_vmcs() noexcept {
    auto *c = &_state;
    if (!detach_vmcs())
        return false;
    if (!c->vmcs.page)
        return true;
    if (c->vmcs.borrowed) {
        c->vmcs.page = 0;
        c->vmcs.borrowed = false;
        return true;
    }
    struct sg_memory_ops *o = &c->owner.memory;
    if (!o->release || !o->release(o->context, c->vmcs.page))
        return false;
    c->vmcs.page = 0;
    return true;
}

bool syle::vmx::vmx_session::quiesce() noexcept {
    auto *c = &_state;
    if (!c)
        return false;
    c->ready = false;
    if (c->quarantined)
        return false;
    if (c->cpu.active) {
        if (!detach_vmcs())
            return false;
        if (!c->owner.vmxoff(c->owner.context))
            return false;
        c->cpu.active = false;
    }
    return true;
}

bool syle::vmx::vmx_session::close(bool (*barrier)(void *), void *ctx) noexcept {
    auto *c = &_state;
    if (!quiesce())
        return false;
    /* VMXOFF has completed (or VMX was never entered). The trusted caller
     * additionally owns exclusion of entry/async producers. A failed barrier
     * retains pages, but must not cause VMX instructions to be replayed. */
    if (barrier && !barrier(ctx))
        return false;
    bool ok = true;
    struct sg_memory_ops *o = &c->owner.memory;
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

bool lvh_close(struct lvh_context *c) {
    return c && syle::vmx::vmx_session(*c).close();
}

bool lvh_close_with_barrier(struct lvh_context *c, bool (*barrier)(void *), void *ctx) {
    return c && barrier && syle::vmx::vmx_session(*c).close(barrier, ctx);
}

bool vmx_vmcs_program_guest(struct lvh_context *c) {
    const struct lvh_ops *o = &c->owner;
    for (unsigned i = 0; i < c->plan.count; i++)
        if (!o->vmwrite(o->context, c->plan.fields[i].encoding, c->plan.fields[i].value))
            return false;
    return true;
}

bool vmx_host_program_return(struct lvh_context *c, uint64_t rsp, uint64_t rip) {
    const struct lvh_ops *o = &c->owner;
    struct lvh_host *h = &c->host;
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

// C callers use the same implementation and authoritative resource record.
bool lvh_open_cpu(lvh_context *c, const lvh_ops *o) {
    return c && syle::vmx::vmx_session(*c).open_cpu(o);
}

bool lvh_detach_vmcs(lvh_context *c) {
    return c && syle::vmx::vmx_session(*c).detach_vmcs();
}

bool lvh_release_vmcs(lvh_context *c) {
    return c && syle::vmx::vmx_session(*c).release_vmcs();
}

bool lvh_quiesce(lvh_context *c) {
    return c && syle::vmx::vmx_session(*c).quiesce();
}

namespace {
    bool binding_ops(const lvh_ops *o, sg_allocate_role_fn allocate) {
        return o && o->intel_vmx && o->physical_bits >= 32 && o->physical_bits <= 52 && o->capture && o->read_msr &&
               o->vmxon && o->vmclear && o->vmptrld && o->vmwrite && o->invept && o->vmxoff &&
               (allocate || o->memory.allocate) && o->memory.release && o->memory.map && o->memory.writeback;
    }

    bool binding_input(const syle::vmx::vmx_guest_binding &guest, uint64_t rsp, uint64_t rip) {
        return guest.context && guest.owns_page && guest.prepare && rsp && rip && !(rsp & 15) && canon(rsp) &&
               canon(rip);
    }
}  // namespace

bool syle::vmx::vmx_session::allocate_region(const syle::vmx::vmx_guest_binding &guest, uint64_t &page, sg_memory_role role,
                                        sg_allocate_role_fn allocate) noexcept {
    auto &c = _state;
    auto &memory = c.owner.memory;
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

bool syle::vmx::vmx_session::open(const lvh_ops *ops, const syle::vmx::vmx_guest_binding &guest, uint64_t rsp, uint64_t rip,
                             sg_allocate_role_fn allocate) noexcept {
    auto &c = _state;
    c.open_stage = 1;
    if (!binding_ops(ops, allocate) || !binding_input(guest, rsp, rip) || c.quarantined || c.cpu.active || c.ready ||
        c.cpu.page || c.vmcs.page)
        return false;
    c.owner = *ops;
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
    if (!allocate_region(guest, c.cpu.page, SG_MEMORY_VMXON, allocate) ||
        !allocate_region(guest, c.vmcs.page, SG_MEMORY_VMCS, allocate))
        goto fail;
    c.open_stage = 6;
    if (!vmx_cpu_enable(&c.cpu, &c.owner))
        goto fail;
    c.open_stage = 7;
    if (!vmx_vmcs_select(&c.cpu, &c.vmcs, &c.owner))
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
    (void)close();
    return false;
}

bool syle::vmx::vmx_session::refresh_host() noexcept {
    auto &c = _state;
    c.open_stage = 1;
    if (!binding_ops(&c.owner, nullptr) || c.quarantined || !c.cpu.active || !c.cpu.page || c.ready ||
        c.vmcs.page || !c.vmcs.detached)
        return false;
    c.open_stage = 3;
    return vmx_host_capture(&c);
}

bool syle::vmx::vmx_session::rebind(const syle::vmx::vmx_guest_binding &guest, uint64_t rsp, uint64_t rip,
                               sg_allocate_role_fn allocate) noexcept {
    auto &c = _state;
    c.open_stage = 1;
    if (!binding_ops(&c.owner, allocate) || !binding_input(guest, rsp, rip) || c.quarantined || !c.cpu.active ||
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
    if (!allocate_region(guest, c.vmcs.page, SG_MEMORY_VMCS, allocate))
        return false;
    c.vmcs.detached = false;
    c.vmcs.borrowed = false;
    c.open_stage = 7;
    if (!vmx_vmcs_select(&c.cpu, &c.vmcs, &c.owner))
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

bool syle::vmx::vmx_session::rebind_borrowed(const syle::vmx::vmx_guest_binding &guest, uint64_t rsp, uint64_t rip,
                                             uint64_t borrowed_vmcs_pa) noexcept {
    auto &c = _state;
    c.open_stage = 1;
    if (!binding_ops(&c.owner, nullptr) || !binding_input(guest, rsp, rip) || c.quarantined || !c.cpu.active ||
        !c.cpu.page || c.ready || c.vmcs.page || !c.vmcs.detached || !borrowed_vmcs_pa ||
        (borrowed_vmcs_pa & 4095u) != 0)
        return false;
    const uint64_t base = borrowed_vmcs_pa & ~UINT64_C(4095);
    if (base == (c.cpu.page & ~UINT64_C(4095)) || guest.owns_page(guest.context, base) ||
        guest.owns_page(guest.context, c.cpu.page)) {
        c.quarantined = true;
        return false;
    }
    // Caller already bound borrowed_vmcs_pa on this pCPU via hvcpu::bind_pcpu,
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
    // Caller already bound borrowed_vmcs_pa on this pCPU via hvcpu::bind_pcpu;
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

extern "C" bool syle_hv_session_open(struct lvh_context *c, const struct lvh_ops *ops,
                                     const struct syle_hv_guest_binding *guest, uint64_t rsp, uint64_t rip) {
    if (!c || !guest)
        return false;
    const syle::vmx::vmx_guest_binding b{guest->context, guest->eptp, guest->owns_page, guest->prepare};
    return syle::vmx::vmx_session(*c).open(ops, b, rsp, rip);
}

extern "C" bool syle_hv_session_rebind(struct lvh_context *c, const struct syle_hv_guest_binding *guest,
                                       uint64_t rsp, uint64_t rip) {
    if (!c || !guest)
        return false;
    const syle::vmx::vmx_guest_binding b{guest->context, guest->eptp, guest->owns_page, guest->prepare};
    return syle::vmx::vmx_session(*c).rebind(b, rsp, rip);
}

extern "C" bool syle_hv_session_refresh_host(struct lvh_context *c) {
    return c && syle::vmx::vmx_session(*c).refresh_host();
}

extern "C" bool syle_hv_session_rebind_borrowed(struct lvh_context *c, const struct syle_hv_guest_binding *guest,
                                                uint64_t rsp, uint64_t rip, uint64_t borrowed_vmcs_pa) {
    if (!c || !guest)
        return false;
    const syle::vmx::vmx_guest_binding b{guest->context, guest->eptp, guest->owns_page, guest->prepare};
    return syle::vmx::vmx_session(*c).rebind_borrowed(b, rsp, rip, borrowed_vmcs_pa);
}
