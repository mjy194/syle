#include <cassert>
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

#include "../../include/krnl/cpu.hpp"
#include "../cpu/native.hpp"
#include "../../include/krnl/smp_cpu.h"

using namespace krnl::cpu;

namespace {
    constexpr unsigned sequence[]{0xc500, 11932, 0x8500, 239, 0x608, 239, 0x608};
    unsigned calls, fail_at, waits, stage, mode, notes;
    unsigned online_after = 1;
    bool fault_after;
    uint64_t desc[]{2, 0x8000, 0, 1, 8};
    alignas(4096) std::byte image[4096];
    uint32_t regs[1024];
    ap_ref handles[2];
    smp_cpu_boot records[2];
    smp_cpu_fault *fault;
    void (*launch)(void *);
    std::jmp_buf stop;

    void worker(void *p) {
        assert(stage == 4 && p == &handles[0]);
        stage = 5;
        if (mode == 4)
            return;
        ref().publish_online(handles[0]);
        std::longjmp(stop, 1);
    }
}  // namespace

namespace krnl::page {
    svc &ref() noexcept {
        static svc pages;
        return pages;
    }

    uint64_t svc::root() const noexcept {
        return 0x100000;
    }

    ptr<> svc::view(krnl::mem::hpa physical) const noexcept {
        const auto pa = physical.value;
        assert(pa == 0x8000 || pa == reinterpret_cast<uintptr_t>(desc));
        return ptr<>(pa == 0x8000 ? reinterpret_cast<uintptr_t>(image) : pa);
    }

    bool svc::is_wb(krnl::mem::hpa physical) const noexcept {
        return physical.value == 0x8000;
    }

    bool svc::ap_start_attempted() const noexcept {
        return notes != 0;
    }

    void svc::note_ap_start() const noexcept {
        ++notes;
    }

    bool svc::prepare_smp(krnl::mem::hpa low, krnl::mem::hpa lapic) const noexcept {
        assert(launch && low.value == 0x8000 && lapic.value == 0xfee00000 && !handles[0]);
        return mode != 2;
    }
}  // namespace krnl::page

extern "C" bool smp_bootstrap_prepare_many(void *page, uint64_t low, uint64_t root, void (*entry)(void *),
                                           const smp_cpu_boot *cpus, unsigned n) {
    assert(!launch && page == image && low == 0x8000 && root == 0x100000 && n == 2);
    launch = entry;
    for (unsigned i = 0; i < n; ++i) {
        records[i] = cpus[i];
        assert(cpus[i].apic_id == 42 + i && !(cpus[i].stack_top & 15));
    }
    assert(records[0].stack_top != records[1].stack_top);
    return mode != 1;
}

extern "C" void smp_cpu_init_at(unsigned slot, smp_cpu_fault *f) {
    assert(slot == 0 && !f->valid && !stage);
    fault = f;
    stage = 1;
}

extern "C" void smp_cpu_set_ipi(void (*fn)(void *), void *p) {
    assert(fn == worker && p == handles);
    stage = 6;
}

namespace krnl::cpu {
    svc &ref() noexcept {
        static svc instance;
        return instance;
    }

    void native::prepare_local_cpu() noexcept {
        assert(stage == 1);
        stage = 2;
    }

    [[noreturn]] void native::halt_cpu() noexcept {
        std::longjmp(stop, 2);
    }

    bool svc::apic_init_local(const apic &a) const noexcept {
        assert(stage == 2 && a.x2apic == (mode == 5));
        stage = 3;
        return true;
    }

    uint32_t svc::apic_id(const apic &) const noexcept {
        assert(stage == 3);
        stage = 4;
        return mode == 3 ? 99 : 42;
    }

    bool svc::apic_send(const apic &a, uint32_t target, uint32_t cmd) const noexcept {
        assert(notes == 1 && a.x2apic == (mode == 5) && target == 42 && calls < 7 && !(calls & 1) &&
               cmd == sequence[calls]);
        return ++calls != fail_at;
    }

