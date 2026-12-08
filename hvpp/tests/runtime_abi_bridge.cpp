#include <cassert>
#include <cstdio>

#include "../vmm.hpp"
namespace syle { vmm &management() noexcept; }
#include "../vm/devices/hpet.h"
#include "../vm/devices/pio_adapters.h"
#include "../vm/runtime_abi.h"
#include "../vm/vm.hpp"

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

    vm_exit_action dispatch_borrowed(syle_vm_handle handle, const vm_exit_info &info) {
        auto *vm = static_cast<syle::vm *>(handle.owner);
        if (!vm || !vm->acquire_runtime(handle.generation))
            return VM_EXIT_FAULT;
        const auto action = vm->dispatch_exit(info);
        vm->release_runtime();
        return action;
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
    assert(syle::management().bind_clock(&clk, sample_ns));
    assert(syle::management().bind_clock(&clk, sample_ns));  // Backend restart keeps the same clock.
    stub_clock other_clock{1000};
    assert(!syle::management().bind_clock(&other_clock, sample_ns));
    uint64_t now = 0;
    assert(syle::management().clock_now_ns(now) && now == 0);
    clk.now = 1500;
    assert(syle::management().clock_now_ns(now) && now == 500);

    assert(hv_management_call(SYLE_GUEST_START, static_cast<uint64_t>(handle), 0) == 0);
    assert(hv_management_call(SYLE_GUEST_STOP, static_cast<uint64_t>(handle), 0) == 0);
    clk.now = 5000;  // 3500ns passes while stopped
    assert(syle::management().clock_now_ns(now) && now == 500);
    assert(hv_management_call(SYLE_GUEST_START, static_cast<uint64_t>(handle), 0) == 0);
    clk.now = 5200;
    assert(syle::management().clock_now_ns(now) && now == 700);

    // 2. Bind vdev via VMM and verify masked PIC PIO + HPET MMIO routing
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
    assert(syle::management().bind_devices(bindings, nullptr));
    assert(!syle::management().bind_devices(bindings, nullptr));  // double-bind rejected

    auto runtime_handle = syle::management().active_handle();
    assert(runtime_handle.owner);
    unsigned dispatch_count = 0;
    vm_exit_handlers handlers{};
    handlers.ctx = &dispatch_count;
    handlers.on_hlt = [](void *ctx, const vm_exit_info *) {
        auto &count = *static_cast<unsigned *>(ctx);
        ++count;
        if (count == 2)
            assert(!syle::management().unbind_devices());  // Keep the borrowed dispatcher/device alive.
        return VM_EXIT_YIELD;
    };
    assert(static_cast<syle::vm *>(runtime_handle.owner)->bind_exits_checked(runtime_handle.generation, handlers));
    assert(static_cast<syle::vm *>(runtime_handle.owner)->bind_exits_checked(runtime_handle.generation, handlers));
    auto replacement = handlers;
    replacement.ctx = nullptr;
    assert(!static_cast<syle::vm *>(runtime_handle.owner)->bind_exits_checked(runtime_handle.generation, replacement));
    vm_exit_info halt{};
    halt.reason = SYLE_EXIT_HLT;
    assert(dispatch_borrowed(runtime_handle, halt) == VM_EXIT_YIELD);
    assert(dispatch_count == 1);
    assert(dispatch_borrowed({}, halt) == VM_EXIT_FAULT);

    // Masked PIC IMR read (port 0x21, IN AL, 0x21 -> qual = (0x21<<16) | 8)
    uint64_t rax = 0;
    uint64_t committed_rip = 0;
    assert(static_cast<syle::vm *>(runtime_handle.owner)->handle_pio_exit(runtime_handle.generation, 0, 0x1000, (0x21ULL << 16) | 0x48ULL, 2, 0, 30, rax, 0x21, 0, 0x202,
                                                                           &committed_rip, stub_commit_rip));
    assert(committed_rip == 0x1002 && (rax & 0xff) == 0xff);

    // HPET capabilities read (GPA 0xfed00000, 8 bytes)
    uint64_t mmio_val = 0;
    uint64_t committed_val = 0;
    assert(static_cast<syle::vm *>(runtime_handle.owner)->handle_mmio_exit(runtime_handle.generation, 0, 0xfed00000ULL, 8, false, mmio_val, 100, &committed_val,
                                                                            stub_commit_mmio));
    assert(mmio_val != 0 && committed_val == mmio_val);

    assert(dispatch_borrowed(runtime_handle, halt) == VM_EXIT_YIELD);
    assert(dispatch_count == 2);
    assert(dispatch_borrowed(runtime_handle, halt) == VM_EXIT_FAULT);
    assert(syle::management().unbind_devices());
    assert(syle::management().bind_devices(bindings, nullptr));
    const auto next_handle = syle::management().active_handle();
    assert(next_handle.owner == runtime_handle.owner && next_handle.generation != runtime_handle.generation);
    assert(dispatch_borrowed(runtime_handle, halt) == VM_EXIT_FAULT);
    assert(dispatch_borrowed(next_handle, halt) == VM_EXIT_YIELD);
    assert(dispatch_count == 3);
    assert(syle::management().unbind_devices());

    // 3. Re-create via owned syle::management().create_devices() and verify vm::dev_bus() production routing
    auto *owned = syle::management().create_devices();
    assert(owned);
    auto *vm_ptr = static_cast<syle::vm *>(syle::management().active_handle().owner);
    assert(vm_ptr);
    uint64_t post_val = 0x77;
    assert(vm_ptr->dev_bus().pio(0x80, 1, true, post_val) && owned->post.last == 0x77 && owned->post.writes == 1);
    clk.now = 45200;
    vm_ptr->dev_bus().tick(40700);
    uint64_t ps2_val = 0;
    assert(vm_ptr->dev_bus().pio(0x64, 1, false, ps2_val) && owned->ps2.last_poll == (40700ULL * 1193182ULL) / 1000000000ULL);
    // Verify real fw_cfg key 0x01 (returns 1), PCI host bridge ID (0x12378086), and virtio-blk status
    assert(ffc_init(&owned->firmware_config.stream, 128u * 1024u * 1024u, 1u));
    uint64_t fw_val = 0x01;
    assert(vm_ptr->dev_bus().pio(0x510, 2, true, fw_val));
    assert(vm_ptr->dev_bus().pio(0x511, 1, false, fw_val) && (fw_val & 0xff) == 1);

    uint64_t pci_addr = 0x80000000u, pci_id = 0;
    assert(vm_ptr->dev_bus().pio(0xcf8, 4, true, pci_addr));
    assert(vm_ptr->dev_bus().pio(0xcfc, 4, false, pci_id) && pci_id == 0x12378086u);

    // 3a. Unmounted disk slot 00:03.0 must read as absent (0xffffffff) and not mutate either slot
    pci_addr = 0x80001800u;
    assert(vm_ptr->dev_bus().pio(0xcf8, 4, true, pci_addr));
    assert(vm_ptr->dev_bus().pio(0xcfc, 4, false, pci_id) && pci_id == 0xffffffffu);
    pci_addr = 0x80001810u;
    assert(vm_ptr->dev_bus().pio(0xcf8, 4, true, pci_addr));
    uint64_t bar_val = 0xc000u;
    assert(vm_ptr->dev_bus().pio(0xcfc, 4, true, bar_val));
    assert(owned->disk_readonly.bar == 0u && owned->disk_writable.bar == 0u);

    // 3b. RO-only disk mounted on owned VM: configure BAR & command via PCI 00:03.0, then write/read status=1
    static uint8_t ro_img[512]{};
    vro_io disk_io{};
    disk_io.admit = [](void *, uint64_t, size_t, bool) -> bool { return true; };
    disk_io.read = [](void *, uint64_t, void *, size_t) -> bool { return true; };
    disk_io.write = [](void *, uint64_t, const void *, size_t) -> bool { return true; };
    disk_io.release = [](void *) -> void {};
    assert(vrt_init(&owned->disk_readonly, disk_io, ro_img, sizeof(ro_img)));
    pci_addr = 0x80001800u;
    assert(vm_ptr->dev_bus().pio(0xcf8, 4, true, pci_addr));
    assert(vm_ptr->dev_bus().pio(0xcfc, 4, false, pci_id) && pci_id == 0x10011af4u);
    pci_addr = 0x80001810u;
    assert(vm_ptr->dev_bus().pio(0xcf8, 4, true, pci_addr));
    bar_val = 0xc000u;
    assert(vm_ptr->dev_bus().pio(0xcfc, 4, true, bar_val));
    pci_addr = 0x80001804u;
    assert(vm_ptr->dev_bus().pio(0xcf8, 4, true, pci_addr));
    uint64_t cmd_val = 1u;
    assert(vm_ptr->dev_bus().pio(0xcfc, 2, true, cmd_val));
    uint64_t blk_st = 1u;
    assert(vm_ptr->dev_bus().pio(0xc012, 1, true, blk_st));
    blk_st = 0u;
    assert(vm_ptr->dev_bus().pio(0xc012, 1, false, blk_st) && (blk_st & 0xff) == 1u);
    assert(owned->disk_readonly.bar == 0xc000u && owned->disk_readonly.command == 1u && owned->disk_readonly.status == 1u);
    assert(owned->disk_writable.bar == 0u && owned->disk_writable.command == 0u && owned->disk_writable.status == 0u);

    // 3c. RW-only disk mounted on owned VM: configure BAR & command via PCI 00:03.0, then write/read status=1
    owned->disk_readonly = vrt{};
    vrw_store rw_store{};
    rw_store.sectors = 1u;
    rw_store.read = [](void *, uint64_t, uint8_t *) -> bool { return true; };
    rw_store.write = [](void *, uint64_t, const uint8_t *) -> bool { return true; };
    rw_store.flush = [](void *) -> bool { return true; };
    assert(vrwt_init(&owned->disk_writable, disk_io, rw_store));
    pci_addr = 0x80001810u;
    assert(vm_ptr->dev_bus().pio(0xcf8, 4, true, pci_addr));
    bar_val = 0xc040u;
    assert(vm_ptr->dev_bus().pio(0xcfc, 4, true, bar_val));
    pci_addr = 0x80001804u;
    assert(vm_ptr->dev_bus().pio(0xcf8, 4, true, pci_addr));
    cmd_val = 1u;
    assert(vm_ptr->dev_bus().pio(0xcfc, 2, true, cmd_val));
    blk_st = 1u;
    assert(vm_ptr->dev_bus().pio(0xc052, 1, true, blk_st));
    blk_st = 0u;
    assert(vm_ptr->dev_bus().pio(0xc052, 1, false, blk_st) && (blk_st & 0xff) == 1u);
    assert(owned->disk_writable.bar == 0xc040u && owned->disk_writable.command == 1u && owned->disk_writable.status == 1u);
    assert(owned->disk_readonly.bar == 0u && owned->disk_readonly.command == 0u && owned->disk_readonly.status == 0u);

    // Verify PIT2 receives 1.193182 MHz ticks (1000 ns -> 1 tick, not 1000 ticks)
    owned->pit2_ready = true;
    assert(lpit2_init(&owned->pit2, (40700ULL * 1193182ULL) / 1000000000ULL));
    uint64_t pit_cmd = 0xb0u;  // ch2 mode 0
    assert(vm_ptr->dev_bus().pio(0x43, 1, true, pit_cmd));
    uint64_t pit_cnt = 10u;
    assert(vm_ptr->dev_bus().pio(0x42, 1, true, pit_cnt));
    assert(vm_ptr->dev_bus().pio(0x42, 1, true, pit_cnt = 0u));
    uint64_t pit_gate = 1u;
    assert(vm_ptr->dev_bus().pio(0x61, 1, true, pit_gate));
    clk.now += 1000;
    vm_ptr->dev_bus().tick(41700);
    assert(owned->pit2.ticks == 49u);

    assert(syle::management().unbind_devices());
    assert(!vm_ptr->dev_bus().pio(0x80, 1, true, post_val));

    assert(hv_management_call(SYLE_GUEST_DESTROY, static_cast<uint64_t>(handle), 0) == 0);
    assert(hv_management_exit() == 0);
    std::puts("P3-2: runtime_abi vclock/vdev bridge PASS");
    return 0;
}
