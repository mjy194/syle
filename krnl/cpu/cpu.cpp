#include "../../include/krnl/cpu.hpp"

#include "../../include/syle/host_cpu.h"
#ifdef SYLE_HOST_SMP
#include "ap_native.hpp"
#endif

namespace krnl::cpu {

    namespace {
        constinit svc g_service{};
    }
#ifdef SYLE_HOST_SMP
    namespace native {
        void prepare_local_cpu() noexcept {
            uint64_t cr0 = 0u, cr4 = 0u;
            __asm__ volatile("mov %%cr0,%0" : "=r"(cr0));
            __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
            cr0 |= UINT64_C(0x20);
            cr4 |= UINT64_C(0x600);
            __asm__ volatile("mov %0,%%cr0; mov %1,%%cr4" : : "r"(cr0), "r"(cr4) : "memory");
        }

        [[noreturn]] void halt_cpu() noexcept {
            for (;;)
                __asm__ volatile("cli; hlt" ::: "memory");
        }

        // xAPIC register offsets correspond to x2APIC MSR 0x800 + offset/16.
        static uint32_t read_local(const apic &a, unsigned offset) noexcept {
            if (!a.x2apic)
                return a.registers.get()[offset / 4];
            uint32_t lo, hi;
            __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0x800u + offset / 16) : "memory");
            return lo;
        }

        bool prepare_ipi(const apic &a) noexcept {
            const auto max = (read_local(a, 0x30) >> 16) & 255u;
            if (max < 5 || max > 6)
                return false;
            // Only the fixed worker vector has a normal interrupt gate on this AP.
            for (unsigned i = 0; i <= max; ++i) {
                const auto offset = i == 6 ? 0x2f0u : 0x320u + i * 16;
                const auto masked = read_local(a, offset) | (1u << 16);
                if (a.x2apic)
                    __asm__ volatile("wrmsr" :: "c"(0x800u + offset / 16), "a"(masked), "d"(0u) : "memory");
                else
                    a.registers.get()[offset / 4] = masked;
            }
            return true;
        }

        bool acknowledge_ipi(const apic &a) noexcept {
            if (!(read_local(a, 0x120) & 1u))
                return false;
            ref().apic_eoi(a);
            return !(read_local(a, 0x120) & 1u);
        }

        void wait_ipi() noexcept {
            __asm__ volatile("sti; hlt; cli" ::: "memory");
        }

        static uint64_t tsc_hz() noexcept {
            uint32_t a = 0u, b = 0u, c = 0u, d = 0u;
            __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0u), "c"(0u));
            const uint32_t max_basic = a;
            __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000000u), "c"(0u));
            if (a < 0x80000007u)
                return 0u;
            __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000007u), "c"(0u));
            if ((d & (1u << 8u)) == 0u)
                return 0u;
            if (max_basic >= 0x15u) {
                __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x15u), "c"(0u));
                if (a && b && c)
                    return (static_cast<uint64_t>(c) * b) / a;
            }
            if (max_basic >= 0x16u) {
                __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x16u), "c"(0u));
                if (a & 0xffffu)
                    return static_cast<uint64_t>(a & 0xffffu) * UINT64_C(1000000);
            }
            return 0u;
        }

        static uint64_t rdtsc() noexcept {
            uint32_t lo = 0u, hi = 0u;
            __asm__ volatile("lfence; rdtsc" : "=a"(lo), "=d"(hi) : : "memory");
            return (static_cast<uint64_t>(hi) << 32u) | lo;
        }

        bool boot_delay(unsigned ticks) noexcept {
            static uint64_t cached_hz{};
            static bool probed{};
            if (!probed) {
                cached_hz = tsc_hz();
                probed = true;
            }
            if (cached_hz >= UINT64_C(10000000)) {
                uint64_t wait = (static_cast<uint64_t>(ticks) * (cached_hz / 1000u)) / 1193u;
                if (!wait)
                    wait = 1u;
                const uint64_t start = rdtsc();
                while (rdtsc() - start < wait)
                    __asm__ volatile("pause");
                return true;
            }
            uint8_t old = 0u;
            __asm__ volatile("inb %1,%0" : "=a"(old) : "Nd"(static_cast<uint16_t>(0x61)));
            auto out8 = [](uint16_t port, uint8_t value) noexcept {
                __asm__ volatile("outb %0,%1" : : "a"(value), "Nd"(port));
            };
            auto in8 = [](uint16_t port) noexcept {
                uint8_t value = 0u;
                __asm__ volatile("inb %1,%0" : "=a"(value) : "Nd"(port));
                return value;
            };
            out8(0x61u, old & ~3u);
            out8(0x43u, 0xb0u);
            out8(0x42u, static_cast<uint8_t>(ticks));
            out8(0x42u, static_cast<uint8_t>(ticks >> 8u));
            out8(0x61u, static_cast<uint8_t>((old & ~2u) | 1u));
            bool done = false;
            for (unsigned i = 0u; i < 10000000u; ++i) {
                if (in8(0x61u) & 0x20u) {
                    done = true;
                    break;
                }
                __asm__ volatile("pause");
            }
            out8(0x61u, old);
            return done;
        }
    }  // namespace native
