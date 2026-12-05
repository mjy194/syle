#include "instruction_fetch.h"

#include "../../../hv/firmware_mmio_memory.h"

size_t syle_instruction_fetch(firmware_memory *memory, uint64_t rip, uint8_t bytes[15],
                              const syle_instruction_fetch_ops *ops) {
    if (!ops || !ops->read || !ops->fetch)
        return 0;
    fmm_memory captured{};
    captured.memory = memory;
    uint64_t ar, selector;
    const auto read = ops->read;
    if (!read(0x6800, &captured.cr0) || !read(0x6802, &captured.cr3) || !read(0x6804, &captured.cr4) ||
        !read(0x2806, &captured.efer) || !read(0x6808, &captured.cs_base) || !read(0x4816, &ar) ||
        !read(0x0802, &selector)) {
        if (ops->trace)
            ops->trace("OVMF.CLOCK_APIC io_bytes=vmread_failed\n");
        return 0;
    }
    captured.cs_ar = static_cast<uint32_t>(ar);
    captured.cs_selector = static_cast<uint16_t>(selector);
    return ops->fetch(&captured, rip, bytes);
}
