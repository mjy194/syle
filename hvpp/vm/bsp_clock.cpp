#include "bsp_clock.h"

extern "C" {
#include "../../hv/core/firmware_vcpu.h"
#include "../../hv/firmware_pmtimer.h"
#include "../../hv/firmware_timer_irq_session_import.h"
#include "../../hv/firmware_tsc_read.h"
#include "../hv/abi/clock_source.h"
}

bool syle_bsp_tsc_source_ready(const ftsc_state *tsc, const lhcr_source *source) {
    return tsc->ready && !tsc->failed && source->sample && source->properties.verified &&
           source->properties.invariant && source->properties.hz == 10000000 && tsc->cpu == source->properties.cpu &&
           tsc->epoch == source->properties.epoch;
}

bool syle_bsp_clock_init(fct_state *apic, lhcr_source *source, bool (*open)(lhcr_source *),
                         bool (*start_reference)(lhcr_source *, uint64_t)) {
    struct lhc_sample sample;
    if (!open(source) || source->properties.hz != 10000000 || !source->properties.verified ||
        !source->properties.invariant || !source->sample || !source->sample(source->ctx, &sample) ||
        sample.cpu != source->properties.cpu || sample.epoch != source->properties.epoch)
        return false;
    if (start_reference && !start_reference(source, sample.tsc))
        return false;
    if (!ft100_mmio_init(&apic->clock, sample.epoch, sample.tsc, source->max_gap))
        return false;
    apic->epoch = sample.epoch;
    apic->reference = sample.tsc;
    return true;
}

bool syle_bsp_clock_sync(firmware_vcpu_execution *bsp, ftsc_state *tsc, fpm_state *pm,
                         const syle_bsp_clock_sync_ops *ops) {
    const auto &clock_source = *ops->source;
    const auto log_text = ops->trace_text;
    const auto log_hex = ops->trace_hex;
    struct lhc_sample sample{};
    struct ft100 before = bsp->firmware_apic.clock.timer;
    const char *cause = "already_failed";
    bool sampled = false;
    enum ft100_result timer_result = FT100_BAD;
    bool timer_called = false, pm_called = false;
    if (bsp->firmware_apic.failed)
        goto stop;
    cause = "source_missing";
    if (!clock_source.sample)
        goto stop;
    cause = "source_sample_failed";
    if (!clock_source.sample(clock_source.ctx, &sample))
        goto stop;
    sampled = true;
    cause = "source_cpu_mismatch";
    if (sample.cpu != clock_source.properties.cpu)
        goto stop;
    cause = "source_epoch_mismatch";
    if (sample.epoch != clock_source.properties.epoch)
        goto stop;
    cause = "virtual_tsc_source_failed";
    if (!syle_bsp_tsc_source_ready(tsc, &clock_source) ||
        !ftsc_sample(tsc, ops->domain, sample.epoch, sample.cpu, sample.tsc))
        goto stop;
    bsp->firmware_apic.epoch = sample.epoch;
    bsp->firmware_apic.reference = sample.tsc;
    if (bsp->irq_session.ready) {
        cause = "irq_route_failed";
        /* Once Windows owns the LAPIC, the masked firmware timer can
         * advance its reference without inspecting the active VMCS. */
        const bool verify_owner = !ops->irq_runtime_active || !bsp->irq_session.owner.masked ||
                                  bsp->irq_session.owner.pending || bsp->irq_session.owner.in_service ||
                                  bsp->irq_session.owner.reserved || bsp->irq_session.active_attempt;
        if ((verify_owner && !ops->irq_identity()) || !ftirt_sample(&bsp->irq_route, sample.tsc, 0, 0))
            goto stop;
    } else if (bsp->firmware_apic.clock.timer.lvt == 0x20020 && bsp->firmware_apic.clock.timer.initial == 10000000 &&
               bsp->firmware_apic.clock.timer.divisor == 1 && bsp->firmware_apic.clock.timer.armed) {
        cause = "irq_transfer_failed";
        if (!ops->irq_identity() || !ftis_import(&bsp->irq_session, &bsp->irq_route, &bsp->firmware_apic.clock.timer,
                                                 ops->domain, ops->domain, sample.epoch, sample.tsc, true))
            goto stop;
        if (!ops->observation_start())
            goto stop;
        log_text("OVMF.IRQ old_timer_retired pending=");
        log_hex(bsp->irq_session.owner.pending);
        log_text(" deadline=");
        log_hex(bsp->irq_session.owner.deadline_bus);
        log_text("\n");
    } else {
        timer_called = true;
        timer_result = ft100_sample(&bsp->firmware_apic.clock.timer, sample.epoch, sample.tsc, 0);
        cause = timer_result == FT100_STOP ? "timer_unmasked_due" : "timer_clock_or_shape_failed";
        if (timer_result != FT100_OK)
            goto stop;
    }
    cause = "pm_clock_or_shape_failed";
    if (pm->ready) {
        pm_called = true;
        if (!fpm_sample(pm, sample.epoch, sample.tsc))
            goto stop;
    }
    return true;
stop:
    ops->observation_finish();
    bsp->firmware_apic.failed = true;
    if (bsp->irq_session.ready) {
        bsp->irq_session.failed = true;
        fti_quarantine(&bsp->irq_session.owner);
    } else
        bsp->firmware_apic.clock.timer.terminal = true;
    log_text("OVMF.CLOCK_APIC stop_cause=");
    log_text(cause);
    log_text(" sampled=");
    log_hex(sampled);
    log_text(" sample_cpu=");
    log_hex(sample.cpu);
    log_text(" expected_cpu=");
    log_hex(clock_source.properties.cpu);
    log_text(" sample_epoch=");
    log_hex(sample.epoch);
    log_text(" expected_epoch=");
    log_hex(clock_source.properties.epoch);
    log_text(" sample_reference=");
    log_hex(sample.tsc);
    log_text(" source_maxgap=");
    log_hex(clock_source.max_gap);
    log_text(" timer_called=");
    log_hex(timer_called);
    log_text(" timer_result=");
    log_hex(timer_result);
    log_text(" pm_called=");
    log_hex(pm_called);
    log_text("\n");
    log_text("OVMF.CLOCK_APIC stop_timer_before epoch=");
    log_hex(before.epoch);
    log_text(" origin=");
    log_hex(before.origin);
    log_text(" last=");
    log_hex(before.last);
    log_text(" deadline_bus=");
    log_hex(before.deadline_bus);
    log_text(" period_bus=");
    log_hex(before.period_bus);
    log_text(" maxgap=");
    log_hex(before.max_gap);
    log_text(" initial=");
    log_hex(before.initial);
    log_text(" divisor=");
    log_hex(before.divisor);
    log_text(" lvt=");
    log_hex(before.lvt);
    log_text(" ready=");
    log_hex(before.ready);
    log_text(" armed=");
    log_hex(before.armed);
    log_text(" terminal=");
    log_hex(before.terminal);
    log_text("\n");
    log_text("OVMF.CLOCK_APIC stop_pm ready=");
    log_hex(pm->ready);
    log_text(" failed=");
    log_hex(pm->failed);
    log_text(" epoch=");
    log_hex(pm->epoch);
    log_text(" origin=");
    log_hex(pm->origin);
    log_text(" last=");
    log_hex(pm->last);
    log_text(" maxgap=");
    log_hex(pm->max_gap);
    log_text(" ticks=");
    log_hex(pm->ticks);
    log_text(" status=");
    log_hex(pm->timer_status);
    log_text("\n");
    log_text("OVMF.CLOCK_APIC clock_or_expiry_stop, event retained\n");
    return false;
}
