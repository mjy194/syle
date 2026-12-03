#include "../vm/devices/vdev.hpp"
#include "../vm/runtime_abi.h"
#include "legacy_bridge.hpp"

namespace {
    class runtime_borrow final {
        public:
            explicit runtime_borrow(syle_vm_handle handle) noexcept {
                auto *candidate = static_cast<syle::vm *>(handle.owner);
                if (candidate && candidate->acquire_runtime(handle.generation))
                    _vm = candidate;
            }

            ~runtime_borrow() noexcept {
                if (_vm)
                    _vm->release_runtime();
            }

            explicit operator bool() const noexcept {
                return _vm;
            }

            syle::vm *operator->() const noexcept {
                return _vm;
            }

            runtime_borrow(const runtime_borrow &) = delete;
            runtime_borrow &operator=(const runtime_borrow &) = delete;

        private:
            syle::vm *_vm{};
    };

}  // namespace

extern "C" bool syle_vm_bind_clock(void *ctx, bool (*sample_ns)(void *, uint64_t *)) {
    return syle::management().bind_clock(ctx, sample_ns);
}

extern "C" bool syle_vm_clock_now_ns(uint64_t *out) {
    if (!out)
        return false;
    uint64_t ns = 0;
    if (!syle::management().clock_now_ns(ns))
        return false;
    *out = ns;
    return true;
}

extern "C" bool syle_vm_bind_devices(const syle_vm_device_bindings *devs, const syle_vm_irq_sink *sink) {
    return devs && syle::management().bind_devices(*devs, sink);
}

extern "C" bool syle_vm_unbind_devices(void) {
    return syle::management().unbind_devices();
}

extern "C" bool syle_vm_handle_pio(uint64_t rip, uint64_t qualification, uint32_t insn_len, uint8_t cpl,
                                   uint32_t exit_reason, uint64_t *rax, uint64_t rdx, uint64_t vm_now_ticks,
                                   uint64_t guest_rflags, void *rip_ctx, bool (*commit_rip)(void *, uint64_t)) {
    return syle_vm_ctx_handle_pio(syle_vm_active_handle(), 0, rip, qualification, insn_len, cpl, exit_reason, rax, rdx,
                                  vm_now_ticks, guest_rflags, rip_ctx, commit_rip);
}

extern "C" bool syle_vm_handle_mmio(uint64_t gpa, unsigned width, bool write, uint64_t *value, uint64_t vm_now_100ns,
                                    void *commit_ctx, bool (*commit_insn)(void *, uint64_t)) {
    return syle_vm_ctx_handle_mmio(syle_vm_active_handle(), 0, gpa, width, write, value, vm_now_100ns, commit_ctx,
                                   commit_insn);
}

extern "C" bool syle_vm_poll_devices(uint64_t vm_now_ticks, uint64_t vm_now_100ns) {
    return syle_vm_ctx_poll_devices(syle_vm_active_handle(), 0, vm_now_ticks, vm_now_100ns);
}

extern "C" syle_vm_handle syle_vm_active_handle(void) {
    return syle::management().active_handle();
}

extern "C" bool syle_vm_ctx_clock_now_ns(syle_vm_handle handle, uint64_t *out) {
    runtime_borrow borrow(handle);
    if (!borrow || !out)
        return false;
    uint64_t ns = 0;
    if (!borrow->clock().now_ns(ns))
        return false;
    *out = ns;
    return true;
}

extern "C" bool syle_vm_ctx_handle_pio(syle_vm_handle handle, uint32_t cpu_id, uint64_t rip, uint64_t qualification,
                                       uint32_t insn_len, uint8_t cpl, uint32_t exit_reason, uint64_t *rax,
                                       uint64_t rdx, uint64_t vm_now_ticks, uint64_t guest_rflags, void *rip_ctx,
                                       bool (*commit_rip)(void *, uint64_t)) {
    runtime_borrow borrow(handle);
    if (!borrow || !rax || !commit_rip)
        return false;
    auto *dev = borrow->devices();
    if (!dev)
        return false;
    const syle::vm_devices::pio_exit ex{rip, qualification, insn_len, cpl, exit_reason};
    return dev->handle_pio(ex, *rax, rdx, vm_now_ticks, guest_rflags, rip_ctx, commit_rip, cpu_id) ==
           syle::vm_devices::io_tx_status::committed;
}

extern "C" bool syle_vm_ctx_handle_mmio(syle_vm_handle handle, uint32_t cpu_id, uint64_t gpa, unsigned width,
                                        bool write, uint64_t *value, uint64_t vm_now_100ns, void *commit_ctx,
                                        bool (*commit_insn)(void *, uint64_t)) {
    runtime_borrow borrow(handle);
    if (!borrow || !value || !commit_insn)
        return false;
    auto *dev = borrow->devices();
    if (!dev)
        return false;
    return dev->handle_mmio(gpa, width, write, *value, vm_now_100ns, commit_ctx, commit_insn, cpu_id) ==
           syle::vm_devices::io_tx_status::committed;
}

extern "C" bool syle_vm_ctx_poll_devices(syle_vm_handle handle, uint32_t cpu_id, uint64_t vm_now_ticks,
                                         uint64_t vm_now_100ns) {
    runtime_borrow borrow(handle);
    if (!borrow)
        return false;
    auto *dev = borrow->devices();
    return dev && dev->poll(vm_now_ticks, vm_now_100ns, cpu_id);
}

extern "C" bool syle_vm_ctx_bind_exits(syle_vm_handle handle, const vm_exit_handlers *handlers) {
    runtime_borrow borrow(handle);
    return borrow && handlers && borrow->bind_exit_handlers(*handlers);
}

extern "C" vm_exit_action syle_vm_ctx_dispatch_exit(syle_vm_handle handle, const vm_exit_info *info) {
    runtime_borrow borrow(handle);
    return borrow && info ? borrow->dispatch_exit(*info) : VM_EXIT_FAULT;
}

extern "C" vm_device_state *syle_vm_create_devices(void) {
    return syle::management().create_devices();
}
