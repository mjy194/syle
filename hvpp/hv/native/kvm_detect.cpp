#include <stdbool.h>
#include <stdint.h>

extern "C" bool fwb_kvm_environment(void);

namespace {

    void cpuid_leaf(uint32_t leaf, uint32_t &a, uint32_t &b, uint32_t &c, uint32_t &d) noexcept {
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(leaf), "c"(0) : "memory");
    }

}  // namespace

extern "C" bool fwb_kvm_environment(void) {
    uint32_t a = 0, b = 0, c = 0, d = 0;
    uint16_t cs = 0;
    uint64_t flags = 0;
    __asm__ volatile("mov %%cs,%0" : "=r"(cs));
    __asm__ volatile("pushfq; pop %0" : "=r"(flags));
    if ((cs & 3u) || (flags & 512u))
        return false;
    cpuid_leaf(1u, a, b, c, d);
    if (!(c & (1u << 31)))
        return false;
    /* QEMU/KVM with Hyper-V leaves exposes KVM at 0x40000100; otherwise 0x40000000. */
    cpuid_leaf(0x40000100u, a, b, c, d);
    if (a >= 0x40000101u && a < 0x40000200u && b == 0x4b4d564bu && c == 0x564b4d56u && d == 0x4du)
        return true;
    cpuid_leaf(0x40000000u, a, b, c, d);
    return a >= 0x40000001u && a < 0x40000100u && b == 0x4b4d564bu && c == 0x564b4d56u && d == 0x4du;
}
