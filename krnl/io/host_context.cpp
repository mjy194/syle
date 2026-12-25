#include "../../include/syle/host_context.h"

#include "../../include/syle/host_memory.h"

namespace {

    uint64_t read_root() noexcept {
        uint64_t value = 0u;
        __asm__ volatile("mov %%cr3,%0" : "=r"(value));
        return value;
    }

    void write_root(uint64_t value) noexcept {
        __asm__ volatile("mov %0,%%cr3" : : "r"(value) : "memory");
    }

    host_selectors read_selectors() noexcept {
        host_selectors value{};
        __asm__ volatile("mov %%ds,%0; mov %%es,%1; mov %%ss,%2" : "=r"(value.ds), "=r"(value.es), "=r"(value.ss));
        return value;
    }

    void write_selectors(host_selectors value) noexcept {
        __asm__ volatile("mov %0,%%ds; mov %1,%%es; mov %2,%%ss"
                         :
                         : "r"(value.ds), "r"(value.es), "r"(value.ss)
                         : "memory");
    }

}  // namespace

extern "C" bool host_context_enter(host_context *saved) {
    if (!saved || saved->entered)
        return false;
    const uint64_t kernel_root = paging_root();
    if (!kernel_root || (kernel_root & UINT64_C(0xfff)))
        return false;

    const uint64_t caller_root = read_root();
    const host_selectors selectors = read_selectors();
    if (!caller_root || (caller_root & UINT64_C(0xfff)) || (selectors.ss != 0u && selectors.ss != 0x10u))
        return false;

    saved->caller_root = caller_root;
    saved->kernel_root = kernel_root;
    saved->selectors = selectors;
    if (caller_root != kernel_root)
        write_root(kernel_root);
    write_selectors({0x10u, 0x10u, 0x10u});
    saved->entered = true;
    return true;
}

extern "C" bool host_context_leave(host_context *saved) {
    if (!saved || !saved->entered || read_root() != saved->kernel_root)
        return false;
    const host_selectors selectors = read_selectors();
    if (selectors.ds != 0x10u || selectors.es != 0x10u || selectors.ss != 0x10u)
        return false;

    write_selectors(saved->selectors);
    if (saved->caller_root != saved->kernel_root)
        write_root(saved->caller_root);
    saved->entered = false;
    return true;
}
