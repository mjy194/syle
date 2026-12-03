#include <cassert>
#include <cstdio>

#include "../vm/devices/hpet.h"
#include "../vm/devices/pio_adapters.h"
#include "../vm/runtime_abi.h"

extern "C" {
    #include "../../hv/core/instance.h"
}

namespace {
    struct stub_clock {
            uint64_t now{1000};
    };

    bool sample_ns(void *ctx, uint64_t *out) {
        *out = static_cast<stub_clock *>(ctx)->now;
        return true;
    }

    bool stub_commit_rip(void *ctx, uint64_t next_rip) {
        *static_cast<uint64_t *>(ctx) = next_rip;
        return true;
    }

    bool stub_commit_mmio(void *ctx, uint64_t val) {
        *static_cast<uint64_t *>(ctx) = val;
        return true;
    }

    int stub_prepare(void *, uint64_t) {
        return 0;
    }

    int stub_start(void *) {
        return 0;
    }

    int stub_stop(void *) {
        return 0;
    }

    int stub_release(void *) {
        return 0;
    }

    int stub_acquire(void *) {
        return 0;
    }

    int stub_res_release(void *) {
        return 0;
    }
}  // namespace

int main() {
    static const guest_backend backend{stub_prepare, stub_start, stub_stop, stub_release, nullptr, nullptr, nullptr};
    static const hv_instance_resources res{stub_acquire, stub_res_release};
    int dummy_ctx = 0;

    assert(hv_management_register(&backend, &dummy_ctx, &res, &dummy_ctx));
    assert(hv_enable() == 0);
    const int64_t handle = hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(handle > 0);

    // 1. Bind vclock via C ABI and verify STOP pauses & START resumes monotonic time
    stub_clock clk{1000};
    assert(syle_vm_bind_clock(&clk, sample_ns));
    assert(syle_vm_bind_clock(&clk, sample_ns));  // Backend restart keeps the same clock.
    stub_clock other_clock{1000};
    assert(!syle_vm_bind_clock(&other_clock, sample_ns));
    uint64_t now = 0;
    assert(syle_vm_clock_now_ns(&now) && now == 0);
    clk.now = 1500;
    assert(syle_vm_clock_now_ns(&now) && now == 500);

    assert(hv_management_call(SYLE_GUEST_START, static_cast<uint64_t>(handle), 0) == 0);
    assert(hv_management_call(SYLE_GUEST_STOP, static_cast<uint64_t>(handle), 0) == 0);
    clk.now = 5000;  // 3500ns passes while stopped
    assert(syle_vm_clock_now_ns(&now) && now == 500);
    assert(hv_management_call(SYLE_GUEST_START, static_cast<uint64_t>(handle), 0) == 0);
    clk.now = 5200;
    assert(syle_vm_clock_now_ns(&now) && now == 700);

    // 2. Bind vdev via C ABI and verify masked PIC PIO + HPET MMIO routing
    lpic_state pic{};
    lpic_init(&pic);
    hpet_device hpet{};
    hpet_delivery deliv{};
    hpet_access_guard guard{};
    hpet_init(&hpet, true);

    syle_vm_device_bindings bindings{};
    bindings.pic = &pic;
    bindings.hpet = &hpet;
    bindings.hpet_deliv = &deliv;
    bindings.hpet_guard = &guard;
    assert(syle_vm_bind_devices(&bindings, nullptr));
    assert(!syle_vm_bind_devices(&bindings, nullptr));  // double-bind rejected

    auto runtime_handle = syle_vm_active_handle();
    assert(runtime_handle.owner);
    unsigned dispatch_count = 0;
    vm_exit_handlers handlers{};
    handlers.ctx = &dispatch_count;
    handlers.on_hlt = [](void *ctx, const vm_exit_info *) {
        auto &count = *static_cast<unsigned *>(ctx);
        ++count;
        if (count == 2)
            assert(!syle_vm_unbind_devices());  // Keep the borrowed dispatcher/device alive.
        return VM_EXIT_YIELD;
    };
    assert(syle_vm_ctx_bind_exits(runtime_handle, &handlers));
    assert(syle_vm_ctx_bind_exits(runtime_handle, &handlers));
    auto replacement = handlers;
    replacement.ctx = nullptr;
    assert(!syle_vm_ctx_bind_exits(runtime_handle, &replacement));
    vm_exit_info halt{};
    halt.reason = SYLE_EXIT_HLT;
    assert(syle_vm_ctx_dispatch_exit(runtime_handle, &halt) == VM_EXIT_YIELD);
    assert(dispatch_count == 1);
    assert(syle_vm_ctx_dispatch_exit({}, &halt) == VM_EXIT_FAULT);

    // Masked PIC IMR read (port 0x21, IN AL, 0x21 -> qual = (0x21<<16) | 8)
    uint64_t rax = 0;
    uint64_t committed_rip = 0;
    assert(syle_vm_handle_pio(0x1000, (0x21ULL << 16) | 0x48ULL, 2, 0, 30, &rax, 0x21, 0, 0x202, &committed_rip,
                              stub_commit_rip));
    assert(committed_rip == 0x1002 && (rax & 0xff) == 0xff);

    // HPET capabilities read (GPA 0xfed00000, 8 bytes)
    uint64_t mmio_val = 0;
    uint64_t committed_val = 0;
    assert(syle_vm_handle_mmio(0xfed00000ULL, 8, false, &mmio_val, 100, &committed_val, stub_commit_mmio));
    assert(mmio_val != 0 && committed_val == mmio_val);

    assert(syle_vm_ctx_dispatch_exit(runtime_handle, &halt) == VM_EXIT_YIELD);
    assert(dispatch_count == 2);
    assert(syle_vm_ctx_dispatch_exit(runtime_handle, &halt) == VM_EXIT_FAULT);
    assert(syle_vm_unbind_devices());
    assert(syle_vm_bind_devices(&bindings, nullptr));
    const auto next_handle = syle_vm_active_handle();
    assert(next_handle.owner == runtime_handle.owner && next_handle.generation != runtime_handle.generation);
    assert(syle_vm_ctx_dispatch_exit(runtime_handle, &halt) == VM_EXIT_FAULT);
    assert(syle_vm_ctx_dispatch_exit(next_handle, &halt) == VM_EXIT_YIELD);
    assert(dispatch_count == 3);
    assert(syle_vm_unbind_devices());
    assert(hv_management_call(SYLE_GUEST_DESTROY, static_cast<uint64_t>(handle), 0) == 0);
    assert(hv_management_exit() == 0);
    std::puts("P3-2: runtime_abi vclock/vdev bridge PASS");
    return 0;
}
