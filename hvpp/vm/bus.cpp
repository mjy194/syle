#include "bus_binding.hpp"
#if !defined(SYLE_TEST_VM_MOCK_CTX)
#include "vm.hpp"
#else
extern "C" bool syle_vm_ctx_handle_pio(struct syle_vm_handle, uint32_t, uint64_t, uint64_t, uint32_t, uint8_t, uint32_t, uint64_t *, uint64_t, uint64_t, uint64_t, void *, bool (*)(void *, uint64_t));
#endif
#include "bus_legacy.h"

#include "devices/pio_router.h"
#include "uefi_exits.h"
#include "firmware_dispatch.h"
#include "vcpu/guest_apic.h"
#include "hpet_runtime.h"
#include "devices/legacy_runtime.h"
#include "devices/legacy_adapters.h"
#include "devices/pio_adapters.h"
#include "devices/ps2_runtime.h"
#include "firmware_observe.h"
#include "devices/pci_pt_access.h"
#include "devices/state.h"
#include "../hv/abi/hw_field.h"
extern "C" {
#include "../../hv/arch/x86/vmx/io_instruction.h"
#include "../../hv/firmware_mmio_memory.h"
#include "../../hv/core/firmware_vcpu.h"
}

namespace {

    using syle::vm_detail::bus_binding;
    constexpr uint64_t ioapic_base = 0xfec00000;
    constexpr uint64_t hpet_base = 0xfed00000;
    constexpr uint64_t page_mask = ~UINT64_C(4095);

    constexpr bool port_width(unsigned w) noexcept {
        return w == 1 || w == 2 || w == 4;
    }

}  // namespace

namespace {

    constexpr bool ranges_overlap(uint64_t a_base, uint64_t a_size, uint64_t b_base, uint64_t b_size) noexcept {
        if (!a_size || !b_size)
            return false;
        const uint64_t a_last = a_base + (a_size - 1u);
        const uint64_t b_last = b_base + (b_size - 1u);
        return a_base <= b_last && b_base <= a_last;
    }

    constexpr bool range_contains(uint64_t base, uint64_t size, uint64_t addr, uint64_t width) noexcept {
        if (!size || !width)
            return false;
        const uint64_t last = base + (size - 1u);
        const uint64_t req_last = addr + (width - 1u);
        return addr >= base && req_last <= last;
    }

}  // namespace

namespace syle {

    bool bus::register_pio(uint16_t base, uint32_t size, void *ctx, const dev_ops *ops) noexcept {
        if (!ops || !ops->pio || !size || size > UINT32_C(0x10000) - base)
            return false;
        size_t free_slot = kMaxPioRanges;
        for (size_t i = 0; i < kMaxPioRanges; ++i) {
            if (_pio[i].active) {
                if (ranges_overlap(_pio[i].base, _pio[i].size, base, size))
                    return false;
            } else if (free_slot == kMaxPioRanges) {
                free_slot = i;
            }
        }
        if (free_slot == kMaxPioRanges)
            return false;
        _pio[free_slot] = {base, size, true, ctx, ops};
        return true;
    }

    bool bus::unregister_pio(uint16_t base, uint32_t size, const void *ctx) noexcept {
        for (size_t i = 0; i < kMaxPioRanges; ++i) {
            if (_pio[i].active && _pio[i].base == base && _pio[i].size == size && _pio[i].ctx == ctx) {
                _pio[i] = {};
                return true;
            }
        }
        return false;
    }

    bool bus::register_mmio(uint64_t base, uint64_t size, void *ctx, const dev_ops *ops) noexcept {
        if (!ops || !ops->mmio || !size || base > UINT64_MAX - (size - 1u))
            return false;
        size_t free_slot = kMaxMmioRanges;
        for (size_t i = 0; i < kMaxMmioRanges; ++i) {
            if (_mmio[i].active) {
                if (ranges_overlap(_mmio[i].base, _mmio[i].size, base, size))
                    return false;
            } else if (free_slot == kMaxMmioRanges) {
                free_slot = i;
            }
        }
        if (free_slot == kMaxMmioRanges)
            return false;
        _mmio[free_slot] = {base, size, true, ctx, ops};
        return true;
    }

    bool bus::unregister_mmio(uint64_t base, uint64_t size, const void *ctx) noexcept {
        for (size_t i = 0; i < kMaxMmioRanges; ++i) {
            if (_mmio[i].active && _mmio[i].base == base && _mmio[i].size == size && _mmio[i].ctx == ctx) {
                _mmio[i] = {};
                return true;
            }
        }
        return false;
    }

