#include <cassert>
#include <cstdio>
#include <cstring>

#include "../hv/vmx/pcpu.hpp"
#include "../hv/vmx/pcpu_legacy_test.hpp"

namespace {
    struct machine {
            alignas(4096) unsigned char bytes[2][4096]{};
            unsigned allocations{}, maps{}, writes{};
            bool live[2]{}, active{}, fail_release{};
            uint64_t next{0x100000}, guest_rip{};
    };

    struct boot_state {
            uint64_t eptp, rip, reserved;
            bool reject{};
    };

    unsigned index(uint64_t p) {
        assert(p == 0x100000 || p == 0x101000);
        return (p - 0x100000) / 4096;
    }

    bool owns(const void *p, uint64_t page) {
        return static_cast<const boot_state *>(p)->reserved == page;
    }

    bool prepare(const void *p, const lvp_caps *caps, lvp_plan *plan) {
        const auto &boot = *static_cast<const boot_state *>(p);
        assert(caps->physical_bits == 36);
        if (boot.reject)
            return false;
        *plan = {};
        plan->fields[0] = {0x201a, boot.eptp};
        plan->fields[1] = {0x681e, boot.rip};
        plan->count = 2;
        return true;
    }

    bool capture(void *, lvh_host *h) {
        *h = {};
        h->cr0 = 0x80000033;
        h->cr3 = 0x2000;
        h->cr4 = 0x2620;
        h->flags = 2;
        h->dr7 = 0x400;
        h->tr_access = 0x8b;
        h->tr_limit = 103;
        h->cs = 8;
        h->ss = 16;
        h->tr = 24;
        h->gdt_limit = 39;
        return true;
    }

    bool read(void *, uint32_t n, uint64_t *v) {
        switch (n) {
            case 0x3a:
                *v = 5;
                break;
            case 0x480:
                *v = 1ull | (4096ull << 32) | (6ull << 50) | (1ull << 55);
                break;
            case 0x48d:
            case 0x48e:
            case 0x48f:
            case 0x490:
            case 0x48b:
                *v = 0xffffffff00000000ull;
                break;
            case 0x487:
            case 0x489:
                *v = 0xffffffff;
                break;
            case 0x277:
                *v = 0x0007040600070406;
                break;
            case 0xc0000080:
                *v = 0x500;
                break;
            default:
                *v = 0;
                break;
        }
        return true;
    }

    uint64_t allocate(void *p) {
        auto &m = *static_cast<machine *>(p);
        auto page = m.next;
        m.next += 4096;
        ++m.allocations;
        m.live[index(page)] = true;
        return page;
    }

    bool release(void *p, uint64_t page) {
        auto &m = *static_cast<machine *>(p);
        if (m.fail_release)
            return false;
        assert(m.live[index(page)]);
        m.live[index(page)] = false;
        return true;
    }

    void *map(void *p, uint64_t page) {
        auto &m = *static_cast<machine *>(p);
        ++m.maps;
        return m.bytes[index(page)];
    }

    bool wb(void *, uint64_t) {
        return true;
    }

    bool on(void *p, uint64_t) {
        static_cast<machine *>(p)->active = true;
        return true;
    }

    bool clear(void *, uint64_t) {
        return true;
    }

    bool write(void *p, uint32_t field, uint64_t value) {
        auto &m = *static_cast<machine *>(p);
        ++m.writes;
        if (field == 0x681e)
            m.guest_rip = value;
        return true;
    }

    bool off(void *p) {
        static_cast<machine *>(p)->active = false;
        return true;
    }

    lvh_ops ops(machine &m) {
        return {&m, {&m, allocate, release, map, wb}, 36, true, capture, read, on, clear, clear, write, clear, off};
    }

    syle::vmx::vmx_guest_binding binding(const boot_state &b) {
        return {&b, b.eptp, owns, prepare};
    }
}  // namespace

int main(int argc, char **argv) {
    // Only the hardware implementation is linked: no OS loader or RAM layout.
    machine m;
    lvh_context c{};
    auto o = ops(m);
    boot_state first{0x80001e, 0x123450, 0x900000};
    assert(syle::vmx::pcpu_legacy_test_session::open_guest(c, &o, binding(first), 0x80000, 0x400000));
    assert(c.ready && m.guest_rip == first.rip && c.vmcs.eptp == first.eptp);
    const bool normal_only = argc == 2 && std::strcmp(argv[1], "--normal") == 0;
    if (!normal_only) {
        m.fail_release = true;
        assert(!syle::vmx::pcpu_legacy_test_session::release_vmcs(c) && c.vmcs.detached && c.vmcs.page && c.cpu.active);
        m.fail_release = false;
    }
    assert(syle::vmx::pcpu_legacy_test_session::release_vmcs(c));
    m.next = 0x101000;
    boot_state second{0xa0001e, 0xfff0, 0xb00000};
    assert(syle::vmx::pcpu_legacy_test_session::rebind_guest(c, binding(second), 0x80000, 0x400000));
    assert(c.ready && m.guest_rip == second.rip && c.vmcs.eptp == second.eptp);
    assert(syle::vmx::pcpu_legacy_test_session::close(c) && !m.live[0] && !m.live[1]);
    if (normal_only) {
        std::puts("VMX pcpu/session: normal VMXON, VMCS release/rebind, close PASS");
        return 0;
    }

    m = {};
    c = {};
    o = ops(m);
    first.reject = true;
    assert(!syle::vmx::pcpu_legacy_test_session::open_guest(c, &o, binding(first), 0x80000, 0x400000));
    assert(!m.allocations && !m.maps && !m.active);
    first.reject = false;
    first.reserved = 0x100000;
    assert(!syle::vmx::pcpu_legacy_test_session::open_guest(c, &o, binding(first), 0x80000, 0x400000));
    assert(c.quarantined && m.allocations == 1 && !m.maps && !m.active);
    assert(!syle::vmx::pcpu_legacy_test_session::close(c) && m.live[0]);  // Unknown ownership must remain quarantined.
    std::puts(
        "generic VMX binding: independent boot states/EPTs, release retry, prepare rejection and alias quarantine "
        "PASS");
    return 0;
}
