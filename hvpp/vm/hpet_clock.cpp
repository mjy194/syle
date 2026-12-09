#include "vm.hpp"
#include "../hv/abi/clock_source.h"
#include "hpet_runtime.h"
#include "bus_legacy.h"
#include "devices/state.h"
extern "C" {
#include "../../hv/firmware_mmio_memory.h"
}

namespace {
    bool hpet_guard_available(hpet_access_guard &guard) noexcept {
        if (guard.busy || guard.failed) {
            guard.failed = true;
            return false;
        }
        return true;
    }
    struct hpet_route {
            vm_device_state &device;
            syle_bus_irq_line set_irq;
    };

    bool pulse_hpet(void *raw) {
        auto &r = *static_cast<hpet_route *>(raw);
        const syle_hpet_pulse_io io{
            .ctx = &r,
            .ioapic_set_irq = [](void *ctx, unsigned pin, bool high) {
                auto &route = *static_cast<hpet_route *>(ctx);
                return route.set_irq(&route.device.ioapic.io, pin, high);
            },
            .pic_pulse3 = [](void *ctx) {
                auto &pic = static_cast<hpet_route *>(ctx)->device.legacy.master;
                return pm04_pulse3(&pic, pic.domain);
            },
        };
        return syle_hpet_pulse(&r.device.hpet_delivery, &io);
    }

}  // namespace

bool syle_bus_tick_hpet(vm_device_state *dev, uint64_t now, syle_bus_irq_line set_irq) {
    hpet_route route{*dev, set_irq};
    return syle_hpet_tick(&dev->hpet, &dev->hpet_access, &dev->hpet_delivery, now, &route, pulse_hpet);
}

bool syle_hpet_tick(hpet_device *state, hpet_access_guard *guard, hpet_delivery *delivery, uint64_t now, void *ctx,
                    bool (*pulse)(void *)) {
    return hpet_guard_available(*guard) && hpet_poll_deliver(state, delivery, now, ctx, pulse);
}

bool syle_hpet_timed_access(vm_device_state *dev, const syle_hpet_clock_io *io, unsigned off,
                            unsigned width, bool write, uint64_t value, void *ctx, bool (*commit)(void *, uint64_t)) {
    if (!dev || !hpet_guard_available(dev->hpet_access))
        return false;
    if (io->observed)
        *io->observed = true;
    if ((width != 4 && width != 8) || (off & (width - 1)) || off > 4096 - width)
        return false;
    const auto &clock = *io->source;
    lhc_sample sample;
    if (!clock.sample(clock.ctx, &sample) || sample.epoch != io->epoch || sample.cpu != clock.properties.cpu ||
        sample.tsc < io->reference || sample.tsc - io->reference > clock.max_gap)
        return false;
    if (io->irq_line && !syle_bus_tick_hpet(dev, sample.tsc, io->irq_line))
        return false;
    return hpet_access_commit(&dev->hpet, &dev->hpet_access, sample.tsc, off, width, write, value, ctx, commit);
}

bool syle_bus_hpet_mmio(const struct syle_bus_ap_mmio *o,const fmm_memory *m,const fat_exit *e,uint64_t *g) {
    if (!o->devices || !o->clock || !o->decode_mov || !o->write)
        return false;
    guest_mmio_mov mov{};
    if (!o->decode_mov(m,e,g,&mov,0xfed00000,8))
        return false;
    auto &dev=*o->devices;
    const auto &io=*o->clock;
    syle_hpet_native_commit commit{&mov,e->rflags,e->blocking,g,&dev.hpet_access,nullptr,o->write};
    const auto off=static_cast<unsigned>(e->physical-0xfed00000);
    if (off>=0x400)
        return syle_bus_hpet_timed(&dev,&io,off,mov.width,mov.write,mov.store_value,&commit,syle_hpet_commit_native);
    const auto &source=*io.source;
    lhc_sample sample{};
    if (!source.sample(source.ctx,&sample) || sample.epoch!=io.epoch || sample.cpu!=source.properties.cpu ||
        sample.tsc<io.reference || sample.tsc-io.reference>source.max_gap)
        return false;
    if (io.observed)
        *io.observed=true;
    if (io.irq_line && !syle_bus_tick_hpet(&dev,sample.tsc,io.irq_line))
        return false;
    uint64_t value=mov.store_value;
    // Native BSP and AP exits both settle the shared HPET through CPU 0's
    // resident device view; the commit still writes the selected native VMCS.
    return o->vm.owner &&
           static_cast<syle::vm *>(o->vm.owner)->handle_mmio_exit(
               o->vm.generation, 0, e->physical, mov.width, mov.write, value, sample.tsc,
               &commit, syle_hpet_commit_native);
}