    bool bus::register_pci(uint8_t dev, void *ctx, const dev_ops *ops) noexcept {
        if (dev >= kMaxPciDevs || !ops || !ops->pci_cfg || _pci[dev].active)
            return false;
        _pci[dev] = {true, ctx, ops};
        return true;
    }

    bool bus::unregister_pci(uint8_t dev, const void *ctx) noexcept {
        if (dev >= kMaxPciDevs || !_pci[dev].active || _pci[dev].ctx != ctx)
            return false;
        _pci[dev] = {};
        return true;
    }

    bool bus::register_device(void *ctx, const dev_ops *ops) noexcept {
        if (!ops || (!ops->tick && !ops->poll_irq && !ops->try_close))
            return false;
        size_t free_slot = kMaxDevices;
        for (size_t i = 0; i < kMaxDevices; ++i) {
            if (_devs[i].active) {
                if (_devs[i].ctx == ctx && _devs[i].ops == ops)
                    return false;
            } else if (free_slot == kMaxDevices) {
                free_slot = i;
            }
        }
        if (free_slot == kMaxDevices)
            return false;
        _devs[free_slot] = {true, ctx, ops};
        return true;
    }

    bool bus::unregister_device(const void *ctx, const dev_ops *ops) noexcept {
        for (size_t i = 0; i < kMaxDevices; ++i) {
            if (_devs[i].active && _devs[i].ctx == ctx && _devs[i].ops == ops) {
                _devs[i] = {};
                return true;
            }
        }
        return false;
    }

    size_t bus::pio_count() const noexcept {
        size_t n = 0;
        for (size_t i = 0; i < kMaxPioRanges; ++i)
            n += _pio[i].active ? 1u : 0u;
        return n;
    }

    size_t bus::mmio_count() const noexcept {
        size_t n = 0;
        for (size_t i = 0; i < kMaxMmioRanges; ++i)
            n += _mmio[i].active ? 1u : 0u;
        return n;
    }

    size_t bus::pci_count() const noexcept {
        size_t n = 0;
        for (size_t i = 0; i < kMaxPciDevs; ++i)
            n += _pci[i].active ? 1u : 0u;
        return n;
    }

    size_t bus::device_count() const noexcept {
        size_t n = 0;
        for (size_t i = 0; i < kMaxDevices; ++i)
            n += _devs[i].active ? 1u : 0u;
        return n;
    }

    bool bus::tick_failed() const noexcept {
        return _tick_failed || (_binding && _binding->tick_failed && *_binding->tick_failed);
    }

    bool bus::pio(uint16_t port, uint8_t w, bool wr, uint64_t &val) noexcept {
        if (!port_width(w) || w > 0x10000u - port)
            return false;
        for (size_t i = 0; i < kMaxPioRanges; ++i) {
            const auto &e = _pio[i];
            if (e.active && range_contains(e.base, e.size, port, w)) {
                uint64_t staged = val;
                if (!e.ops->pio(e.ctx, port, w, wr, staged))
                    return false;
                val = staged;
                return true;
            }
        }
        if (!_binding || !_binding->port_access)
            return false;
        uint64_t staged = val;
        if (!_binding->port_access(*_binding, port, w, wr, staged))
            return false;
        val = staged;
        return true;
    }

    bool bus::mmio(uint64_t gpa, uint8_t w, bool wr, uint64_t &val) noexcept {
        if ((!port_width(w) && w != 8) || gpa > UINT64_MAX - (w - 1u))
            return false;
        if (_binding && _binding->claims_mmio && _binding->claims_mmio(*_binding, gpa)) {
            uint64_t staged = val;
            if (!_binding->passthrough || !_binding->passthrough(*_binding, gpa, w, wr, staged))
                return false;
            val = staged;
            return true;
        }
        for (size_t i = 0; i < kMaxMmioRanges; ++i) {
            const auto &e = _mmio[i];
            if (e.active && range_contains(e.base, e.size, gpa, w)) {
                uint64_t staged = val;
                if (!e.ops->mmio(e.ctx, gpa, w, wr, staged))
                    return false;
                val = staged;
                return true;
            }
        }
        if (!_binding)
            return false;
        const auto &b = *_binding;
        bus_binding::access op{};
        if ((gpa & page_mask) == ioapic_base && w == 4)
            op = b.ioapic;
        else if ((gpa & page_mask) == hpet_base)
            op = b.hpet;
        uint64_t staged = val;
        if (!op || !op(b, gpa, w, wr, staged))
            return false;
        val = staged;
        return true;
    }

