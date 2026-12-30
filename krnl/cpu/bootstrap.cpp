#include "../../include/krnl/smp_cpu.h"

#include <cstddef>
extern "C" {
    extern const uint32_t smp_pm_offset, smp_lm_offset;
    extern void smp_ipi_entry(void);
    extern void smp_tlb_ipi_entry(void);
    extern void krnl_cpu_tlb_ipi_handle(void) __attribute__((weak));
    extern const uintptr_t smp_exception_stubs[33];
    void smp_load_gdt(const void *);
}

static bool canonical(uint64_t x) noexcept {
    return x <= UINT64_C(0x7fffffffffff) || x >= UINT64_C(0xffff800000000000);
}

static void put(unsigned char *p, uint64_t x, unsigned bytes) noexcept {
    for (unsigned i = 0; i < bytes; i++)
        p[i] = (unsigned char)(x >> (8 * i));
}

extern "C" bool smp_bootstrap_prepare(void *page, uint64_t physical, uint64_t cr3, uint64_t stack_top,
                                      void (*entry)(void *), void *context) {
    size_t size = (size_t)(smp_trampoline_end - smp_trampoline_start);
    uint64_t pc = (uint64_t)(uintptr_t)entry;
    if (!page || ((uintptr_t)page & 4095) || !physical || (physical & 4095) || physical > 0xff000 || !cr3 ||
        (cr3 & 4095) || cr3 >= UINT64_C(0x100000000) || !pc || pc >= UINT64_C(0x100000000) || !canonical(stack_top) ||
        stack_top < 32 || !canonical(stack_top - 32) || !canonical((uint64_t)(uintptr_t)context) || size > 4096 ||
        size < 0x260 || smp_pm_offset >= size || smp_lm_offset >= size)
        return false;
    auto *p = static_cast<unsigned char *>(page);
    for (size_t i = 0; i < 4096; i++)
        p[i] = i < size ? smp_trampoline_start[i] : 0;
    put(p + 0x200, cr3, 4);
    put(p + 0x208, stack_top, 8);
    put(p + 0x210, pc, 8);
    put(p + 0x218, (uint64_t)(uintptr_t)context, 8);
    put(p + 0x222, physical + 0x240, 4);
    put(p + 0x226, physical + smp_pm_offset, 4);
    put(p + 0x22c, physical + smp_lm_offset, 4);
    /* BSP must publish all other config before sending SIPI as well. */
    __atomic_thread_fence(__ATOMIC_RELEASE);
    return true;
}

extern "C" bool smp_bootstrap_prepare_many(void *page, uint64_t physical, uint64_t cr3, void (*entry)(void *),
                                           const struct smp_cpu_boot *cpus, unsigned count) {
    static_assert(0x280 + 24 * HOST_AP_LIMIT <= 4096, "AP records exceed SIPI page");
    if (!cpus || !count || count > HOST_AP_LIMIT)
        return false;
    for (unsigned i = 0; i < count; i++) {
        uint64_t stack = cpus[i].stack_top;
        if (cpus[i].apic_id == UINT32_MAX || stack < 32 || !canonical(stack) || !canonical(stack - 32) ||
            !canonical((uintptr_t)cpus[i].context))
            return false;
        for (unsigned j = 0; j < i; j++)
            if (cpus[i].apic_id == cpus[j].apic_id || stack == cpus[j].stack_top)
                return false;
    }
    if (!smp_bootstrap_prepare(page, physical, cr3, cpus[0].stack_top, entry, cpus[0].context))
        return false;
    auto *p = static_cast<unsigned char *>(page);
    put(p + 0x204, count, 4);
    for (unsigned i = 0; i < count; i++) {
        unsigned char *record = p + 0x280 + 24 * i;
        put(record, cpus[i].apic_id, 4);
        put(record + 8, cpus[i].stack_top, 8);
        put(record + 16, (uintptr_t)cpus[i].context, 8);
    }
    __atomic_thread_fence(__ATOMIC_RELEASE);
    return true;
}