    bool native::boot_delay(unsigned ticks) noexcept {
        if (calls < 7)
            assert((calls & 1) && ticks == sequence[calls]);
        else {
            assert(ticks == 1193);
            ++waits;
            if (fault_after || waits == online_after) {
                const int receipt = setjmp(stop);
                if (!receipt)
                    launch(records[0].context);
                assert(receipt == (fault_after ? 2 : 1));
                assert(stage == (mode == 3 ? 4u : 5u));
                if (fault_after) {
                    fault->vector = 13;
                    fault->error = 7;
                    fault->rip = 0x1234;
                    fault->cr2 = 0x5678;
                    __atomic_store_n(&fault->valid, 1, __ATOMIC_RELEASE);
                }
            }
        }
        return ++calls != fail_at;
    }
}  // namespace krnl::cpu

int main(int argc, char **argv) {
    assert(argc == 3);
    mode = std::atoi(argv[1]);
    fail_at = std::atoi(argv[2]);
    auto &cpu = ref();
    topology top{0xfee00000, 1, {42, 43}, 3, mode == 5};
    syle_boot_info boot{};
    boot.memory_map = reinterpret_cast<uintptr_t>(desc);
    boot.memory_map_bytes = boot.descriptor_size = sizeof desc;
    boot.map_buffer = {boot.memory_map, sizeof desc};
    boot.ap_trampoline = {0x8000, 4096};
    void *contexts[]{handles, handles + 1};
    auto prepare = [&](unsigned n) {
        return cpu.prepare_aps(boot, top, worker, contexts, n, handles);
    };
    assert(!prepare(0) && !prepare(3));
    for (auto low : {0ull, 0x8001ull, 0x100000ull, ~0ull}) {
        boot.ap_trampoline.base = low;
        assert(!prepare(2));
    }
    boot.ap_trampoline.base = 0x8000;
    desc[4] = 0x20008;
    assert(!prepare(2));
    desc[4] = 8;
    top.ap_ids[0] = UINT32_MAX;
    assert(!prepare(2));
    top.ap_ids[0] = 42;
    top.ap_ids[1] = 42;
    assert(!prepare(2));
    top.ap_ids[1] = 43;
    const bool ok = prepare(2);
    assert(ok == (mode != 1 && mode != 2) && !prepare(2));
    if (!ok) {
        assert(!handles[0] && !handles[1] && !notes);
        return 0;
    }
    for (unsigned i = 0; i < 2; ++i)
        assert(cpu.ap_stack_top(handles[i]) == records[i].stack_top);
    apic a{krnl::ptr<volatile uint32_t>(reinterpret_cast<uintptr_t>(regs)), top.x2apic};
    assert(cpu.start_ap(handles[0], {}) == ap_start_result::invalid && !notes);
    if (mode == 6)
        online_after = 2000;
    if (mode == 7)
        online_after = 0;
    if (mode == 3 || mode == 4) {
        fault_after = true;
        online_after = 0;
    }
    if (fail_at == 8)
        online_after = 0;
    auto result = cpu.start_ap(handles[0], a);
    assert(notes == 1 && cpu.start_ap(handles[0], a) == ap_start_result::invalid && notes == 1);
    if (fail_at && fail_at <= 7)
        assert(result == ap_start_result::send_failed && calls == fail_at && !waits);
    else if (fail_at == 8 || fault_after || mode == 7)
        assert(result == ap_start_result::wait_failed && waits == (mode == 7 ? 2000u : 1u));
    else
        assert(result == ap_start_result::started && waits == online_after && cpu.ap_online(handles[0]));
    assert(!cpu.ap_online(handles[1]));
    ap_fault out{99};
    assert(!cpu.read_ap_fault(handles[1], out) && out.vector == 99);
    if (fault_after) {
        assert(!cpu.ap_online(handles[0]) && cpu.read_ap_fault(handles[0], out) && out.vector == 13 && out.error == 7 &&
               out.rip == 0x1234 && out.cr2 == 0x5678);
    }
    cpu.set_ipi_handler(worker, handles);
    assert(stage == 6);
}