    bool bus::pci_cfg(uint8_t dev, uint16_t off, uint8_t w, bool wr, uint64_t &val) noexcept {
        if (dev >= 32 || !port_width(w) || off >= 4096 || w > 4096u - off || (off & (w - 1u)))
            return false;
        if (_binding && _binding->claims_pci && _binding->claims_pci(*_binding, dev)) {
            uint64_t staged = val;
            if (!_binding->physical_cfg || !_binding->physical_cfg(*_binding, dev, off, w, wr, staged))
                return false;
            val = staged;
            return true;
        }
        if (_pci[dev].active) {
            uint64_t staged = val;
            if (!_pci[dev].ops->pci_cfg(_pci[dev].ctx, dev, off, w, wr, staged))
                return false;
            val = staged;
            return true;
        }
        if (!_binding || !_binding->virtual_cfg)
            return false;
        uint64_t staged = val;
        if (!_binding->virtual_cfg(*_binding, dev, off, w, wr, staged))
            return false;
        val = staged;
        return true;
    }

    bool bus::poll_irq(uint8_t &vec, uint8_t &dest) noexcept {
        if (tick_failed())
            return false;
        for (size_t i = 0; i < kMaxDevices; ++i) {
            const auto &e = _devs[i];
            if (e.active && e.ops->poll_irq) {
                uint8_t next_vec{}, next_dest{};
                if (e.ops->poll_irq(e.ctx, next_vec, next_dest)) {
                    vec = next_vec;
                    dest = next_dest;
                    return true;
                }
            }
        }
        if (!_binding || !_binding->peek_irq)
            return false;
        uint8_t next_vec{}, next_dest{};
        if (!_binding->peek_irq(*_binding, next_vec, next_dest))
            return false;
        vec = next_vec;
        dest = next_dest;
        return true;
    }

    void bus::tick(uint64_t now) noexcept {
        if (!_tick_failed) {
            for (size_t i = 0; i < kMaxDevices; ++i) {
                const auto &e = _devs[i];
                if (e.active && e.ops->tick && !e.ops->tick(e.ctx, now)) {
                    _tick_failed = true;
                    break;
                }
            }
        }
        if (_binding && _binding->advance && _binding->tick_failed && !*_binding->tick_failed)
            *_binding->tick_failed = !_binding->advance(*_binding, now);
    }

}  // namespace syle

namespace {
    bool pci_pt_function(uint32_t address, bool any_function = false) noexcept {
        const uint32_t device = address & 0x80ffff00u;
        return device == 0x80001000u || device == 0x80002000u ||
               device == 0x80002800u || device == 0x80003000u ||
               (device >= 0x80004000u && device <= 0x8000a000u && (any_function || !(device & 0x700u))) ||
               device == 0x8000f800u;
    }

    bool isa_serial(unsigned port) {
        return (port >= 0x3f8 && port <= 0x3ff) || (port >= 0x2f8 && port <= 0x2ff) ||
               (port >= 0x3e8 && port <= 0x3ef) || (port >= 0x2e8 && port <= 0x2ef);
    }

    bool ps2_exit(const syle_uefi_pio *o, uint64_t *gpr, uint64_t rip, uint64_t q, unsigned len) {
        return o->devices && o->bsp && o->ps2_ops && o->write &&
               syle_ps2_runtime_io(&o->devices->ps2, o->ps2_ops, o->bsp->firmware_apic.reference, o->ps2_observe,
                                   gpr, rip, q, len, o->write);
    }

    bool pic_port(unsigned port) {
        return port == 0x20 || port == 0x21 || port == 0xa0 || port == 0xa1;
    }
}

