#include "../../hv/abi/hw_field.h"
#include "instructions.h"

namespace {
    bool valid(const cpu_instruction *i, const cpu_instruction_io *io) {
        return i && i->gpr && i->length && i->length <= 15 && io && io->write;
    }

    uint64_t operand(const cpu_instruction &i) {
        return (uint64_t(uint32_t(i.gpr[3])) << 32) | uint32_t(i.gpr[0]);
    }

    void result(const cpu_instruction &i, uint64_t value) {
        i.gpr[0] = uint32_t(value);
        i.gpr[3] = value >> 32;
    }

    bool retire(const cpu_instruction &i, const cpu_instruction_io &io) {
        return io.write(io.context, syle_hw_field_id(SYLE_HW_GUEST_RIP), i.rip + i.length);
    }
}  // namespace

bool cpu_instruction_cpuid(const cpu_instruction *i, const cpu_instruction_io *io,
                           bool (*query)(void *, uint32_t, uint32_t, cpu_cpuid_result *)) {
    if (!valid(i, io) || i->reason != 10 || !query)
        return false;
    cpu_cpuid_result r{};
    if (!query(io->context, uint32_t(i->gpr[0]), uint32_t(i->gpr[2]), &r))
        return false;
    i->gpr[0] = r.a;
    i->gpr[1] = r.b;
    i->gpr[2] = r.c;
    i->gpr[3] = r.d;
    return retire(*i, *io);
}

bool cpu_instruction_tsc(const cpu_instruction *i, const cpu_instruction_io *io, const cpu_tsc_binding *b) {
    if (!valid(i, io) || !io->read || !b || !b->sample || i->length != 2 ||
        (i->reason != 16 && i->reason != 31 && i->reason != 32))
        return false;
    uint64_t cs, flags, sample;
    if (!io->read(io->context, syle_hw_field_id(SYLE_HW_GUEST_CS_SELECTOR), &cs) || ((cs & 3) && (i->reason != 16 || (i->cr4 & 4))) ||
        !io->read(io->context, syle_hw_field_id(SYLE_HW_GUEST_RFLAGS), &flags) || !b->sample(io->context, &sample))
        return false;
    uint64_t value = sample - b->origin;
    if (b->adjustment) {
        bool adjust = i->reason != 16 && uint32_t(i->gpr[2]) == 0x3b;
        if (i->reason == 32)
            *b->adjustment = adjust ? operand(*i) : operand(*i) - value;
        else
            result(*i, (adjust ? 0 : value) + *b->adjustment);
    } else
        result(*i, value);
    if ((flags & 0x10000) && !io->write(io->context, syle_hw_field_id(SYLE_HW_GUEST_RFLAGS), flags & ~UINT64_C(0x10000)))
        return false;
    return retire(*i, *io);
}

bool cpu_instruction_msr(const cpu_instruction *i, const cpu_instruction_io *io, const cpu_msr_binding *b) {
    if (!valid(i, io) || !io->gp || !b || (i->reason != 31 && i->reason != 32))
        return false;
    uint32_t msr = uint32_t(i->gpr[2]);
    bool write = i->reason == 32;
    uint64_t value = operand(*i);
    if (b->model) {
        auto modeled = b->model(io->context, msr, write, &value);
        if (modeled == CPU_MSR_GP)
            return io->gp(io->context);
        if (modeled == CPU_MSR_FAILED)
            return false;
        if (modeled == CPU_MSR_VALID) {
            if (!write)
                result(*i, value);
            return retire(*i, *io);
        }
        if (modeled != CPU_MSR_UNKNOWN)
            return false;
    }
    value = operand(*i);
    if (b->extended && b->extended_supported && b->extended_supported(io->context, msr))
        return b->extended_access && b->extended_access(io->context, i);
    if (msr == 0x8b)
        return b->microcode && b->microcode(io->context, i);
    if (msr == 0x17 && !write) {
        if (!b->platform_id || !b->platform_id(io->context, &value))
            return false;
        result(*i, value);
    } else if (msr == 0xc0000080 && write) {
        if (!b->write_efer || !b->write_efer(io->context, value))
            return false;
    } else if (msr == 0x1b) {
        if (!write)
            result(*i, b->apic_base);
        else if (value != b->apic_base)
            return io->gp(io->context);
    } else if (msr == 0xc0000080 && !write)
        result(*i, b->efer);
    else
        return io->gp(io->context);
    return retire(*i, *io);
}

bool cpu_instruction_nested(const cpu_instruction *i, const cpu_instruction_io *io, const cpu_nested_binding *b) {
    if (!valid(i, io) || !io->read || !b)
        return false;
    if (!(i->reason >= 19 && i->reason <= 27) && i->reason != 50 && i->reason != 53 && i->reason != 31)
        return false;
    uint64_t cs, flags, block, vector;
    if (!io->read(io->context, syle_hw_field_id(SYLE_HW_GUEST_CS_SELECTOR), &cs) || (cs & 3) || !io->read(io->context, syle_hw_field_id(SYLE_HW_GUEST_RFLAGS), &flags) ||
        !io->read(io->context, syle_hw_field_id(SYLE_HW_GUEST_INTERRUPTIBILITY), &block) || block || !io->read(io->context, syle_hw_field_id(SYLE_HW_IDT_VECTORING_INFO), &vector) ||
        (vector & 0x80000000))
        return false;
    if (i->reason == 31)
        return b->read_msr && b->read_msr(io->context, i);
    return b->instruction && b->instruction(io->context, i, flags);
}
