#include "../../hv/hw_field.h"
#include "pio_router.h"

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
    }
    return send(VM_PIO_PCI_PM);
}