bool syle_uefi_pio_exit(const firmware_exit_frame *f, const syle_uefi_pio *o) {
    const auto q = f->q;
    if (o->retiring) {
        bool handled;
        const bool ok = o->retiring(f->rip, q, f->len, &handled);
        if (handled)
            return ok;
    }
    if (!syle_firmware_instruction_admit(30, f, o->trace) || !f->len || f->len > 15 ||
        f->rip > UINT64_MAX - f->len)
        return false;

    const unsigned port = (q >> 16) & 0xffffu;
    const bool input = (q & 8u) != 0;
    const auto al = static_cast<uint8_t>(o->gpr[0]);
    const bool configuration = port >= 0xcfc && port <= 0xcff;
    const auto handle = [&](syle_uefi_port route) {
        if (route == SYLE_UEFI_IMCR && o->imcr_io)
            return o->imcr_io(o->imcr_ctx, o->gpr, f->rip, q, static_cast<unsigned>(f->len));
        if (route == SYLE_UEFI_FWCFG && o->devices)
            return syle_uefi_fwcfg(o,f);
        if (route == SYLE_UEFI_PS2 && o->ps2_ops)
            return ps2_exit(o, o->gpr, f->rip, q, static_cast<unsigned>(f->len));
        if (route == SYLE_UEFI_CMOS && o->devices)
            return syle_uefi_cmos(o,o->gpr,f,true);
        if (route == SYLE_UEFI_CONSOLE_CFG && o->console_io)
            return syle::vm_runtime::console_cpu_config(o->devices->console,o->pci_address,o->gpr,f->rip,q,f->len,*o->console_io);
        if (route == SYLE_UEFI_PT_PORT && o->pt_io)
            return syle_pci_pt_cpu_io(o->gpr,f->rip,q,f->len,o->pt_io);
        if (route == SYLE_UEFI_PCI_PM)
            return o->piix && syle_bus_bsp_piix_exit(o->piix, f, port);
        if (route == SYLE_UEFI_PT_CFG)
            return o->pt_cfg && syle_bus_pt_cfg_exit(o->pt_cfg, (o->pci_address >> 11) & 31u,
                                                     o->gpr, f->rip, q, static_cast<unsigned>(f->len));
        if (route == SYLE_UEFI_PIC) {
            uint64_t flags;
            return o->read && o->read(0x6820, &flags) &&
#if !defined(SYLE_TEST_VM_MOCK_CTX)
                   (o->vm.owner &&
                    static_cast<syle::vm *>(o->vm.owner)->handle_pio_exit(
                        o->vm.generation, 0, f->rip, q, f->len, f->cs & 3u, 30, o->gpr[0], o->gpr[3], 0, flags,
                        const_cast<syle_uefi_pio *>(o), [](void *ctx, uint64_t rip) {
                            return static_cast<const syle_uefi_pio *>(ctx)->write(0x681e, rip);
                        }));
#else
                   syle_vm_ctx_handle_pio(o->vm, 0, f->rip, q, f->len, f->cs & 3u, 30, &o->gpr[0],
                                          o->gpr[3], 0, flags, const_cast<syle_uefi_pio *>(o),
                                          [](void *ctx, uint64_t rip) {
                                              return static_cast<const syle_uefi_pio *>(ctx)->write(0x681e, rip);
                                          });
#endif
        }
        return o->handle && o->handle(route, f, port);
    };
    if (o->console && o->disk) {
        if (o->smp) {
            if (port == 0x22 || port == 0x23)
                return handle(SYLE_UEFI_IMCR);
            if (port == 0x4d0 || port == 0x4d1) {
                const unsigned chip = port - 0x4d0;
                if ((q & 0xffff) != 0 && (q & 0xffff) != 8)
                    return false;
                if (static_cast<uint16_t>(o->gpr[3]) != port)
                    return false;
                if (input)
                    o->gpr[0] = (o->gpr[0] & ~UINT64_C(255)) | o->elcr[chip];
                else {
                    const uint8_t programmed = al & (chip ? 0xde : 0xf8);
                    if (!chip && (programmed & 0x30))
                        return false;
                    o->elcr[chip] = programmed;
                }
                return o->write(0x681e, f->rip + f->len);
            }
        }
        if (o->ps2 && (port == 0x60 || (port == 0x64 && (input || al != 0xfe))))
            return !(f->cs & 3) && handle(SYLE_UEFI_PS2);
        if (port == 0x80 || isa_serial(port) || port == 0x40 || (port == 0x43 && (al >> 6) != 2))
            return handle(SYLE_UEFI_ISA);
        if (pic_port(port) && (o->pic_active || (!input && port == 0x20 && al == 0x11 && o->irq_ready && o->irq_masked)))
            return handle(SYLE_UEFI_ISA);
        if (port == 0x61 || port == 0x42 || (port == 0x43 && (al >> 6) == 2))
            return handle(SYLE_UEFI_PIT2);
        if (o->pt_port) {
            if (o->pt_port(port, true))
                return handle(SYLE_UEFI_PT_PORT);
            if (configuration && pci_pt_function(o->pci_address))
                return handle(SYLE_UEFI_PT_CFG);
        }
    }
    if (o->console) {
        if (o->devices && fcon_port(&o->devices->console,static_cast<uint16_t>(port)))
            return handle(SYLE_UEFI_CONSOLE);
        if (configuration && (o->pci_address & 0x80ffff00u) == 0x80003800u)
            return handle(SYLE_UEFI_CONSOLE_CFG);
    }
    if (port == 0x510 || port == 0x511 || (port >= 0x514 && port <= 0x51b))
        return handle(SYLE_UEFI_FWCFG);
    if (port == 0x70 || port == 0x71)
        return handle(SYLE_UEFI_CMOS);
    if (pic_port(port))
        return handle(SYLE_UEFI_PIC);
    return handle(SYLE_UEFI_PCI_PM);
}

