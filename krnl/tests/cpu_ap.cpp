#include <cassert>
#include <cstdio>
#include <cstring>

#include "../cpu/internal.hpp"
#include "../../include/krnl/mem.hpp"

namespace {
    alignas(4096) std::byte image[4096]{};
    uint64_t descriptor[]{2, 0x8000, 0, 1, 8};
    bool sealed{}, attempted{}, fail_seal{};

    void entry(void *) {
        __builtin_trap();
    }
}  // namespace

namespace krnl::mem {
    ptr<> view(hpa physical) noexcept {
        const auto pa = physical.val;
        if (pa == 0x8000)
            return ptr<>(reinterpret_cast<uintptr_t>(image));
        assert(pa == reinterpret_cast<uintptr_t>(descriptor));
        return ptr<>(pa);
    }

    namespace pgt {
        uint64_t root() noexcept {
            return 0x100000;
        }

        bool is_wb(hpa physical) noexcept {
            return physical.val == 0x8000 && !sealed;
        }

        ptr<> mmio(uint64_t, size_t, cache) noexcept {
            __builtin_trap();
        }

        bool ap_start_attempted() noexcept {
            return attempted;
        }

        void note_ap_start() noexcept {
            assert(sealed && !attempted);
            attempted = true;
        }

        bool prepare_smp(uint64_t low, uint64_t lapic) noexcept {
            assert(!sealed && low == 0x8000 && lapic == 0xfee00000);
            assert(image[0x204] == std::byte{2} && image[0x280] == std::byte{42} && image[0x298] == std::byte{43});
            sealed = true;
            return !fail_seal;
        }
    }  // namespace pgt
}  // namespace krnl::mem

int main(int argc, char **argv) {
    using namespace krnl::cpu;
    fail_seal = argc == 2 && std::strcmp(argv[1], "seal_failure") == 0;
    syle_boot_info boot{};
    boot.memory_map = reinterpret_cast<uintptr_t>(descriptor);
    boot.memory_map_bytes = boot.descriptor_size = sizeof descriptor;
    boot.map_buffer = {boot.memory_map, sizeof descriptor};
    boot.ap_trampoline = {0x8000, 4096};
    topology top{0xfee00000, 1, {42, 43}, 3, false};
    ap_ref handles[2]{};
    void *contexts[2]{};
    auto prepare = [&] {
        return prepare_aps(boot, top, entry, contexts, 2, handles);
    };
    descriptor[0] = 7;
    assert(!prepare() && !sealed && !handles[0]);
    descriptor[0] = 2;
    assert(prepare() == !fail_seal && sealed);
    assert(!prepare());
    if (fail_seal) {
        assert(!handles[0] && !handles[1] && !ap_stack_top({0}));
    } else {
        assert(handles[0] && handles[1] && !ap_stack_top({2}));
        assert(ap_stack_top(handles[0]) != ap_stack_top(handles[1]));
        assert(start_ap(handles[0], bind_apic(0, true)) == ap_start_result::invalid && !attempted);
        uint32_t regs[1024]{};
        apic busy{krnl::ptr<volatile uint32_t>(reinterpret_cast<uintptr_t>(regs)), false};
        regs[0x20 / 4] = 7u << 24;
        regs[0xf0 / 4] = 0xa5000000;
        regs[0x80 / 4] = 0xff;
        assert(apic_id(busy) == 7 && apic_init_local(busy));
        assert(!regs[0x80 / 4] && regs[0xf0 / 4] == 0xa50001ff);
        regs[0xb0 / 4] = 1;
        apic_eoi(busy);
        assert(!regs[0xb0 / 4]);
        assert(apic_send(busy, 9, 0x40) && !apic_send(busy, 256, 0x41));
        assert(regs[0x310 / 4] == 9u << 24 && regs[0x300 / 4] == 0x40);
        regs[0x300 / 4] = 1u << 12;
        assert(start_ap(handles[0], busy) == ap_start_result::send_failed && attempted);
        assert(regs[0x310 / 4] == 9u << 24 && regs[0x300 / 4] == 1u << 12);
        assert(start_ap(handles[0], busy) == ap_start_result::invalid);
    }
    std::puts("C++ AP bootstrap, ownership, sealing and one-shot start PASS");
}