struct __attribute__((packed)) smp_table_ptr {
        uint16_t limit;
        uint64_t base;
};

struct __attribute__((packed)) smp_gate {
        uint16_t low, selector;
        uint8_t ist, flags;
        uint16_t mid;
        uint32_t high, reserved;
};

struct __attribute__((packed)) smp_tss {
        uint32_t reserved0;
        uint64_t rsp[3], reserved1, ist[7], reserved2;
        uint16_t reserved3, iomap;
};

static_assert(sizeof(struct smp_tss) == 104, "x86-64 TSS size");

struct smp_cpu_local {
        alignas(16) struct smp_gate idt[256];
        alignas(16) uint64_t gdt[5];
        struct smp_tss tss;
        alignas(16) unsigned char ist[32768], df_ist[16384], nmi_ist[16384], ipi_ist[16384];
        struct smp_cpu_fault *fault;
        void (*ipi_handler)(void *);
        void *ipi_context;
        volatile uint64_t vmx_fault_rip;
};
static struct smp_cpu_local ap_cpus[HOST_AP_LIMIT];

static struct smp_cpu_local *current_ap(void) {
    struct smp_table_ptr gdt;
    __asm__ volatile("sgdt %0" : "=m"(gdt));
    for (unsigned i = 0; i < HOST_AP_LIMIT; i++)
        if (gdt.base == (uintptr_t)ap_cpus[i].gdt)
            return &ap_cpus[i];
    return 0;
}

extern "C" volatile uint64_t *smp_cpu_vmx_fault_slot(void) {
    struct smp_cpu_local *cpu = current_ap();
    return cpu ? &cpu->vmx_fault_rip : 0;
}

extern "C" void smp_cpu_init(struct smp_cpu_fault *fault) {
    smp_cpu_init_at(0, fault);
}

extern "C" void smp_cpu_init_at(unsigned slot, struct smp_cpu_fault *fault) {
    __asm__ volatile("cli" ::: "memory");
    if (slot >= HOST_AP_LIMIT)
        for (;;)
            __asm__ volatile("hlt");
    struct smp_cpu_local *cpu = &ap_cpus[slot];
    cpu->fault = fault;
    /* LTR can set the busy bit in this CPU's own GDT. */
    cpu->tss = {};
    cpu->tss.ist[0] = (uintptr_t)(cpu->ist + sizeof cpu->ist);
    cpu->tss.ist[1] = (uintptr_t)(cpu->df_ist + sizeof cpu->df_ist);
    cpu->tss.ist[2] = (uintptr_t)(cpu->nmi_ist + sizeof cpu->nmi_ist);
    cpu->tss.ist[3] = (uintptr_t)(cpu->ipi_ist + sizeof cpu->ipi_ist);
    cpu->tss.iomap = sizeof cpu->tss;
    uint64_t base = (uintptr_t)&cpu->tss, limit = sizeof cpu->tss - 1;
    cpu->gdt[0] = 0;
    cpu->gdt[1] = UINT64_C(0x00af9b000000ffff);
    cpu->gdt[2] = UINT64_C(0x00cf93000000ffff);
    cpu->gdt[3] = limit | ((base & 0xffffff) << 16) | (UINT64_C(0x89) << 40) | (((base >> 24) & 255) << 56);
    cpu->gdt[4] = base >> 32;
    for (unsigned i = 0; i < 256; i++) {
        uint64_t a = smp_exception_stubs[i < 32 ? i : 32];
        cpu->idt[i] = {static_cast<uint16_t>(a & 0xffffu),
                       8u,
                       static_cast<uint8_t>(i == 8u ? 2u : (i == 2u ? 3u : 1u)),
                       0x8e,
                       static_cast<uint16_t>((a >> 16u) & 0xffffu),
                       static_cast<uint32_t>(a >> 32u),
                       0u};
    }
    {
        const uint64_t tlb_a = reinterpret_cast<uintptr_t>(smp_tlb_ipi_entry);
        cpu->idt[0x41] = {static_cast<uint16_t>(tlb_a & 0xffffu),
                          8u,
                          4u,
                          0x8e,
                          static_cast<uint16_t>((tlb_a >> 16u) & 0xffffu),
                          static_cast<uint32_t>(tlb_a >> 32u),
                          0u};
    }
    struct smp_table_ptr gdtr{static_cast<uint16_t>(sizeof cpu->gdt - 1u), reinterpret_cast<uintptr_t>(cpu->gdt)};
    struct smp_table_ptr idtr{static_cast<uint16_t>(sizeof cpu->idt - 1u), reinterpret_cast<uintptr_t>(cpu->idt)};
    smp_load_gdt(&gdtr);
    uint16_t tr = 0x18;
    __asm__ volatile("ltr %0" ::"r"(tr) : "memory");
    __asm__ volatile("lidt %0" ::"m"(idtr) : "memory");
}