bool syle_uefi_mmio_exit(const firmware_exit_frame *f,const syle_uefi_mmio *o) {
    if (!syle_firmware_instruction_admit(48, f, o->trace))
        return false;
    if (!o->legacy_pic_quiet) {
        o->trace("OVMF.CLOCK_APIC reject=lint0_pic_not_quiet\n");
        return false;
    }
    fmm_memory m{};
    m.memory = o->memory;
    m.advanced_ept_info = (o->caps & (UINT64_C(1) << 22)) != 0;
    fat_exit e{};
    e.rip = f->rip;
    e.qualification = f->q;
    e.reason = 48;
    e.vectoring = static_cast<uint32_t>(f->vector);
    uint64_t ar, selector, event;
    const auto read = o->read;
    if (!read(0x6800,&m.cr0)||!read(0x6802,&m.cr3)||!read(0x6804,&m.cr4)||!read(0x2806,&m.efer)||
        !read(0x6808,&m.cs_base)||!read(0x4816,&ar)||!read(0x0802,&selector)||!read(0x681c,&e.rsp)||
        !read(0x680c,&e.ds_base)||!read(0x6806,&e.es_base)||!read(0x680a,&e.ss_base)||
        !read(0x640a,&e.linear)||!read(0x2400,&e.physical)||!read(0x6820,&e.rflags)||
        !read(0x4824,&e.blocking)||!read(0x6822,&e.pending_debug)||!read(0x681a,&e.dr7)||!read(0x4016,&event))
        return false;
    uint32_t ecx, edx;
    if (!o->cpu_query(&ecx, &edx)) {
        o->trace("OVMF.CLOCK_APIC reject=cpu_query\n");
        return false;
    }
    m.cs_ar = static_cast<uint32_t>(ar);
    m.cs_selector = static_cast<uint16_t>(selector);
    e.entry_event = static_cast<uint32_t>(event);
    if (o->devices && o->devices->pt_address && o->devices->pt_address(e.physical,false))
        return syle_pci_pt_cpu_mmio(o->devices->pt_failure,&m,&e,o->gpr,0,o->devices->pt_io);
    o->trace("OVMF.CLOCK_APIC ept_snapshot_ready cr0="); o->number(m.cr0);
    o->trace(" cr3="); o->number(m.cr3); o->trace(" cr4="); o->number(m.cr4);
    o->trace(" cs_ar="); o->number(ar); o->trace(" ept_caps="); o->number(o->caps); o->trace("\n");
    const uint64_t page = e.physical & page_mask;
    const bool ipi = e.physical == 0xfee00300 || e.physical == 0xfee00310;
    if (o->irq && page == ioapic_base)
        return o->irq(&m, &e, page, o->gpr);
    if (o->irq && (e.rip >> 63) && page == 0xfee00000) {
        if (!o->irq_handoff())
            return false;
        if (o->handoff)
            *o->handoff = true;
        if (o->icr && ipi)
            return o->icr(&m, &e);
        return o->irq(&m, &e, page, o->gpr);
    }
    if (o->devices && o->devices->clock && page == hpet_base)
        return syle_bus_hpet_mmio(o->devices,&m,&e,o->gpr);
    if (o->icr && ipi)
        return o->icr(&m, &e);
    if (o->lapic && ((*o->handoff) || ((e.rip >> 63) && e.physical == 0xfee000f0)) && page == 0xfee00000)
        return o->lapic(&m, &e);
    return o->legacy && syle_uefi_legacy_mmio(&m, &e, ecx, edx, o->legacy);
}

