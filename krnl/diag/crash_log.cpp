#include "../../include/krnl/diag.hpp"
#include "../../include/syle/boot.h"

#include <cstddef>
#include <cstdint>

namespace {

    constinit const syle_boot_info *g_crash_boot{};

    struct crash_record_t {
        char magic[8];
        uint32_t length, sequence;
        char payload[2032];
    };

    constinit crash_record_t g_crash_record{};
    constexpr char16_t kCrashName[] = u"SyleLastFailure";
    alignas(8) uint8_t g_crash_guid[16]{};
    alignas(16) uint8_t g_crash_stack[32768] asm("crash_stack") __attribute__((used)){};
    constinit uint64_t g_crash_entry{};

    using efi_set_variable_fn = uint64_t(__attribute__((ms_abi)) *)(const char16_t *, void *, uint32_t, uint64_t, void *);

    extern "C" uint64_t crash_write_physical(void) asm("crash_write_physical");
    extern "C" __attribute__((used, noinline)) uint64_t crash_write_physical(void) {
        return reinterpret_cast<efi_set_variable_fn>(static_cast<uintptr_t>(g_crash_entry))(
            kCrashName, g_crash_guid, 7u, sizeof(g_crash_record), &g_crash_record);
    }

    /* The kernel ELF and its static buffers were loaded at identity addresses
     * before EBS. Run the physical-mode service on a private identity stack in
     * the firmware's original mappings, restoring the caller's CR3 and flags. */
    __attribute__((naked, noinline)) uint64_t crash_call(uint64_t fw_cr3 __attribute__((unused))) {
        __asm__ volatile(
            "pushfq; cli; push %rbx; push %r12; push %r13; push %r14;"
            "mov %rsp,%rbx; mov %cr3,%r12; mov %cr0,%r13; mov %cr4,%r14;"
            "mov %r13,%rax; and $-13,%rax; or $2,%rax; mov %rax,%cr0;"
            "mov %r14,%rax; or $0x200,%rax; mov %rax,%cr4;"
            "lea crash_stack+32768(%rip),%rsp; mov %rdi,%cr3;"
            "sub $528,%rsp; fxsave64 (%rsp); fninit;"
            "movl $0x1f80,512(%rsp); ldmxcsr 512(%rsp); cld;"
            "call crash_write_physical; fxrstor64 (%rsp); mov %r12,%cr3;"
            "mov %r14,%cr4; mov %r13,%cr0; mov %rbx,%rsp; pop %r14; pop %r13;"
            "pop %r12; pop %rbx; popfq; ret");
    }

}  // namespace

extern "C" void firmware_crash_log_bind(const struct syle_boot_info *boot) {
    g_crash_boot = boot;
}

extern "C" void firmware_save_crash_log(void) {
    if (!g_crash_boot || g_crash_boot->size != sizeof(*g_crash_boot) || !g_crash_boot->crash_set_variable)
        return;
    const size_t n = krnl::diag::log::copy_ring(g_crash_record.payload, sizeof(g_crash_record.payload));
    __builtin_memcpy(g_crash_record.magic, "SYLELOG1", 8);
    g_crash_record.sequence = 1u;
    g_crash_record.length = static_cast<uint32_t>(n);
    __builtin_memcpy(g_crash_guid, g_crash_boot->crash_esp_guid, sizeof(g_crash_guid));
    g_crash_entry = g_crash_boot->crash_set_variable;
    const uint64_t status = crash_call(g_crash_boot->inherited_cr3);
    krnl::diag::log::text("EFI.CRASH_VARIABLE status=");
    krnl::diag::log::hex(status);
}
