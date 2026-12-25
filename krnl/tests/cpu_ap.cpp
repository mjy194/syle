#include <cassert>
#include <cstdio>
#include <cstring>

#include "../../include/krnl/cpu.hpp"

namespace {
    alignas(4096) std::byte image[4096]{};
    uint64_t descriptor[]{2, 0x8000, 0, 1, 8};
    bool sealed{}, attempted{}, fail_seal{};

    void entry(void *) {
        __builtin_trap();
    }
}  // namespace

namespace krnl::page {
    svc &ref() noexcept {
        static svc pages{};
        return pages;
    }

    uint64_t svc::root() const noexcept {
        return 0x100000;
    }

    ptr<> svc::view(krnl::mem::hpa physical) const noexcept {
        const auto pa = physical.value;
        if (pa == 0x8000)
            return ptr<>(reinterpret_cast<uintptr_t>(image));
        assert(pa == reinterpret_cast<uintptr_t>(descriptor));
        return ptr<>(pa);
    }

    bool svc::is_wb(krnl::mem::hpa physical) const noexcept {
        return physical.value == 0x8000 && !sealed;
    }

    bool svc::ap_start_attempted() const noexcept {
        return attempted;
    }

    void svc::note_ap_start() const noexcept {
        assert(sealed && !attempted);
        attempted = true;
    }

    mapping svc::map_mmio(phys_range, cache) const noexcept { __builtin_trap(); }
    ptr<> svc::mmio(uint64_t, size_t) const noexcept { __builtin_trap(); }
    ptr<> svc::mmio_wc(uint64_t, size_t) const noexcept { __builtin_trap(); }

    bool svc::prepare_smp(krnl::mem::hpa low, krnl::mem::hpa lapic) const noexcept {
        assert(!sealed && low.value == 0x8000 && lapic.value == 0xfee00000);
        assert(image[0x204] == std::byte{2} && image[0x280] == std::byte{42} && image[0x298] == std::byte{43});
        sealed = true;
        return !fail_seal;
    }
}  // namespace krnl::page

int main(int argc, char **argv) {
    using namespace krnl::cpu;
    fail_seal = argc == 2 && std::strcmp(argv[1], "seal_failure") == 0;
    auto &cpu = ref();
    syle_boot_info boot{};
    boot.memory_map = reinterpret_cast<uintptr_t>(descriptor);
    boot.memory_map_bytes = boot.descriptor_size = sizeof descriptor;
    boot.map_buffer = {boot.memory_map, sizeof descriptor};
    boot.ap_trampoline = {0x8000, 4096};
    topology top{0xfee00000, 1, {42, 43}, 3, false};
    ap_ref handles[2]{};
    void *contexts[2]{};
    auto prepare = [&] {
        return cpu.prepare_aps(boot, top, entry, contexts, 2, handles);
    };
    descriptor[0] = 7;
    assert(!prepare() && !sealed && !handles[0]);
    descriptor[0] = 2;
    assert(prepare() == !fail_seal && sealed);
    assert(!prepare());
    if (fail_seal) {
        assert(!handles[0] && !handles[1] && !cpu.ap_stack_top({0}));
    } else {
        assert(handles[0] && handles[1] && !cpu.ap_stack_top({2}));
        assert(cpu.ap_stack_top(handles[0]) != cpu.ap_stack_top(handles[1]));
        assert(cpu.start_ap(handles[0], cpu.bind_apic(0, true)) == ap_start_result::invalid && !attempted);
        uint32_t regs[1024]{};
        apic busy{krnl::ptr<volatile uint32_t>(reinterpret_cast<uintptr_t>(regs)), false};
        regs[0x20 / 4] = 7u << 24;
        regs[0xf0 / 4] = 0xa5000000;
        regs[0x80 / 4] = 0xff;
        assert(cpu.apic_id(busy) == 7 && cpu.apic_init_local(busy));
        assert(!regs[0x80 / 4] && regs[0xf0 / 4] == 0xa50001ff);
        regs[0xb0 / 4] = 1;
        cpu.apic_eoi(busy);
        assert(!regs[0xb0 / 4]);
        assert(cpu.apic_send(busy, 9, 0x40) && !cpu.apic_send(busy, 256, 0x41));
        assert(regs[0x310 / 4] == 9u << 24 && regs[0x300 / 4] == 0x40);
        regs[0x300 / 4] = 1u << 12;
        assert(cpu.start_ap(handles[0], busy) == ap_start_result::send_failed && attempted);
        assert(regs[0x310 / 4] == 9u << 24 && regs[0x300 / 4] == 1u << 12);
        assert(cpu.start_ap(handles[0], busy) == ap_start_result::invalid);
    }
    std::puts("C++ AP bootstrap, ownership, sealing and one-shot start PASS");
}