bool vm_pio_route(const cpu_instruction *i, const cpu_instruction_io *io, const vm_pio_binding *b) {
    if (!i || !i->gpr || i->reason != 30 || !i->length || i->length > 15 || !io || !io->read || !b || !b->fetch ||
        !b->scalar || !b->device)
        return false;
    vm_pio_request r{};
    r.instruction = i;
    r.port = unsigned(i->qualification >> 16);
    auto send = [&](vm_pio_device device) {
        if (const auto *o=b->native) {
            switch(device) {
            case VM_PIO_RTC: {
                const firmware_exit_frame f{.rip=i->rip,.len=i->length,.q=i->qualification,.vector=0,.cs=r.cs,
                    .flags=r.flags,.blocking=r.blocking,.pending_debug=r.pending,.user_ar=0,.reason=30};
                return syle_uefi_cmos(o,i->gpr,&f,false);
            }
            case VM_PIO_PS2:
                return ps2_exit(o, i->gpr, i->rip, i->qualification, i->length);
            case VM_PIO_PIT2:
                return o->devices && o->bsp && io->write &&
                       syle_legacy_pit2_io(&o->devices->pit2, &o->devices->pit2_ready,
                          o->bsp->firmware_apic.reference, o->bsp->firmware_apic.clock.timer.origin,
                          i->gpr, i->rip, i->qualification, i->length, io->write);
            case VM_PIO_UART_STRING:
            case VM_PIO_UART:
                return o->devices && o->uart && syle_uart_io(o->memory,&o->devices->legacy,o->uart,i->gpr,i->rip,i->qualification,i->length);
            case VM_PIO_POST:
                return o->devices && o->legacy_write && lp80_io(&o->devices->post,i->gpr,i->rip,0,30,i->qualification,i->length,nullptr,o->legacy_write);
            case VM_PIO_PIC:
                return o->devices && o->legacy_write && lpd_ports(&o->devices->legacy,i->gpr,i->rip,i->qualification,i->length,r.flags,nullptr,o->legacy_write);
            case VM_PIO_PASSTHROUGH:
                return o->pt_io && syle_pci_pt_cpu_io(i->gpr,i->rip,i->qualification,i->length,o->pt_io);
            case VM_PIO_PASSTHROUGH_CONFIG:
                return o->pt_cfg && syle_bus_pt_cfg_exit(o->pt_cfg,(o->pci_address>>11)&31u,
                    i->gpr,i->rip,i->qualification,i->length);
            case VM_PIO_CONSOLE_CONFIG:
                return o->console_io && syle::vm_runtime::console_cpu_config(o->devices->console,o->pci_address,
                    i->gpr,i->rip,i->qualification,i->length,*o->console_io);
            default: break;
            }
        }
        return b->device(b->context, device, &r);
    };
    const auto tick = [&] {
        const auto *native = b->native;
        return !b->tick_legacy || (native && native->devices && native->bsp &&
            syle_legacy_tick(native->devices, &native->bsp->firmware_apic, b->irq_line));
    };
    unsigned port = r.port;
    if (b->reset && (port == 0xcf9 || (port == 0x64 && !(i->qualification & 8) && uint8_t(i->gpr[0]) == 0xfe)))
        return send(VM_PIO_RESET);
    if (b->ps2 && (port == 0x60 || port == 0x64))
        return io->read(io->context, syle_hw_field_id(SYLE_HW_GUEST_CS_SELECTOR), &r.cs) && !(r.cs & 3) && send(VM_PIO_PS2);
    r.count = b->fetch(b->context, i->rip, r.bytes);
    if (port == 0x3f8 && (i->qualification & 16))
        return io->read(io->context, syle_hw_field_id(SYLE_HW_GUEST_CS_SELECTOR), &r.cs) && !(r.cs & 3) && tick() && send(VM_PIO_UART_STRING);
    if (!io->read(io->context, syle_hw_field_id(SYLE_HW_GUEST_CS_SELECTOR), &r.cs) || (r.cs & 3) ||
        !b->scalar(b->context, i->qualification, i->length, r.bytes, r.count) || !tick())
        return false;
    if (port >= 0x3f8 && port <= 0x3ff)
        return send(VM_PIO_UART);
    if (b->pit2 && (port == 0x61 || port == 0x42 || (port == 0x43 && (uint8_t(i->gpr[0]) >> 6) == 2)))
        return send(VM_PIO_PIT2);
    if (b->rtc && (port == 0x70 || port == 0x71)) {
        uint64_t vector;
        if (!io->read(io->context, syle_hw_field_id(SYLE_HW_GUEST_RFLAGS), &r.flags) || !io->read(io->context, syle_hw_field_id(SYLE_HW_GUEST_INTERRUPTIBILITY), &r.blocking) ||
            !io->read(io->context, syle_hw_field_id(SYLE_HW_GUEST_PENDING_DEBUG), &r.pending) || !io->read(io->context, syle_hw_field_id(SYLE_HW_IDT_VECTORING_INFO), &vector) ||
            (vector & (1u << 31)))
            return false;
        return send(VM_PIO_RTC);
    }
    if (port == 0x22 || port == 0x23)
        return send(VM_PIO_IMCR);
    if (port == 0x80)
        return send(VM_PIO_POST);
    if (port == 0x20 || port == 0x21 || port == 0xa0 || port == 0xa1)
        return b->legacy_pic && io->read(io->context, syle_hw_field_id(SYLE_HW_GUEST_RFLAGS), &r.flags) && send(VM_PIO_PIC);
    if (b->passthrough && b->passthrough_port && b->passthrough_port(b->context, port))
        return send(VM_PIO_PASSTHROUGH);
    if (port == 0xcfb)
        return send(VM_PIO_CONFIG_PROBE);
    if (b->disk_port && b->disk_port(b->context, port))
        return send(VM_PIO_DISK);
    if (port >= 0xcfc && port <= 0xcff) {
        uint32_t device = b->pci_address & 0x80ffff00;
        if (b->pci_route_count && !b->pci_routes)
            return false;
        for (size_t n = 0; n < b->pci_route_count; ++n)
            if (device == b->pci_routes[n].address)
                return send(b->pci_routes[n].device);
        if (b->default_pci_routes) {
            if (device == 0x80001800u)
                return send(VM_PIO_DISK_CONFIG);
            if (device == 0x80003800u)
                return send(VM_PIO_CONSOLE_CONFIG);
            if (b->passthrough &&
                pci_pt_function(device, true))
                return send(VM_PIO_PASSTHROUGH_CONFIG);
        }
    }
    return send(VM_PIO_PCI_PM);
}

