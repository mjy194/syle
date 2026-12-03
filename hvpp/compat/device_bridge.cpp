#include <new>

#include "../vm/devices/vdev.hpp"
#include "../vm/runtime_abi.h"
#include "legacy_bridge.hpp"

namespace {
    void sink_raise_irq(void *raw, uint32_t gsi, bool level) noexcept {
        const auto *s = static_cast<const syle_vm_irq_sink *>(raw);
        if (s && s->raise_irq)
            s->raise_irq(s->ctx, gsi, level);
    }

    void sink_request_reset(void *raw) noexcept {
        const auto *s = static_cast<const syle_vm_irq_sink *>(raw);
        if (s && s->request_reset)
            s->request_reset(s->ctx);
    }

    void sink_request_poweroff(void *raw) noexcept {
        const auto *s = static_cast<const syle_vm_irq_sink *>(raw);
        if (s && s->request_poweroff)
            s->request_poweroff(s->ctx);
    }

    syle::vm_devices::vdev *construct_vdev(void *storage, size_t cap, const syle_vm_device_bindings &devs,
                                           const syle_vm_irq_sink *sink) noexcept {
        using syle::vm_devices::vdev;
        if (cap < sizeof(vdev) || (reinterpret_cast<uintptr_t>(storage) % alignof(vdev)) != 0)
            return nullptr;
        auto *dev = ::new (storage) vdev();
        syle::vm_devices::device_bindings b{};
        b.pit2 = devs.pit2;
        b.uart = devs.uart;
        b.pic = devs.pic;
        b.legacy = devs.legacy;
        b.hpet = devs.hpet;
        b.hpet_deliv = devs.hpet_deliv;
        b.hpet_guard = devs.hpet_guard;

        syle::vm_devices::irq_sink s{};
        if (sink) {
            s.ctx = const_cast<syle_vm_irq_sink *>(sink);
            if (sink->raise_irq)
                s.raise_irq = sink_raise_irq;
            if (sink->request_reset)
                s.request_reset = sink_request_reset;
            if (sink->request_poweroff)
                s.request_poweroff = sink_request_poweroff;
        }
        if (!dev->bind(b, s)) {
            dev->~vdev();
            return nullptr;
        }
        return dev;
    }

    void teardown_vdev(syle::vm_devices::vdev *dev) noexcept {
        if (!dev)
            return;
        (void)dev->quiesce();
        dev->~vdev();
    }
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
    return devs && syle::management().bind_devices(*devs, sink, construct_vdev, teardown_vdev);
}

extern "C" void syle_vm_unbind_devices(void) {
    syle::management().unbind_devices();
}

extern "C" bool syle_vm_handle_pio(uint64_t rip, uint64_t qualification, uint32_t insn_len, uint8_t cpl,
                                   uint32_t exit_reason, uint64_t *rax, uint64_t rdx, uint64_t vm_now_ticks,
                                   uint64_t guest_rflags, void *rip_ctx, bool (*commit_rip)(void *, uint64_t)) {
    auto *dev = syle::management().active_devices();
    if (!dev || !rax || !commit_rip)
        return false;
    const syle::vm_devices::pio_exit ex{rip, qualification, insn_len, cpl, exit_reason};
    return dev->handle_pio(ex, *rax, rdx, vm_now_ticks, guest_rflags, rip_ctx, commit_rip) ==
           syle::vm_devices::io_tx_status::committed;
}

extern "C" bool syle_vm_handle_mmio(uint64_t gpa, unsigned width, bool write, uint64_t *value, uint64_t vm_now_100ns,
                                    void *commit_ctx, bool (*commit_insn)(void *, uint64_t)) {
    auto *dev = syle::management().active_devices();
    if (!dev || !value || !commit_insn)
        return false;
    return dev->handle_mmio(gpa, width, write, *value, vm_now_100ns, commit_ctx, commit_insn) ==
           syle::vm_devices::io_tx_status::committed;
}

extern "C" bool syle_vm_poll_devices(uint64_t vm_now_ticks, uint64_t vm_now_100ns) {
    auto *dev = syle::management().active_devices();
    return dev && dev->poll(vm_now_ticks, vm_now_100ns);
}

extern "C" syle_vm_handle *syle_vm_active_handle(void) {
    return syle::management().active_handle();
}

extern "C" bool syle_vm_ctx_clock_now_ns(syle_vm_handle *handle, uint64_t *out) {
    if (!handle || !out)
        return false;
    uint64_t ns = 0;
    if (!reinterpret_cast<syle::vm *>(handle)->clock().now_ns(ns))
        return false;
    *out = ns;
    return true;
}

extern "C" bool syle_vm_ctx_handle_pio(syle_vm_handle *handle, uint32_t cpu_id, uint64_t rip, uint64_t qualification,
                                       uint32_t insn_len, uint8_t cpl, uint32_t exit_reason, uint64_t *rax,
                                       uint64_t rdx, uint64_t vm_now_ticks, uint64_t guest_rflags, void *rip_ctx,
                                       bool (*commit_rip)(void *, uint64_t)) {
    if (!handle || !rax || !commit_rip)
        return false;
    auto *dev = reinterpret_cast<syle::vm *>(handle)->devices();
    if (!dev)
        return false;
    const syle::vm_devices::pio_exit ex{rip, qualification, insn_len, cpl, exit_reason};
    return dev->handle_pio(ex, *rax, rdx, vm_now_ticks, guest_rflags, rip_ctx, commit_rip, cpu_id) ==
           syle::vm_devices::io_tx_status::committed;
}

extern "C" bool syle_vm_ctx_handle_mmio(syle_vm_handle *handle, uint32_t cpu_id, uint64_t gpa, unsigned width,
                                        bool write, uint64_t *value, uint64_t vm_now_100ns, void *commit_ctx,
                                        bool (*commit_insn)(void *, uint64_t)) {
    if (!handle || !value || !commit_insn)
        return false;
    auto *dev = reinterpret_cast<syle::vm *>(handle)->devices();
    if (!dev)
        return false;
    return dev->handle_mmio(gpa, width, write, *value, vm_now_100ns, commit_ctx, commit_insn, cpu_id) ==
           syle::vm_devices::io_tx_status::committed;
}

extern "C" bool syle_vm_ctx_poll_devices(syle_vm_handle *handle, uint32_t cpu_id, uint64_t vm_now_ticks,
                                         uint64_t vm_now_100ns) {
    if (!handle)
        return false;
    auto *dev = reinterpret_cast<syle::vm *>(handle)->devices();
    return dev && dev->poll(vm_now_ticks, vm_now_100ns, cpu_id);
}
