#include <new>

#include "../vm/devices/vdev.hpp"
#include "../vm/runtime_abi.h"
#include "legacy_bridge.hpp"

namespace {
    struct c_clock_adapter {
            void *ctx{};
            bool (*sample_ns)(void *, uint64_t *){};
    };

    c_clock_adapter g_clock_adapter{};
    syle_vm_irq_sink g_irq_sink{};
    using resident_device = syle::vm_devices::vdev;
    alignas(resident_device) constinit unsigned char g_device_storage[sizeof(resident_device)]{};
    constinit resident_device *g_resident_vdev{};

    void reset_device() noexcept {
        if (g_resident_vdev)
            g_resident_vdev->~resident_device();
        g_resident_vdev = nullptr;
    }

    bool sample_c_clock(void *raw, uint64_t &out_ns, uint64_t &out_epoch) noexcept {
        const auto *a = static_cast<const c_clock_adapter *>(raw);
        if (!a || !a->sample_ns)
            return false;
        uint64_t v = 0;
        if (!a->sample_ns(a->ctx, &v))
            return false;
        out_ns = v;
        out_epoch = 1;
        return true;
    }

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
}  // namespace

extern "C" bool syle_vm_bind_clock(void *ctx, bool (*sample_ns)(void *, uint64_t *)) {
    if (!sample_ns)
        return false;
    auto &clock = syle::management().machine().clock();
    if (clock.started()) {
        uint64_t now;
        return g_clock_adapter.ctx == ctx && g_clock_adapter.sample_ns == sample_ns && clock.now_ns(now);
    }
    g_clock_adapter = {ctx, sample_ns};
    return clock.bind(sample_c_clock, &g_clock_adapter) && clock.start();
}

extern "C" bool syle_vm_clock_now_ns(uint64_t *out) {
    if (!out)
        return false;
    uint64_t ns = 0;
    if (!syle::management().machine().clock().now_ns(ns))
        return false;
    *out = ns;
    return true;
}

extern "C" bool syle_vm_bind_devices(const syle_vm_device_bindings *devs, const syle_vm_irq_sink *sink) {
    if (!devs)
        return false;
    auto &machine = syle::management().machine();
    if (machine.devices() != nullptr)
        return false;
    if (g_resident_vdev)
        reset_device();
    auto &dev = *(g_resident_vdev = ::new (g_device_storage) resident_device());
    syle::vm_devices::device_bindings b{};
    b.pit2 = devs->pit2;
    b.uart = devs->uart;
    b.pic = devs->pic;
    b.legacy = devs->legacy;
    b.hpet = devs->hpet;
    b.hpet_deliv = devs->hpet_deliv;
    b.hpet_guard = devs->hpet_guard;

    syle::vm_devices::irq_sink s{};
    if (sink) {
        g_irq_sink = *sink;
        s.ctx = &g_irq_sink;
        if (sink->raise_irq)
            s.raise_irq = sink_raise_irq;
        if (sink->request_reset)
            s.request_reset = sink_request_reset;
        if (sink->request_poweroff)
            s.request_poweroff = sink_request_poweroff;
    } else {
        g_irq_sink = {};
    }

    if (!dev.bind(b, s)) {
        reset_device();
        return false;
    }
    machine.bind_devices(&dev);
    return true;
}

extern "C" void syle_vm_unbind_devices(void) {
    auto &machine = syle::management().machine();
    if (auto *dev = machine.devices()) {
        (void)dev->quiesce();
        machine.bind_devices(nullptr);
    }
    if (g_resident_vdev)
        reset_device();
    g_irq_sink = {};
}

extern "C" bool syle_vm_handle_pio(uint64_t rip, uint64_t qualification, uint32_t insn_len, uint8_t cpl,
                                   uint32_t exit_reason, uint64_t *rax, uint64_t rdx, uint64_t vm_now_ticks,
                                   uint64_t guest_rflags, void *rip_ctx, bool (*commit_rip)(void *, uint64_t)) {
    auto *dev = syle::management().machine().devices();
    if (!dev || !rax || !commit_rip)
        return false;
    const syle::vm_devices::pio_exit ex{rip, qualification, insn_len, cpl, exit_reason};
    return dev->handle_pio(ex, *rax, rdx, vm_now_ticks, guest_rflags, rip_ctx, commit_rip) ==
           syle::vm_devices::io_tx_status::committed;
}

extern "C" bool syle_vm_handle_mmio(uint64_t gpa, unsigned width, bool write, uint64_t *value, uint64_t vm_now_100ns,
                                    void *commit_ctx, bool (*commit_insn)(void *, uint64_t)) {
    auto *dev = syle::management().machine().devices();
    if (!dev || !value || !commit_insn)
        return false;
    return dev->handle_mmio(gpa, width, write, *value, vm_now_100ns, commit_ctx, commit_insn) ==
           syle::vm_devices::io_tx_status::committed;
}

extern "C" bool syle_vm_poll_devices(uint64_t vm_now_ticks, uint64_t vm_now_100ns) {
    auto *dev = syle::management().machine().devices();
    return dev && dev->poll(vm_now_ticks, vm_now_100ns);
}
