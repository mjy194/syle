#ifndef SYLE_VM_DEVICES_PS2_RUNTIME_H
#define SYLE_VM_DEVICES_PS2_RUNTIME_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

    struct ps2_controller_state;
    struct ps2_controller_ops;
    struct ps2_motion;
    struct host_pointer_sample;
    struct routed_ioapic_state;

    bool syle_ps2_pointer_motion(struct ps2_motion *, bool (*)(struct host_pointer_sample *));
    bool syle_ps2_runtime_poll(struct ps2_controller_state *, const struct ps2_controller_ops *, uint64_t reference,
                               bool observe, const struct routed_ioapic_state *ioapic, void *ctx,
                               bool (*set_irq)(void *, unsigned, bool));
    bool syle_ps2_runtime_io(struct ps2_controller_state *, const struct ps2_controller_ops *, uint64_t reference,
                             bool observe, uint64_t *, uint64_t rip, uint64_t qualification, unsigned length,
                             bool (*write)(unsigned, uint64_t));
    uint8_t syle_ps2_host_in(uint16_t port);
    bool syle_ps2_host_out(uint16_t port, uint8_t value);
    struct ps2_controller_ops syle_ps2_host_ops(void *clear_ctx, bool (*clear_irqs)(void *));
#ifdef __cplusplus
}
#endif

#endif