#endif

    svc &ref() noexcept {
        return g_service;
    }

    apic svc::bind_apic(uint64_t physical, bool x2apic) const noexcept {
        if (x2apic)
            return {{}, true};
        const auto registers = page::ref().mmio(physical & ~UINT64_C(0xfff), 4096u);
        return {krnl::ptr<volatile uint32_t>(reinterpret_cast<uintptr_t>(registers.get())), x2apic};
    }

    uint64_t svc::apic_base() const noexcept {
        uint32_t lo = 0u, hi = 0u;
        __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(UINT32_C(0x1b)));
        return (static_cast<uint64_t>(hi) << 32u) | lo;
    }

    uint32_t svc::boot_id(bool x2apic) const noexcept {
        if (x2apic) {
            uint32_t lo = 0u, hi = 0u;
            __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(UINT32_C(0x802)));
            return lo;
        }
        uint32_t eax = 0u, ebx = 0u, ecx = 0u, edx = 0u;
        __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
        return ebx >> 24u;
    }

    uint32_t svc::current_id() const noexcept {
        return boot_id((apic_base() & (1u << 10)) != 0);
    }

    uint32_t svc::apic_id(const apic &device) const noexcept {
        if (device.x2apic) {
            uint32_t lo = 0u, hi = 0u;
            __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(UINT32_C(0x802)));
            return lo;
        }
        return device ? (device.registers.get()[0x20u / 4u] >> 24u) : 0u;
    }

    void svc::apic_eoi(const apic &device) const noexcept {
        if (!device)
            return;
        if (device.x2apic) {
            __asm__ volatile("wrmsr" : : "c"(UINT32_C(0x80b)), "a"(0u), "d"(0u) : "memory");
        } else {
            device.registers.get()[0xb0u / 4u] = 0u;
        }
    }

    bool svc::apic_init_local(const apic &device) const noexcept {
        if (!device)
            return false;
        if (device.x2apic) {
            uint32_t lo = 0u, hi = 0u;
            __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(UINT32_C(0x1b)));
            uint64_t base = (static_cast<uint64_t>(hi) << 32u) | lo;
            if ((base & (UINT64_C(1) << 10u)) == 0u) {
                base |= (UINT64_C(1) << 10u) | (UINT64_C(1) << 11u);
                __asm__ volatile("wrmsr"
                                 :
                                 : "c"(UINT32_C(0x1b)), "a"(static_cast<uint32_t>(base)),
                                   "d"(static_cast<uint32_t>(base >> 32u))
                                 : "memory");
            }
            __asm__ volatile("wrmsr" : : "c"(UINT32_C(0x808)), "a"(0u), "d"(0u) : "memory");
            uint64_t svr = 0u;
            __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(UINT32_C(0x80f)));
            svr = (static_cast<uint64_t>(hi) << 32u) | lo;
            svr = (svr & ~UINT64_C(0x1ff)) | UINT64_C(0x1ff);
            __asm__ volatile("wrmsr"
                             :
                             : "c"(UINT32_C(0x80f)), "a"(static_cast<uint32_t>(svr)),
                               "d"(static_cast<uint32_t>(svr >> 32u))
                             : "memory");
        } else {
            device.registers.get()[0x80u / 4u] = 0u;
            device.registers.get()[0xf0u / 4u] = (device.registers.get()[0xf0u / 4u] & ~UINT32_C(0x1ff)) | 0x1ffu;
        }
        return true;
    }

    bool svc::apic_send(const apic &device, uint32_t target, uint32_t command) const noexcept {
        if (!device || (!device.x2apic && target > 255u))
            return false;
        if (device.x2apic) {
            __asm__ volatile("mfence" ::: "memory");
            const uint64_t icr = (static_cast<uint64_t>(target) << 32u) | command;
            __asm__ volatile("wrmsr"
                             :
                             : "c"(UINT32_C(0x830)), "a"(static_cast<uint32_t>(icr)),
                               "d"(static_cast<uint32_t>(icr >> 32u))
                             : "memory");
            return true;
        }
        unsigned i = 0u;
        for (; i < 10000000u && (device.registers.get()[0x300u / 4u] & (1u << 12u)); ++i)
            __asm__ volatile("pause");
        if (i == 10000000u)
            return false;
        device.registers.get()[0x310u / 4u] = target << 24u;
        device.registers.get()[0x300u / 4u] = command;
        for (i = 0u; i < 10000000u && (device.registers.get()[0x300u / 4u] & (1u << 12u)); ++i)
            __asm__ volatile("pause");
        return i < 10000000u;
    }

}  // namespace krnl::cpu