extern "C" __attribute__((noreturn)) void smp_cpu_fault_publish(uint64_t vector, uint64_t error, uint64_t rip,
                                                                uint64_t cr2) {
    /* No firmware, console, locks or allocation. Never return to bad state. */
    struct smp_cpu_local *cpu = current_ap();
    if (cpu && cpu->fault) {
        cpu->fault->vector = vector;
        cpu->fault->error = error;
        cpu->fault->rip = rip;
        cpu->fault->cr2 = cr2;
        __atomic_store_n(&cpu->fault->valid, 1, __ATOMIC_RELEASE);
    }
    for (;;)
        __asm__ volatile("cli; hlt" ::: "memory");
}

extern "C" void smp_cpu_set_ipi(void (*handler)(void *), void *context) {
    struct smp_cpu_local *cpu = current_ap();
    if (!cpu)
        smp_cpu_fault_publish(0x40, 0, 0, 0);
    /* The AP installs its own gate with IF clear. */
    cpu->ipi_context = context;
    cpu->ipi_handler = handler;
    __asm__ volatile("" ::: "memory");
    uint64_t a = (uintptr_t)smp_ipi_entry;
    cpu->idt[0x40] = {static_cast<uint16_t>(a & 0xffffu), 8u, 4u, 0x8e, static_cast<uint16_t>((a >> 16u) & 0xffffu),
                      static_cast<uint32_t>(a >> 32u),    0u};
    __asm__ volatile("" ::: "memory");
}

struct smp_bsp_ipi_ctrl {
        void (*handler)(void *);
        void *context;
};
static struct smp_bsp_ipi_ctrl bsp_ipi_ctrl;

extern "C" void smp_cpu_set_bsp_ipi(void (*handler)(void *), void *context) {
    __atomic_store_n(&bsp_ipi_ctrl.context, context, __ATOMIC_RELEASE);
    __atomic_store_n(&bsp_ipi_ctrl.handler, handler, __ATOMIC_RELEASE);
}

extern "C" void smp_cpu_ipi_dispatch(void) {
    struct smp_cpu_local *cpu = current_ap();
    if (cpu) {
        if (!cpu->ipi_handler)
            smp_cpu_fault_publish(0x40, 0, 0, 0);
        cpu->ipi_handler(cpu->ipi_context);
        return;
    }
    void (*fn)(void *) = __atomic_load_n(&bsp_ipi_ctrl.handler, __ATOMIC_ACQUIRE);
    if (!fn)
        return;
    fn(__atomic_load_n(&bsp_ipi_ctrl.context, __ATOMIC_ACQUIRE));
}

extern "C" void smp_cpu_tlb_ipi_dispatch(void) {
    if (krnl_cpu_tlb_ipi_handle)
        krnl_cpu_tlb_ipi_handle();
}
