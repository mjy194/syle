#include "bus_binding.hpp"
#include "bus_legacy.h"

#include "devices/pio_router.h"
#include "uefi_exits.h"
#include "firmware_dispatch.h"
#include "vcpu/guest_apic.h"
#include "hpet_runtime.h"
#include "devices/legacy_runtime.h"
#include "devices/state.h"
#include "../hv/hw_field.h"
extern "C" {
#include "../../hv/arch/x86/vmx/io_instruction.h"
#include "../../hv/firmware_mmio_memory.h"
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

namespace syle {

    bool bus::pio(uint16_t port, uint8_t w, bool wr, uint64_t &val) noexcept {
        if (!_binding || !_binding->port_access || !port_width(w) || w > 0x10000u - port)
            return false;
        uint64_t staged = val;
        if (!_binding->port_access(*_binding, port, w, wr, staged))
            return false;
        val = staged;
        return true;
    }

    bool bus::mmio(uint64_t gpa, uint8_t w, bool wr, uint64_t &val) noexcept {
        if (!_binding || (!port_width(w) && w != 8) || gpa > UINT64_MAX - (w - 1u))
            return false;
        const auto &b = *_binding;
        bus_binding::access op{};
        if (b.claims_mmio && b.claims_mmio(b, gpa))
            op = b.passthrough;
        else if ((gpa & page_mask) == ioapic_base && w == 4)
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
        if (!_binding || dev >= 32 || !port_width(w) || off >= 4096 || w > 4096u - off || (off & (w - 1u)))
            return false;
        const auto &b = *_binding;
        const auto op = b.claims_pci && b.claims_pci(b, dev) ? b.physical_cfg : b.virtual_cfg;
        uint64_t staged = val;
        if (!op || !op(b, dev, off, w, wr, staged))
            return false;
        val = staged;
        return true;
    }

    bool bus::poll_irq(uint8_t &vec, uint8_t &dest) noexcept {
        if (!_binding || !_binding->peek_irq || (_binding->tick_failed && *_binding->tick_failed))
            return false;
        uint8_t next_vec{}, next_dest{};
        if (!_binding->peek_irq(*_binding, next_vec, next_dest))
            return false;
        vec = next_vec;
        dest = next_dest;
        return true;
    }

    void bus::tick(uint64_t now) noexcept {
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
        const auto size = q & 7u;
        const unsigned width = size == 3 ? 4 : size == 1 ? 2 : size == 0 ? 1 : 0;
        if ((q & 16u) || !width || width > 0x10000u - port)
            return o->handle(route, f, port);
        struct request {
                const syle_uefi_pio &ops;
                const firmware_exit_frame &frame;
                syle_uefi_port route;
        } ctx{*o, *f, route};
        const bus_binding binding{
            .context = &ctx,
            .port_access = [](const bus_binding &b, uint64_t p, uint8_t, bool, uint64_t &v) noexcept {
                const auto &r = *static_cast<const request *>(b.context);
                if (!r.ops.handle(r.route, &r.frame, p))
                    return false;
                v = r.ops.gpr[0];
                return true;
            },
        };
        syle::bus device_bus;
        binding.bind(device_bus);
        uint64_t v = o->gpr[0];
        return device_bus.pio(port, width, !input, v);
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
        if (o->console_port(static_cast<uint16_t>(port)))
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
    if (o->pt_address && o->pt_address(e.physical, false))
        return o->pt(&m, &e, o->gpr, 0);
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
    if (o->hpet && page == hpet_base)
        return o->hpet(&m, &e, o->gpr);
    if (o->icr && ipi)
        return o->icr(&m, &e);
    if (o->lapic && ((*o->handoff) || ((e.rip >> 63) && e.physical == 0xfee000f0)) && page == 0xfee00000)
        return o->lapic(&m, &e);
    return o->fallback(&m, &e, ecx, edx);
}

bool vm_pio_route(const cpu_instruction *i, const cpu_instruction_io *io, const vm_pio_binding *b) {
    if (!i || !i->gpr || i->reason != 30 || !i->length || i->length > 15 || !io || !io->read || !b || !b->fetch ||
        !b->scalar || !b->poll || !b->device)
        return false;
    vm_pio_request r{};
    r.instruction = i;
    r.port = unsigned(i->qualification >> 16);
    auto send = [&](vm_pio_device device) {
        return b->device(b->context, device, &r);
    };
    unsigned port = r.port;
    if (b->reset && (port == 0xcf9 || (port == 0x64 && !(i->qualification & 8) && uint8_t(i->gpr[0]) == 0xfe)))
        return send(VM_PIO_RESET);
    if (b->ps2 && (port == 0x60 || port == 0x64))
        return io->read(io->context, syle_hw_field_id(SYLE_HW_GUEST_CS_SELECTOR), &r.cs) && !(r.cs & 3) && send(VM_PIO_PS2);
    r.count = b->fetch(b->context, i->rip, r.bytes);
    if (port == 0x3f8 && (i->qualification & 16))
        return io->read(io->context, syle_hw_field_id(SYLE_HW_GUEST_CS_SELECTOR), &r.cs) && !(r.cs & 3) && b->poll(b->context) && send(VM_PIO_UART_STRING);
    if (!io->read(io->context, syle_hw_field_id(SYLE_HW_GUEST_CS_SELECTOR), &r.cs) || (r.cs & 3) ||
        !b->scalar(b->context, i->qualification, i->length, r.bytes, r.count) || !b->poll(b->context))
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

namespace {

    struct passthrough_request {
            void *ctx;
            syle_bus_access access;
    };

    struct irq_target {
            const guest_apic *apic;
            uint8_t id;
    };

    struct legacy_tick_request {
            vm_device_state *devices;
            syle_legacy_clock clock;
    };

    struct hpet_route {
            vm_device_state &device;
            syle_bus_irq_line set_irq;
    };

    bool pulse_hpet(void *raw) {
        auto &r = *static_cast<hpet_route *>(raw);
        const syle_hpet_pulse_io io{
            .ctx = &r,
            .ioapic_set_irq = [](void *ctx, unsigned pin, bool high) {
                auto &route = *static_cast<hpet_route *>(ctx);
                return route.set_irq(&route.device.ioapic.io, pin, high);
            },
            .pic_pulse3 = [](void *ctx) {
                auto &pic = static_cast<hpet_route *>(ctx)->device.legacy.master;
                return pm04_pulse3(&pic, pic.domain);
            },
        };
        return syle_hpet_pulse(&r.device.hpet_delivery, &io);
    }

}  // namespace

int syle_bus_ap_mmio(const struct syle_bus_ap_mmio *ops, const fmm_memory *m, const fat_exit *e, uint64_t *g,
                     unsigned id) {
    const auto page = e->physical & page_mask;
    if (ops->pt_address && ops->pt_address(e->physical, false))
        return ops->pt(m, e, g, id);
    if (ops->ioapic && page == ioapic_base)
        return ops->ioapic(m, e, page, g);
    if (page == hpet_base)
        return ops->hpet(m, e, g);
    return -1;
}

bool syle_bus_passthrough(void *ctx, syle_bus_access fn, uint64_t addr, unsigned w, bool io, bool wr, uint64_t *value) {
    if (!fn || !value || w > 8 || (io && addr > UINT16_MAX))
        return false;
    passthrough_request request{ctx, fn};
    const bus_binding binding{
        .context = &request,
        .port_access = [](const bus_binding &b, uint64_t a, uint8_t n, bool write, uint64_t &v) noexcept {
            auto &r = *static_cast<passthrough_request *>(b.context);
            return r.access(r.ctx, a, n, true, write, &v);
        },
        .passthrough = [](const bus_binding &b, uint64_t a, uint8_t n, bool write, uint64_t &v) noexcept {
            auto &r = *static_cast<passthrough_request *>(b.context);
            return r.access(r.ctx, a, n, false, write, &v);
        },
        // The VM's trap owner already matched this operation to a BAR.
        .claims_mmio = [](const bus_binding &, uint64_t) noexcept { return true; },
    };
    syle::bus device_bus;
    binding.bind(device_bus);
    return io ? device_bus.pio(static_cast<uint16_t>(addr), static_cast<uint8_t>(w), wr, *value)
              : device_bus.mmio(addr, static_cast<uint8_t>(w), wr, *value);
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

bool syle_bus_tick_hpet(vm_device_state *dev, uint64_t now, syle_bus_irq_line set_irq) {
    hpet_route route{*dev, set_irq};
    return syle_hpet_tick(&dev->hpet, &dev->hpet_access, &dev->hpet_delivery, now, &route, pulse_hpet);
}

bool syle_bus_tick_legacy(vm_device_state *dev, const syle_legacy_clock *clock) {
    bool failed = false;
    legacy_tick_request request{dev, *clock};
    const bus_binding binding{
        .context = &request,
        .advance = [](const bus_binding &b, uint64_t now) noexcept {
            auto &r = *static_cast<legacy_tick_request *>(b.context);
            r.clock.reference = now;
            return syle_legacy_tick(&r.devices->legacy, r.devices->legacy_ready, &r.clock);
        },
        .tick_failed = &failed,
    };
    syle::bus device_bus;
    binding.bind(device_bus);
    device_bus.tick(clock->reference);
    return !failed;
}

bool syle_bus_poll_lines(vm_device_state *dev, syle_bus_irq_line set_irq) {
    const auto &pm = dev->pci.pm;
    return set_irq(&dev->ioapic.io, 4, linux_uart_irq_level(&dev->legacy.uart.uart)) &&
           set_irq(&dev->ioapic.io, 9, pm.sci_enabled && pm.timer_irq_enabled && pm.timer_status);
}

bool syle_bus_peek_irq(const guest_apic *apic, uint8_t target, uint8_t *vector) {
    if (!apic || !vector)
        return false;
    irq_target request{apic, target};
    const bus_binding binding{
        .context = &request,
        .peek_irq = [](const bus_binding &b, uint8_t &vec, uint8_t &dest) noexcept {
            const auto &r = *static_cast<const irq_target *>(b.context);
            if (!guest_apic_select(r.apic, &vec))
                return false;
            dest = r.id;
            return true;
        },
    };
    syle::bus device_bus;
    binding.bind(device_bus);
    uint8_t destination{};
    return device_bus.poll_irq(*vector, destination);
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

bool syle_bus_hpet(void *ctx, syle_bus_hpet_access access, unsigned off, unsigned w, bool wr, uint64_t value) {
    if (!access || off > 4095 || w > 8)
        return false;
    struct request {
            void *ctx;
            syle_bus_hpet_access access;
    } r{ctx, access};
    const bus_binding binding{
        .context = &r,
        .hpet = [](const bus_binding &b, uint64_t gpa, uint8_t width, bool write, uint64_t &v) noexcept {
            auto &request = *static_cast<struct request *>(b.context);
            return request.access(request.ctx, gpa - hpet_base, width, write, v);
        },
    };
    syle::bus device_bus;
    binding.bind(device_bus);
    return device_bus.mmio(hpet_base + off, w, wr, value);
}

bool syle_bus_piix_exit(fpp_state *state, uint64_t g[15], uint64_t rip, unsigned cpl, uint64_t q, unsigned len,
                        uint64_t epoch, uint64_t ref, const uint8_t *bytes, unsigned n,
                        bool (*commit)(void *, uint32_t, uint64_t)) {
    const auto port = static_cast<uint16_t>(q >> 16);
    const auto size = q & 7u;
    const unsigned w = size == 3 ? 4 : size == 1 ? 2 : size == 0 ? 1 : 0;
    const bool wr = !(q & 8u);
    const auto access = [&]() {
        return fpp_io(state, g, rip, cpl, q, len, epoch, ref, bytes, n, true, nullptr, commit);
    };
    // Invalid width/port combinations must still pass through fpp_io's
    // original fail-closed admission; do not turn its failure into a miss.
    if (!w || w > 0x10000u - port)
        return access();
    struct request {
            const decltype(access) &perform;
            uint64_t *g;
    } r{access, g};
    const bus_binding binding{
        .context = &r,
        .port_access = [](const bus_binding &b, uint64_t, uint8_t, bool, uint64_t &v) noexcept {
            auto &ctx = *static_cast<request *>(b.context);
            if (!ctx.perform())
                return false;
            v = ctx.g[0];
            return true;
        },
        .virtual_cfg = [](const bus_binding &b, uint8_t, uint16_t, uint8_t, bool, uint64_t &v) noexcept {
            auto &ctx = *static_cast<request *>(b.context);
            if (!ctx.perform())
                return false;
            v = ctx.g[0];
            return true;
        },
    };
    syle::bus device_bus;
    binding.bind(device_bus);
    uint64_t val = g[0];
    const auto addr = state->pci.address;
    if ((addr & 0x80000000u) && port >= 0xcfc && port <= 0xcff && !(port & (w - 1u)))
        return device_bus.pci_cfg((addr >> 11) & 31u, (addr & 0xfcu) + (port - 0xcfcu), w, wr, val);
    return device_bus.pio(port, w, wr, val);
}

bool syle_bus_hpet_timed(vm_device_state *d, const syle_hpet_clock_io *io, unsigned off, unsigned w, bool wr,
                        uint64_t value, void *ctx, bool (*commit)(void *, uint64_t)) {
    struct request {
            vm_device_state &d;
            const syle_hpet_clock_io &io;
            void *ctx;
            bool (*commit)(void *, uint64_t);
    } r{*d, *io, ctx, commit};
    return syle_bus_hpet(&r, [](void *arg, unsigned o, unsigned width, bool write, uint64_t val) {
        auto &r = *static_cast<request *>(arg);
        return syle_hpet_timed_access(&r.d.hpet, &r.d.hpet_access, &r.io, o, width, write, val, r.ctx, r.commit);
    }, off, w, wr, value);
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
