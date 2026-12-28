// Host model for the N21 EPT fixture. The linked payload is copied, never run.
#include "../../experiments/smp/smp_ept.h"
#include "../../include/krnl/mem.hpp"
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
    krnl::ptr<std::byte> view(hpa addr) noexcept {
        const auto id = addr.val / 4096;
        assert(id && id <= capacity && used[id - 1]);
        return krnl::ptr<std::byte>(reinterpret_cast<uintptr_t>(pages[id - 1]));
    }
    bool free(hpa addr) noexcept {
        (void)view(addr);
        used[addr.val / 4096 - 1] = false;
        return true;
    }
    namespace pgt {
        bool is_wb(hpa addr) noexcept { return addr.val / 4096 != fail_mapping; }
    }
}

extern "C" uint64_t pmm_alloc_page_below(uint64_t max) {
    assert(max == (UINT64_C(1) << 32));
    for (unsigned id = 1; id <= capacity; ++id) {
        if (used[id - 1]) continue;
        if (id == fail_alloc) return 0;
        used[id - 1] = true;
        return id * 4096;
    }
    return 0;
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