int syle_bus_ap_mmio(const struct syle_bus_ap_mmio *ops, const fmm_memory *m, const fat_exit *e, uint64_t *g,
                     unsigned id) {
    const auto page = e->physical & page_mask;
    if (ops->pt_address && ops->pt_address(e->physical, false))
        return syle_pci_pt_cpu_mmio(ops->pt_failure,m,e,g,id,ops->pt_io);
    if (ops->ioapic && page == ioapic_base)
        return ops->ioapic(m, e, page, g);
    if (page == hpet_base && ops->clock)
        return syle_bus_hpet_mmio(ops,m,e,g);
    return -1;
}

bool syle_bus_ioapic(routed_ioapic_state *state, syle_bus_ioapic_reg access, unsigned off, unsigned w, bool wr,
                     uint32_t *value) {
    if (!state || !access || !value || off > 4095 || w != 4)
        return false;
    struct request {
            routed_ioapic_state *state;
            syle_bus_ioapic_reg access;
    } r{state, access};
    const bus_binding binding{
        .context = &r,
        .ioapic = [](const bus_binding &b, uint64_t gpa, uint8_t, bool write, uint64_t &v) noexcept {
            auto &r = *static_cast<request *>(b.context);
            uint32_t reg = static_cast<uint32_t>(v);
            if (!r.access(r.state, gpa - ioapic_base, write, &reg))
                return false;
            v = reg;
            return true;
        },
    };
    syle::bus device_bus;
    binding.bind(device_bus);
    uint64_t v = *value;
    if (!device_bus.mmio(ioapic_base + off, 4, wr, v))
        return false;
    *value = static_cast<uint32_t>(v);
    return true;
}

bool syle_bus_poll_lines(vm_device_state *dev, syle_bus_irq_line set_irq) {
    const auto &pm = dev->pci.pm;
    return set_irq(&dev->ioapic.io, 4, linux_uart_irq_level(&dev->legacy.uart.uart)) &&
           set_irq(&dev->ioapic.io, 9, pm.sci_enabled && pm.timer_irq_enabled && pm.timer_status);
}

