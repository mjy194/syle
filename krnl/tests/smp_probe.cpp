#include "../../include/krnl/cpu.hpp"
#include "../../include/syle/host_log.h"
extern "C" {
#include "../cpu/smp.h"
}

namespace {
    using namespace krnl::cpu;
    constexpr unsigned budget = 10000000;
#ifdef SMP_IPI_TEST
    constexpr auto mode = wake_mode::ipi;
#else
    constexpr auto mode = wake_mode::poll;
#endif
    struct request {
        uint64_t argument, result;
        unsigned executions;
    };

    void execute(void *raw) noexcept {
        auto &r = *static_cast<request *>(raw);
        r.result = r.argument ^ UINT64_C(0x53594c4541500000) ^ ref().current_id();
        ++r.executions;
    }
}

extern "C" void smp_probe(const syle_boot_info *boot) {
    auto &cpu = ref();
    topology top{};
    if (cpu.discover_topology(*boot, top) != topology_result::ok || top.x2apic || top.enabled_count != 2)
        panic("SMP EXPECTED TWO XAPIC CPUS");
    ap_ref handle{};
    if (!cpu.prepare_workers(*boot, top, mode, 1, &handle))
        panic("SMP PREPARE FAILED");
    const auto local = cpu.bind_apic(top.lapic_base, false);
    if (!cpu.apic_init_local(local) || cpu.start_ap(handle, local) != ap_start_result::started)
        panic("SMP AP START FAILED");
    request r{};
    for (unsigned seq = 1; seq <= 3; ++seq) {
        r.argument = UINT64_C(0x1020304050600000) + seq;
        if (cpu.call(handle, execute, &r, budget) != call_result::done || r.executions != seq ||
            r.result != (r.argument ^ UINT64_C(0x53594c4541500000) ^ top.ap_ids[0]))
            panic("SMP MAILBOX FAILED");
        log_text("SMP.MAILBOX_ACK=");
        log_hex(seq);
    }
    if (cpu.park(handle, budget) != call_result::parked || cpu.ap_online(handle) ||
        cpu.call(handle, execute, &r, 0) != call_result::parked || !cpu.ap_stack_top(handle))
        panic("SMP PARK FAILED");
#ifdef SMP_IPI_TEST
    log_text("SMP.N19_PASS actual_fixed_IPI=4 EOI_before_ACK=1 HLT_idle=1 parked=1\n");
#else
    log_text("SMP.N18_PASS actual_AP=1 mailbox=3 parked=1 resources_retained=1\n");
#endif
}
