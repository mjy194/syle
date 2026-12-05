#include "../hv/vmx/nested/vmx_nested_glue.h"

#include <cassert>

namespace {
    nested_l1_context cpus[2]{};
    nested_l1_context *current = &cpus[0];
    unsigned clear_count, release_count;
    uint64_t cleared;

    bool clear(uint64_t page) {
        assert(current->cpu.page == page);
        assert(clear_count == release_count);
        cleared = page;
        ++clear_count;
        return true;
    }

    bool release(void *, uint64_t page) {
        assert(clear_count == release_count + 1 && cleared == page);
        ++release_count;
        return true;
    }
}

int main() {
    vmx_nested_glue_io io{};
    io.clear_vmcs = clear;
    io.release_page = release;
    io.fatal = [] { assert(false); };
    vmx_nested_glue glue{};
    glue.io = &io;
    glue.cpus = cpus;
    glue.current = &current;
    glue.cpu_count = 2;
    glue.enabled = true;

    cpus[0].cpu.page = cpus[0].composed_budget.vmcs = 0x1000;
    cpus[1].cpu.page = cpus[1].composed_budget.vmcs = 0x2000;
    cpus[0].composed_source = 0x301e;
    cpus[1].composed_source = 0x401e;
    cpus[1].entry.suspended = true;
    current = &cpus[1];
    vmx_nested_glue_drop_all(&glue, true);
    assert(clear_count == 1 && release_count == 1 && cleared == 0x1000 && current == &cpus[0]);
    assert(!cpus[0].cpu.page && !cpus[0].composed_source && !cpus[0].composed_budget.vmcs);
    assert(cpus[1].cpu.page == 0x2000 && cpus[1].composed_source == 0x401e);
    vmx_nested_glue_drop_all(&glue, false);
    assert(clear_count == 2 && release_count == 2 && cleared == 0x2000 && current == &cpus[0]);
    assert(!cpus[1].cpu.page && !cpus[1].composed_source && !cpus[1].composed_budget.vmcs);
    vmx_nested_glue_drop_all(&glue, false);
    assert(clear_count == 2 && release_count == 2);

    uint64_t ticks = 0;
    assert(vmx_nested_glue_preempt_ticks(&glue, &cpus[0], &ticks) && ticks > 0);
    const uint64_t ordinary = ticks;
    glue.shadow_large = true;
    assert(vmx_nested_glue_preempt_ticks(&glue, &cpus[0], &ticks) && ticks > ordinary);
}
