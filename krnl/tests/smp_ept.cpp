// Host model for the N21 EPT fixture. The linked payload is copied, never run.
#include "../../experiments/smp/smp_ept.h"
#include "../../include/krnl/page.hpp"
#include "../../include/syle/host_log.h"
#include "../../hvpp/hv/vmx/mtrr_memory.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>

namespace {
    constexpr unsigned capacity = 15;
    alignas(4096) std::byte pages[capacity][4096];
    bool used[capacity];
    unsigned fail_alloc, fail_mapping, fail_mtrr;
}

void panic(const char *) { std::abort(); }

namespace krnl::mem {
    svc &ref() noexcept { static svc service; return service; }
    krnl::ptr<std::byte> svc::view(hpa addr) const noexcept {
        const auto id = addr.value / 4096;
        assert(id && id <= capacity && used[id - 1]);
        return krnl::ptr<std::byte>(reinterpret_cast<uintptr_t>(pages[id - 1]));
    }
    page svc::alloc(zone z) const noexcept {
        assert(z.min == 0 && z.max == (UINT64_C(1) << 32));
        for (unsigned id = 1; id <= capacity; ++id) {
            if (used[id - 1]) continue;
            if (id == fail_alloc) return {};
            used[id - 1] = true;
            const hpa addr{id * 4096};
            return {addr, view(addr)};
        }
        return {};
    }
    bool svc::release(uint64_t addr) const noexcept {
        (void)view(addr);
        used[addr / 4096 - 1] = false;
        return true;
    }
    bool svc::release(page &p) const noexcept {
        if (!release(p.physical.value)) return false;
        p = {};
        return true;
    }
}

namespace krnl::page {
    svc &ref() noexcept { static svc service; return service; }
    bool svc::is_wb(krnl::mem::hpa addr) const noexcept { return addr.value / 4096 != fail_mapping; }
}

bool syle::vmx::mtrr_snapshot::is_current_wb_page(uint64_t addr) noexcept {
    return addr / 4096 != fail_mtrr;
}

int main() {
    smp_ept f{};
    unsigned *faults[] = {&fail_alloc, &fail_mapping, &fail_mtrr};
    for (auto *fault : faults) {
        for (unsigned i = 1; i <= capacity; ++i) {
            *fault = i;
            assert(!smp_ept_prepare(&f) && !f.eptp);
            for (bool live : used) assert(!live);
            *fault = 0;
            assert(smp_ept_prepare(&f));
            assert(smp_ept_replace_data(&f) && !smp_ept_replace_data(&f));
            assert(smp_ept_select_data(&f, 0));
            smp_ept_release(&f);
            for (bool live : used) assert(!live);
        }
    }
    assert(smp_ept_prepare_running(&f));
    uint64_t old = 42;
    assert(!smp_ept_heartbeat(&f, &old) && old == 42);
    assert(smp_ept_stop(&f));
    smp_ept_release(&f);
    for (bool live : used) assert(!live);
    std::puts("SMP EPT: allocation and cache rejection, rollback, reuse, mapping and stop PASS");
}
