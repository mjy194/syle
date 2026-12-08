/* Legacy privileged cache adapter, also linked by the formal M2 target.
 * The build macro retains its historical fixture name. Runtime identification
 * allows bare metal and KVM; this gate alone does not establish cache-domain
 * ownership, device coherency or cross-CPU maintenance coverage. */
#include <stdbool.h>
#include <stdint.h>

#ifndef SYLE_CACHE_KVM_FIXTURE
#error "Only compile after scoped KVM fixture admission"
#endif

extern "C" {
bool fwb_kvm_environment(void);
bool fwb_cache_allowed(void);
bool fwb_kvm_maintain(void);
}

namespace {

void cpuid(uint32_t leaf, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) noexcept {
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(0) : "memory");
}

}  // namespace

bool fwb_kvm_environment(void) {
    uint32_t a = 0, b = 0, c = 0, d = 0;
    uint16_t cs = 0;
    uint64_t flags = 0;
    __asm__ volatile("mov %%cs,%0" : "=r"(cs));
    __asm__ volatile("pushfq; pop %0" : "=r"(flags));
    if ((cs & 3u) || (flags & 512u))
        return false;
    cpuid(1, &a, &b, &c, &d);
    if (!(c & (1u << 31)))
        return false;
    /* QEMU/KVM with Hv leaves uses 0x40000100; without Hv leaves it uses 0x40000000. */
    cpuid(0x40000100u, &a, &b, &c, &d);
    if (a >= 0x40000101u && a < 0x40000200u && b == 0x4b4d564bu && c == 0x564b4d56u && d == 0x4du)
        return true;
    cpuid(0x40000000u, &a, &b, &c, &d);
    return a >= 0x40000001u && a < 0x40000100u && b == 0x4b4d564bu && c == 0x564b4d56u && d == 0x4du;
}

bool fwb_cache_allowed(void) {
    uint32_t a = 0, b = 0, c = 0, d = 0;
    uint16_t cs = 0;
    uint64_t flags = 0;
    __asm__ volatile("mov %%cs,%0" : "=r"(cs));
    __asm__ volatile("pushfq; pop %0" : "=r"(flags));
    if ((cs & 3u) || (flags & 512u))
        return false;
    cpuid(1, &a, &b, &c, &d);
    if (!(c & (1u << 31)))
        return true; /* Bare-metal CPL0 with IF=0. */
    return fwb_kvm_environment();
}

bool fwb_kvm_maintain(void) {
    if (!fwb_cache_allowed())
        return false;
    /* x86-64 CPL0 WBINVD has no memory operand and no optional CPUID feature.
     * In nested KVM the outer KVM owns its physical effect; on bare metal CPL0
     * executes native cache maintenance directly. */
    __asm__ volatile("mfence; wbinvd; mfence" : : : "memory");
    return true;
}