bool syle_bus_pt_cfg_exit(const syle_bus_pt_cfg *ops, unsigned dev, uint64_t g[15], uint64_t rip, uint64_t q,
                          unsigned len) {
    uint8_t bytes[15];
    const auto n = ops->fetch(rip, bytes);
    if (!vmx_scalar_io_encoding(q, len, bytes, n) ||
        (!(q & 64u) && static_cast<uint16_t>(g[3]) != static_cast<uint16_t>(q >> 16)))
        return false;
    const unsigned size = q & 7u, width = size == 3u ? 4u : size == 1u ? 2u : 1u;
    const unsigned off = (ops->address & 252u) + ((q >> 16) & 3u);
    bool need_invept = false;
    struct request {
            const syle_bus_pt_cfg &ops;
            bool &need_invept;
    } ctx{*ops, need_invept};
    const bus_binding binding{
        .context = &ctx,
        .claims_pci = [](const bus_binding &, uint8_t) noexcept { return true; },
        .physical_cfg = [](const bus_binding &b, uint8_t d, uint16_t o, uint8_t w, bool write, uint64_t &v) noexcept {
            auto &r = *static_cast<request *>(b.context);
            return r.ops.config(d, &v, o, w, write, r.ops.mem, &r.need_invept);
        },
    };
    syle::bus device_bus;
    binding.bind(device_bus);
    uint64_t value = g[0];
    if (dev >= 32 || !device_bus.pci_cfg(dev, off, width, !(q & 8u), value))
        return false;
    if (need_invept && !ops->synchronize(ops->mem))
        return false;
    if (!ops->commit(nullptr, syle_hw_field_id(SYLE_HW_GUEST_RIP), rip + len))
        return false;
    g[0] = value;
    return true;
}

bool syle_bus_piix_exit(fpp_state *state, uint64_t g[15], uint64_t rip, unsigned cpl, uint64_t q, unsigned len,
                        uint64_t epoch, uint64_t ref, const uint8_t *bytes, unsigned n,
                        bool (*commit)(void *, uint32_t, uint64_t)) {
    return fpp_io(state,g,rip,cpl,q,len,epoch,ref,bytes,n,true,nullptr,commit);
}

bool syle_bus_hpet_timed(vm_device_state *d, const syle_hpet_clock_io *io, unsigned off, unsigned w, bool wr,
                        uint64_t value, void *ctx, bool (*commit)(void *, uint64_t)) {
    if (off > 4095 || (!port_width(w) && w != 8))
        return false;
    return syle_hpet_timed_access(d,io,off,w,wr,value,ctx,commit);
}

bool syle_bus_bsp_piix_exit(const syle_bus_bsp_piix *ops, const firmware_exit_frame *f, unsigned port) {
    if (!ops->sync())
        return false;
    uint64_t ar;
    if (!ops->read(0x4816, &ar) || (ar & 0x6000) != 0x2000) {
        ops->trace("OVMF.CLOCK_APIC reject=io_operand_default\n");
        return false;
    }
    uint8_t bytes[15];
    const auto n = ops->fetch(f->rip, bytes);
    const uint64_t before = ops->gpr[0];
    const bool accepted = syle_bus_piix_exit(ops->state, ops->gpr, f->rip, f->cs & 3u, f->q, f->len,
                                                *ops->epoch, *ops->reference, bytes, n, ops->commit);
    const auto trace = ops->trace;
    const auto number = ops->number;
    if (!ops->quiet || !accepted) {
        trace("OVMF.CLOCK_APIC pci_cycle port="); number(port); trace(" q="); number(f->q);
        trace(" config_address="); number(ops->state->pci.address); trace(" before_rax="); number(before);
        trace(" after_rax="); number(ops->gpr[0]); trace(" accepted="); number(accepted); trace("\n");
    }
    if (!accepted) {
        ops->diagnose(f->rip);
        return false;
    }
    if (!ops->quiet) {
        const auto &pm = ops->state->pm;
        trace("OVMF.CLOCK_APIC pm_state base="); number(pm.pmba); trace(" enabled="); number(pm.enable);
        trace(" ticks="); number(pm.ticks); trace(" status="); number(pm.timer_status); trace("\n");
    }
    return true;
}
